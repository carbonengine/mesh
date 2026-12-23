// Copyright © 2026 CCP ehf.

#include "lodrebuild.h"
#include "lodgeometry.h"
#include "lodsimplygon.h"
#include "cmf/bufferstreams.h"
#include "cmf/declutils.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>

namespace
{

using namespace lod;

// Insets: a lookup moves this many pixels into the triangles that share the vertex and chart
constexpr float INSET_PX = 0.01f;
// Vertex attributes (other than positions) that round to the same multiple of 1 / KEY_QUANTUM share a vertex
constexpr float KEY_QUANTUM = 4096.f;
// UV refit: a sample's target is LOD0's UV of its chart within this many pixels; each step moves a vertex REFIT_DAMPING of the way
constexpr float REFIT_REACH_PX = 2.f;
constexpr double REFIT_DAMPING = 0.6;
// Smooth region votes prefer LOD0 triangles that face at least this much like the shape triangle
constexpr float FACING_DOT = 0.3f;
// Smooth region votes: samples per shape triangle side, between these
constexpr int MIN_VOTE_GRID = 6;
constexpr int MAX_VOTE_GRID = 80;
// A chart with more triangles than CHART_SCAN is searched with the BVH, after testing about CHART_PROBES of them to bound the search
constexpr size_t CHART_SCAN = 200;
constexpr size_t CHART_PROBES = 100;
constexpr float DEGREES = 3.14159265f / 180;

/** 0 at and above from, 1 at and below to, linear in log2( size ) between. */
float SizeRamp( float size, float from, float to )
{
	if( size >= from )
	{
		return 0;
	}
	if( size <= to )
	{
		return 1;
	}
	return ( std::log2( from ) - std::log2( size ) ) / ( std::log2( from ) - std::log2( to ) );
}

uint32_t FloatBits( float v )
{
	if( v == 0 )
	{
		v = 0; // -0 and 0 are the same
	}
	uint32_t bits = 0;
	std::memcpy( &bits, &v, sizeof( bits ) );
	return bits;
}

uint32_t Quantized( float v )
{
	return FloatBits( std::round( v * KEY_QUANTUM ) / KEY_QUANTUM );
}

uint64_t PositionHash( const Vector3& p )
{
	uint64_t h = 1469598103934665603ull;
	for( const uint32_t b : { FloatBits( p.x ), FloatBits( p.y ), FloatBits( p.z ) } )
	{
		h = ( h ^ b ) * 1099511628211ull;
	}
	return h;
}

/** A lookup: a point of the cut mesh in one group's region (UV chart, smooth region or area). */
struct LookupKey
{
	uint32_t id;
	uint32_t group;
	uint32_t label;

	bool operator==( const LookupKey& o ) const
	{
		return id == o.id && group == o.group && label == o.label;
	}
};

struct LookupKeyHash
{
	size_t operator()( const LookupKey& k ) const
	{
		return static_cast<size_t>( ( static_cast<uint64_t>( k.id ) * 0x9E3779B97F4A7C15ull ) ^ ( static_cast<uint64_t>( k.label ) * 0xC2B2AE3D27D4EB4Full ) ^ k.group );
	}
};

/** A point on a LOD0 triangle. */
struct Hit
{
	uint32_t tri = NO_INDEX;
	Vector3 point;
};

/** Everything one corner of the cut mesh needs to become a vertex, with and without its corner normal split. */
struct Corner
{
	uint32_t id = 0;
	std::vector<Vector2> uvs;
	Vector3 n0;
	Vector3 nSplit;
	std::vector<Vector3> t0;
	std::vector<Vector3> b0;
	std::vector<Vector3> tSplit;
	std::vector<Vector3> bSplit;
	uint32_t sourceVertex = 0;
	// Angle between the split normal and the shared one, degrees
	float deg = 0;
	std::vector<uint32_t> key0;
	// Empty: no split candidate
	std::vector<uint32_t> keySplit;
};

/** Tangent t made orthogonal to the unit normal n; fallback if that leaves nothing. */
Vector3 Orthonormal( const Vector3& t, const Vector3& n, const Vector3& fallback )
{
	Vector3 r = t - n * Dot( n, t );
	if( Length( r ) > 1e-6f )
	{
		return Unit( r );
	}
	r = fallback - n * Dot( n, fallback );
	if( Length( r ) > 1e-6f )
	{
		return Unit( r );
	}
	r = std::fabs( n.x ) < 0.9f ? Vector3( 1, 0, 0 ) : Vector3( 0, 1, 0 );
	return Unit( r - n * Dot( n, r ) );
}

} // namespace

lod::Rebuilder::Rebuilder( const Source& src, const LodSourceMesh& source ) :
	m_src( src ),
	m_source( source ),
	m_hasSmooth( !src.smooth.empty() ),
	m_smoothGroup( m_groupLabel.size() )
{
	for( const auto& chart : src.chart )
	{
		m_groupLabel.push_back( &chart );
	}


	if( m_hasSmooth )
	{
		m_groupLabel.push_back( &src.smooth );
	}
	m_areaGroup = m_groupLabel.size();
	m_groupLabel.push_back( &src.mesh.area );
	m_groupTris.resize( m_groupLabel.size() );
	for( size_t g = 0; g < m_groupLabel.size(); ++g )
	{
		for( uint32_t t = 0; t < static_cast<uint32_t>( src.mesh.Tris() ); ++t )
		{
			m_groupTris[g][( *m_groupLabel[g] )[t]].push_back( t );
		}
	}
	for( uint32_t v = 0; v < static_cast<uint32_t>( src.locked.size() ); ++v )
	{
		if( src.locked[v] )
		{
			m_lockedAt[PositionHash( src.mesh.pos[v] )].push_back( v );
		}
	}
}

LodAttributes lod::Rebuilder::Rebuild( const LodShape& shape, const MeshOptimizerRebuildOptions& options ) const
{
	const Source& src = m_src;
	LodAttributes out;
	const size_t sets = src.uv.size();
	const size_t tris = shape.cutIndices.size() / 3;
	out.uvUsageIndices = m_source.uvUsageIndices;
	if( !tris || !( src.diameter > 0 ) || !src.mesh.Tris() )
	{
		return out;
	}
	const float screen = static_cast<float>( std::max( 1u, shape.threshold ) );
	const float px = src.diameter / screen;
	const bool normals = m_hasSmooth;
	const size_t tangentSets = normals ? m_source.tangentSets.size() : 0;
	const std::vector<Vector3>& points = shape.cutPositions;
	const size_t groups = Groups();
	const TriMesh& m0 = src.mesh;
	auto closest = [&]( const Vector3& p, uint32_t q ) { return ClosestOnTri( p, m0.P( q, 0 ), m0.P( q, 1 ), m0.P( q, 2 ) ); };
	auto weights = [&]( const Hit& h ) { return Bary( h.point, m0.P( h.tri, 0 ), m0.P( h.tri, 1 ), m0.P( h.tri, 2 ) ); };
	auto normalAt = [&]( const Hit& h ) {
		const auto w = weights( h );
		Vector3 r( 0, 0, 0 );
		for( size_t c = 0; c < 3; ++c )
		{
			r = r + src.nrm[m0.idx[h.tri * 3 + c]] * w[c];
		}
		return Unit( r );
	};

	// Smooth region of each shape triangle: the one most of its samples land on
	const size_t shapeTris = shape.indices.size() / 3;
	std::vector<uint32_t> smoothLabel( shapeTris, 0 );
	if( normals )
	{
		Parallel( shapeTris, [&]( size_t t ) {
			const Vector3 a = shape.positions[shape.indices[t * 3]];
			const Vector3 b = shape.positions[shape.indices[t * 3 + 1]];
			const Vector3 c = shape.positions[shape.indices[t * 3 + 2]];
			const Vector3 an = Cross( b - a, c - a ) * 0.5f;
			const Vector3 nn = Unit( an );
			const uint32_t area = t < shape.triangleAreas.size() ? shape.triangleAreas[t] : 0;
			const float areaPx = Length( an ) / ( px * px );
			const int n = std::max( MIN_VOTE_GRID, std::min( MAX_VOTE_GRID, static_cast<int>( std::ceil( std::sqrt( 2 * areaPx ) / 0.4f ) ) ) );
			std::unordered_map<uint32_t, int> votes;
			for( int i = 0; i < n; ++i )
			{
				for( int j = 0; j < n - i; ++j )
				{
					const float u = ( static_cast<float>( i ) + 1.f / 3 ) / static_cast<float>( n );
					const float v = ( static_cast<float>( j ) + 1.f / 3 ) / static_cast<float>( n );
					const Vector3 p = a + ( b - a ) * u + ( c - a ) * v;
					float r2 = FLT_MAX;
					uint32_t s = src.bvh.Nearest( p, r2, [&]( uint32_t q ) { return m0.area[q] == area && Dot( Unit( m0.AreaNormal( q ) ), nn ) > FACING_DOT; } );
					if( s == NO_INDEX )
					{
						r2 = FLT_MAX;
						s = src.bvh.Nearest( p, r2, [&]( uint32_t q ) { return m0.area[q] == area; } );
					}
					if( s == NO_INDEX )
					{
						r2 = FLT_MAX;
						s = src.bvh.Nearest( p, r2, []( uint32_t ) { return true; } );
					}
					++votes[src.smooth[s]];
				}
			}
			uint32_t best = 0;
			int top = -1;
			for( const auto& [label, count] : votes )
			{
				if( count > top || ( count == top && label < best ) )
				{
					top = count;
					best = label;
				}
			}
			smoothLabel[t] = best;
		} );
	}

	// Each cut triangle's label per group
	std::vector<uint32_t> label( tris * groups );
	for( size_t t = 0; t < tris; ++t )
	{
		for( size_t s = 0; s < sets; ++s )
		{
			const uint32_t named = shape.cutCharts[t * sets + s];
			label[t * groups + s] = named < m0.Tris() ? src.chart[s][named] : NO_INDEX;
		}
		if( normals )
		{
			label[t * groups + m_smoothGroup] = smoothLabel[shape.cutShapeTriangle[t]];
		}
		label[t * groups + m_areaGroup] = shape.cutTriangleAreas[t];
	}

	// Lookups, once per point and region; with insets, the mean direction into the triangles that share them
	std::unordered_map<LookupKey, uint32_t, LookupKeyHash> keyIndex;
	std::vector<LookupKey> keys;
	std::vector<Vector3> insetDir;
	std::vector<uint32_t> cornerKey( tris * 3 * groups );
	for( size_t t = 0; t < tris; ++t )
	{
		const Vector3 cen = ( points[shape.cutIndices[t * 3]] + points[shape.cutIndices[t * 3 + 1]] + points[shape.cutIndices[t * 3 + 2]] ) * ( 1.f / 3 );
		for( size_t c = 0; c < 3; ++c )
		{
			const uint32_t id = shape.cutIndices[t * 3 + c];
			const Vector3 d = Unit( cen - points[id] );
			for( size_t g = 0; g < groups; ++g )
			{
				const LookupKey key{ id, static_cast<uint32_t>( g ), label[t * groups + g] };
				auto [it, fresh] = keyIndex.emplace( key, static_cast<uint32_t>( keys.size() ) );
				if( fresh )
				{
					keys.push_back( key );
					insetDir.emplace_back( 0.f, 0.f, 0.f );
				}
				insetDir[it->second] = insetDir[it->second] + d;
				cornerKey[( t * 3 + c ) * groups + g] = it->second;
			}
		}
	}
	auto insetFor = [&]( size_t g ) { return g == m_smoothGroup && normals ? options.cornerNormals : options.uvInsets; };
	std::vector<Hit> hits( keys.size() );
	Parallel( keys.size(), [&]( size_t k ) {
		const LookupKey& key = keys[k];
		const Vector3 p = points[key.id];
		const auto& labels = *m_groupLabel[key.group];
		auto inRegion = [&]( uint32_t q ) { return labels[q] == key.label; };
		// Testing a few of the region's own triangles first bounds the search; a filtered search for a small region would visit most of the mesh
		const auto found = m_groupTris[key.group].find( key.label );
		const std::vector<uint32_t>* list = found == m_groupTris[key.group].end() ? nullptr : &found->second;
		float r2 = FLT_MAX;
		uint32_t s = NO_INDEX;
		if( list )
		{
			const size_t step = list->size() <= CHART_SCAN ? 1 : list->size() / CHART_PROBES;
			for( size_t i = 0; i < list->size(); i += step )
			{
				const Vector3 d = closest( p, ( *list )[i] ) - p;
				if( Dot( d, d ) < r2 || s == NO_INDEX )
				{
					r2 = Dot( d, d );
					s = ( *list )[i];
				}
			}
		}
		if( !list || list->size() > CHART_SCAN )
		{
			const uint32_t closer = src.bvh.Nearest( p, r2, inRegion );
			if( closer != NO_INDEX )
			{
				s = closer;
			}
		}
		if( s == NO_INDEX )
		{
			r2 = FLT_MAX;
			s = src.bvh.Nearest( p, r2, []( uint32_t ) { return true; } );
		}
		Hit h{ s, closest( p, s ) };
		if( insetFor( key.group ) && Length( insetDir[k] ) > 1e-6f && list )
		{
			const Vector3 q = p + Unit( insetDir[k] ) * ( INSET_PX * px );
			float q2 = Dot( h.point - q, h.point - q ) * 1.01f + 1e-20f;
			const uint32_t s2 = src.bvh.Nearest( q, q2, inRegion );
			if( s2 != NO_INDEX )
			{
				h = { s2, closest( q, s2 ) };
			}
		}
		hits[k] = h;
	} );

	// The group whose lookup point each tangent set uses: the UV set with its usage index, else the first UV set, else the smooth region
	std::vector<size_t> tangentGroup( tangentSets, m_smoothGroup );
	for( size_t k = 0; k < tangentSets; ++k )
	{
		if( sets )
		{
			tangentGroup[k] = 0;
		}
		for( size_t s = 0; s < sets && s < m_source.uvUsageIndices.size(); ++s )
		{
			if( m_source.uvUsageIndices[s] == m_source.tangentSets[k].usageIndex )
			{
				tangentGroup[k] = s;
			}
		}
		out.tangentUsageIndices.push_back( m_source.tangentSets[k].usageIndex );
	}
	// Elements that aren't rebuilt come from the first UV set's lookup, else the smooth region's, else the area's: all inside the triangle's area
	const size_t copyGroup = sets ? 0 : ( normals ? m_smoothGroup : m_areaGroup );
	const float splitCos = std::cos( options.normalSplitAngle * DEGREES );

	std::vector<Corner> corners( tris * 3 );
	Parallel( corners.size(), [&]( size_t i ) {
		const size_t t = i / 3;
		const uint32_t id = shape.cutIndices[i];
		const Vector3& p = points[id];
		Corner& cr = corners[i];
		cr.id = id;
		auto hitOf = [&]( size_t g ) -> const Hit& { return hits[cornerKey[i * groups + g]]; };
		cr.uvs.resize( sets );
		for( size_t s = 0; s < sets; ++s )
		{
			const Hit& h = hitOf( s );
			const auto w = weights( h );
			Vector2 uv( 0, 0 );
			for( size_t c = 0; c < 3; ++c )
			{
				const Vector2& q = src.uv[s][m0.idx[h.tri * 3 + c]];
				uv.x += q.x * w[c];
				uv.y += q.y * w[c];
			}
			cr.uvs[s] = uv;
		}
		{
			const Hit& h = hitOf( copyGroup );
			const auto w = weights( h );
			const size_t c = static_cast<size_t>( std::max_element( w.begin(), w.end() ) - w.begin() );
			cr.sourceVertex = m0.idx[h.tri * 3 + c];
		}
		bool candidate = false;
		if( normals )
		{
			const Hit& h = hitOf( m_smoothGroup );
			cr.n0 = normalAt( h );
			cr.nSplit = cr.n0;
			if( options.cornerNormals )
			{
				// The shared normal stays unless this corner's own side of a crease differs by more than the split angle: then the vertex splits
				const uint32_t sm = label[t * groups + m_smoothGroup];
				const Vector3 cen = ( points[shape.cutIndices[t * 3]] + points[shape.cutIndices[t * 3 + 1]] + points[shape.cutIndices[t * 3 + 2]] ) * ( 1.f / 3 );
				const Vector3 q = p + Unit( cen - p ) * ( INSET_PX * px );
				float r2 = Dot( h.point - q, h.point - q ) * 1.01f + 1e-20f;
				const uint32_t s2 = src.bvh.Nearest( q, r2, [&]( uint32_t o ) { return src.smooth[o] == sm; } );
				Vector3 nc = s2 != NO_INDEX ? normalAt( { s2, closest( q, s2 ) } ) : cr.n0;
				if( options.normalReach > 0 )
				{
					// Of LOD0 within reach of the corner (its smooth region), the normal that fits the LOD triangle's face best
					const uint32_t st = shape.cutShapeTriangle[t];
					const Vector3 a = shape.positions[shape.indices[st * 3]];
					const Vector3 face = Unit( Cross( shape.positions[shape.indices[st * 3 + 1]] - a, shape.positions[shape.indices[st * 3 + 2]] - a ) );
					const float reach = Length( h.point - p ) + options.normalReach * px;
					float reach2 = reach * reach;
					float bestDot = -2;
					src.bvh.Nearest( p, reach2, [&]( uint32_t o ) {
						if( src.smooth[o] != sm )
						{
							return false;
						}
						const Vector3 on = closest( p, o );
						if( Dot( on - p, on - p ) > reach * reach )
						{
							return false;
						}
						const Vector3 cand = normalAt( { o, on } );
						if( Dot( cand, face ) > bestDot )
						{
							bestDot = Dot( cand, face );
							nc = cand;
						}
						return false; // keep the search radius: every triangle within reach is looked at
					} );
				}
				if( Dot( nc, cr.n0 ) < splitCos )
				{
					cr.nSplit = nc;
					candidate = true;
					cr.deg = std::acos( std::clamp( Dot( nc, cr.n0 ), -1.f, 1.f ) ) / DEGREES;
				}
			}
			for( size_t k = 0; k < tangentSets; ++k )
			{
				const LodTangentSet& set = m_source.tangentSets[k];
				const Hit& th = hitOf( tangentGroup[k] );
				const auto w = weights( th );
				Vector3 tg( 0, 0, 0 );
				for( size_t c = 0; c < 3; ++c )
				{
					tg = tg + set.tangents[m0.idx[th.tri * 3 + c]] * w[c];
				}
				// Handedness of LOD0's frame at the lookup triangle's first corner
				const uint32_t v0 = m0.idx[th.tri * 3];
				const float sign = Dot( Cross( set.tangents[v0], src.nrm[v0] ), set.binormals[v0] ) >= 0 ? 1.f : -1.f;
				const Vector3 t0 = Orthonormal( tg, cr.n0, set.tangents[v0] );
				cr.t0.push_back( t0 );
				cr.b0.push_back( Cross( t0, cr.n0 ) * sign );
				if( candidate )
				{
					const Vector3 ts = Orthonormal( tg, cr.nSplit, set.tangents[v0] );
					cr.tSplit.push_back( ts );
					cr.bSplit.push_back( Cross( ts, cr.nSplit ) * sign );
				}
			}
		}
		auto keyOf = [&]( const Vector3& n, const std::vector<Vector3>& tangents, const std::vector<Vector3>& binormals ) {
			std::vector<uint32_t> key{ shape.cutTriangleAreas[t], FloatBits( p.x ), FloatBits( p.y ), FloatBits( p.z ) };
			for( const Vector2& uv : cr.uvs )
			{
				key.push_back( Quantized( uv.x ) );
				key.push_back( Quantized( uv.y ) );
			}
			if( normals )
			{
				for( const float f : { n.x, n.y, n.z } )
				{
					key.push_back( Quantized( f ) );
				}
			}
			for( size_t k = 0; k < tangents.size(); ++k )
			{
				for( const float f : { tangents[k].x, tangents[k].y, tangents[k].z, binormals[k].x, binormals[k].y, binormals[k].z } )
				{
					key.push_back( Quantized( f ) );
				}
			}
			return key;
		};
		cr.key0 = keyOf( cr.n0, cr.t0, cr.b0 );
		if( candidate )
		{
			cr.keySplit = keyOf( cr.nSplit, cr.tSplit, cr.bSplit );
		}
	} );

	// Corner splits: every candidate is taken unless the allowance caps them. Candidates with the same split vertex form one group (one new vertex at most),
	// taken by angle, largest first. One that would go over the budget, and every later one that adds a vertex, keeps the shared normal.
	std::map<std::vector<uint32_t>, int> uses; // corners on each vertex under the current choices
	for( const auto& c : corners )
	{
		++uses[c.key0];
	}
	out.unsplitVertices = uses.size();
	std::map<std::vector<uint32_t>, std::vector<uint32_t>> groupOf;
	for( uint32_t i = 0; i < static_cast<uint32_t>( corners.size() ); ++i )
	{
		if( !corners[i].keySplit.empty() )
		{
			groupOf[corners[i].keySplit].push_back( i );
		}
	}
	struct SplitGroup
	{
		const std::vector<uint32_t>* key;
		const std::vector<uint32_t>* members;
		float deg;
	};
	std::vector<SplitGroup> splitGroups;
	for( const auto& [key, members] : groupOf )
	{
		float deg = 0;
		for( const uint32_t i : members )
		{
			deg = std::max( deg, corners[i].deg );
		}
		splitGroups.push_back( { &key, &members, deg } );
	}
	std::stable_sort( splitGroups.begin(), splitGroups.end(), []( const SplitGroup& a, const SplitGroup& b ) { return a.deg > b.deg; } );
	const double percent = options.limitNormalSplits ? options.splitAllowance * ( 1 - SizeRamp( screen, options.allowanceFullSize, options.allowanceZeroSize ) ) : 0;
	const double budget = options.limitNormalSplits ? percent / 100 * static_cast<double>( out.unsplitVertices ) : std::numeric_limits<double>::max();
	out.splitBudget = options.limitNormalSplits ? static_cast<size_t>( budget ) : 0;
	std::vector<char> take( corners.size(), 0 );
	bool full = false; // a candidate that adds a vertex didn't fit: later ones that add a vertex aren't taken either
	long long added = 0;
	for( const SplitGroup& g : splitGroups )
	{
		std::map<const std::vector<uint32_t>*, int> from; // the unsplit keys this group's corners leave, and how many corners leave each
		{
			std::map<std::vector<uint32_t>, const std::vector<uint32_t>*> canonical;
			for( const uint32_t i : *g.members )
			{
				++from[canonical.emplace( corners[i].key0, &corners[i].key0 ).first->second];
			}
		}
		const auto u = uses.find( *g.key );
		long long cost = u != uses.end() && u->second > 0 ? 0 : 1;
		for( const auto& [key, n] : from )
		{
			cost -= uses[*key] == n ? 1 : 0;
		}
		if( cost > 0 && ( full || static_cast<double>( added + cost ) > budget ) )
		{
			full = true;
			continue;
		}
		for( const auto& [key, n] : from )
		{
			uses[*key] -= n;
		}
		uses[*g.key] += static_cast<int>( g.members->size() );
		for( const uint32_t i : *g.members )
		{
			take[i] = 1;
		}
		added += cost;
	}

	// Vertices
	out.uvSets.resize( sets );
	out.tangents.resize( tangentSets );
	out.binormals.resize( tangentSets );
	std::map<std::vector<uint32_t>, uint32_t> vertexOf;
	std::vector<uint32_t> idx;
	idx.reserve( corners.size() );
	for( size_t i = 0; i < corners.size(); ++i )
	{
		const Corner& c = corners[i];
		const bool split = take[i] != 0;
		auto [it, fresh] = vertexOf.emplace( split ? c.keySplit : c.key0, static_cast<uint32_t>( out.positions.size() ) );
		if( fresh )
		{
			out.positions.push_back( points[c.id] );
			if( normals )
			{
				out.normals.push_back( split ? c.nSplit : c.n0 );
			}
			for( size_t s = 0; s < sets; ++s )
			{
				out.uvSets[s].push_back( c.uvs[s] );
			}
			for( size_t k = 0; k < tangentSets; ++k )
			{
				out.tangents[k].push_back( split ? c.tSplit[k] : c.t0[k] );
				out.binormals[k].push_back( split ? c.bSplit[k] : c.b0[k] );
			}
			out.sourceVertex.push_back( c.sourceVertex );
		}
		idx.push_back( it->second );
	}

	// UV refit: least-squares UVs per vertex. Every triangle is sampled; a sample's target is the UV of the closest point of the triangle's own chart in LOD0
	// (within REFIT_REACH_PX). Vertex UVs are then moved to fit those targets (damped Jacobi steps on the normal equations).
	for( size_t s = 0; s < sets && options.uvRefitIterations > 0; ++s )
	{
		struct Sample
		{
			std::array<float, 3> w;
			Vector2 uv;
		};
		std::vector<std::vector<Sample>> per( tris );
		Parallel( tris, [&]( size_t t ) {
			const Vector3 a = out.positions[idx[t * 3]];
			const Vector3 b = out.positions[idx[t * 3 + 1]];
			const Vector3 c = out.positions[idx[t * 3 + 2]];
			const float area = Length( Cross( b - a, c - a ) ) * 0.5f / ( px * px );
			const int n = std::max( 2, std::min( 12, static_cast<int>( std::ceil( std::sqrt( 2 * area ) ) ) ) );
			const uint32_t chart = label[t * groups + s];
			for( int i = 0; i < n; ++i )
			{
				for( int j = 0; j < n - i; ++j )
				{
					const float u = ( static_cast<float>( i ) + 1.f / 3 ) / static_cast<float>( n );
					const float v = ( static_cast<float>( j ) + 1.f / 3 ) / static_cast<float>( n );
					const std::array<float, 3> w{ 1 - u - v, u, v };
					const Vector3 p = a * w[0] + b * w[1] + c * w[2];
					float r2 = REFIT_REACH_PX * REFIT_REACH_PX * px * px;
					const uint32_t q = src.bvh.Nearest( p, r2, [&]( uint32_t o ) { return src.chart[s][o] == chart; } );
					if( q == NO_INDEX )
					{
						continue;
					}
					const auto bw = weights( { q, closest( p, q ) } );
					Vector2 uv( 0, 0 );
					for( size_t k = 0; k < 3; ++k )
					{
						const Vector2& x = src.uv[s][m0.idx[q * 3 + k]];
						uv.x += x.x * bw[k];
						uv.y += x.y * bw[k];
					}
					per[t].push_back( { w, uv } );
				}
			}
		} );
		auto& uvs = out.uvSets[s];
		for( uint32_t step = 0; step < options.uvRefitIterations; ++step )
		{
			std::vector<std::array<double, 3>> acc( uvs.size() ); // sum w * residual (u, v), sum w^2
			for( size_t t = 0; t < tris; ++t )
			{
				for( const Sample& x : per[t] )
				{
					double ru = -x.uv.x;
					double rv = -x.uv.y;
					for( size_t c = 0; c < 3; ++c )
					{
						ru += static_cast<double>( uvs[idx[t * 3 + c]].x ) * x.w[c];
						rv += static_cast<double>( uvs[idx[t * 3 + c]].y ) * x.w[c];
					}
					for( size_t c = 0; c < 3; ++c )
					{
						auto& a = acc[idx[t * 3 + c]];
						a[0] += x.w[c] * ru;
						a[1] += x.w[c] * rv;
						a[2] += static_cast<double>( x.w[c] ) * x.w[c];
					}
				}
			}
			for( size_t v = 0; v < uvs.size(); ++v )
			{
				if( acc[v][2] > 0 )
				{
					uvs[v].x -= static_cast<float>( REFIT_DAMPING * acc[v][0] / acc[v][2] );
					uvs[v].y -= static_cast<float>( REFIT_DAMPING * acc[v][1] / acc[v][2] );
				}
			}
		}
	}

	// Locked vertices: those at the position of a locked LOD0 vertex
	if( !m_lockedAt.empty() )
	{
		out.lockedSource.assign( out.positions.size(), NO_INDEX );
		for( size_t v = 0; v < out.positions.size(); ++v )
		{
			const Vector3& p = out.positions[v];
			const auto it = m_lockedAt.find( PositionHash( p ) );
			if( it == m_lockedAt.end() )
			{
				continue;
			}
			for( const uint32_t q : it->second )
			{
				const Vector3& l = m0.pos[q];
				if( l.x == p.x && l.y == p.y && l.z == p.z )
				{
					out.lockedSource[v] = q;
					break;
				}
			}
		}
	}

	// Triangles grouped by area
	std::vector<uint32_t> order( tris );
	for( uint32_t t = 0; t < static_cast<uint32_t>( tris ); ++t )
	{
		order[t] = t;
	}
	std::stable_sort( order.begin(), order.end(), [&]( uint32_t a, uint32_t b ) { return shape.cutTriangleAreas[a] < shape.cutTriangleAreas[b]; } );
	out.indices.reserve( idx.size() );
	out.triangleAreas.reserve( tris );
	for( const uint32_t t : order )
	{
		out.indices.insert( out.indices.end(), { idx[t * 3], idx[t * 3 + 1], idx[t * 3 + 2] } );
		out.triangleAreas.push_back( shape.cutTriangleAreas[t] );
	}
	return out;
}

LodAttributes RebuildLodAttributes( const LodSourceMesh& source, const LodShape& shape, const MeshOptimizerRebuildOptions& options )
{
	const Source src( source );
	const Rebuilder rebuilder( src, source );
	return rebuilder.Rebuild( shape, options );
}

cmf::MeshLod WriteMeshLod( const cmf::Mesh& mesh, const LodAttributes& lod, uint32_t threshold, cmf::MemoryAllocator& allocator, cmf::BufferManager& bufferAllocator )
{
	const cmf::MeshLod& lod0 = mesh.lods[0];
	const uint32_t stride = lod0.vb.stride;
	const auto vertexCount = static_cast<uint32_t>( lod.positions.size() );
	const uint32_t vertexCount0 = cmf::GetStreamElementCount( lod0.vb );
	cmf::MeshLod out;
	out.threshold = threshold;
	out.vb = bufferAllocator.AllocateBuffer( nullptr, vertexCount * stride, stride );

	// Every element starts as a copy of its source vertex
	{
		auto* dst = static_cast<uint8_t*>( bufferAllocator.GetData( out.vb ) );
		const auto* src = static_cast<const uint8_t*>( bufferAllocator.GetData( lod0.vb ) );
		for( uint32_t v = 0; v < vertexCount; ++v )
		{
			if( lod.sourceVertex[v] >= vertexCount0 )
			{
				throw std::runtime_error( "LOD rebuild: source vertex out of range in mesh " + ToStdString( mesh.name ) );
			}
			std::memcpy( dst + static_cast<size_t>( v ) * stride, src + static_cast<size_t>( lod.sourceVertex[v] ) * stride, stride );
		}
	}
	auto write = [&]( const cmf::VertexElement& element, const auto& values ) {
		using T = std::decay_t<decltype( values[0] )>;
		const cmf::BufferElementStream<T> stream( element, out.vb, bufferAllocator );
		for( uint32_t v = 0; v < vertexCount; ++v )
		{
			stream.set( v, values[v] );
		}
	};
	for( const auto& element : mesh.decl )
	{
		switch( element.usage )
		{
		case cmf::Usage::Position:
			if( element.usageIndex == 0 )
			{
				write( element, lod.positions );
			}
			break;
		case cmf::Usage::Normal:
			if( element.usageIndex == 0 && !lod.normals.empty() )
			{
				write( element, lod.normals );
			}
			break;
		case cmf::Usage::TexCoord:
			for( size_t s = 0; s < lod.uvSets.size() && s < lod.uvUsageIndices.size(); ++s )
			{
				if( lod.uvUsageIndices[s] == element.usageIndex )
				{
					write( element, lod.uvSets[s] );
				}
			}
			break;
		case cmf::Usage::Tangent:
		case cmf::Usage::Binormal:
			for( size_t k = 0; k < lod.tangents.size(); ++k )
			{
				if( lod.tangentUsageIndices[k] == element.usageIndex )
				{
					write( element, element.usage == cmf::Usage::Tangent ? lod.tangents[k] : lod.binormals[k] );
				}
			}
			break;
		case cmf::Usage::Color:
			if( element.usageIndex == LOCKED_VERTEX_USAGE_INDEX )
			{
				// Locked only where a locked LOD0 vertex is: its value there, elsewhere the copied value with the lock (red) cleared
				const cmf::ConstBufferElementStream<Vector4> source( element, lod0.vb, bufferAllocator );
				const cmf::BufferElementStream<Vector4> stream( element, out.vb, bufferAllocator );
				for( uint32_t v = 0; v < vertexCount; ++v )
				{
					const uint32_t locked = lod.lockedSource.empty() ? NO_INDEX : lod.lockedSource[v];
					Vector4 value = locked != NO_INDEX ? source[locked] : stream[v];
					if( locked == NO_INDEX && value.x > 0 )
					{
						value.x = 0;
					}
					stream.set( v, value );
				}
			}
			break;
		default:
			break;
		}
	}

	out.ib = bufferAllocator.AllocateBuffer( lod.indices.data(), static_cast<uint32_t>( lod.indices.size() * sizeof( uint32_t ) ), sizeof( uint32_t ) );
	out.areas = allocator.AllocateSpan<cmf::LodMeshArea>( lod0.areas.size() );
	uint32_t first = 0;
	for( uint32_t a = 0; a < static_cast<uint32_t>( out.areas.size() ); ++a )
	{
		const auto count = static_cast<uint32_t>( std::count( lod.triangleAreas.begin(), lod.triangleAreas.end(), a ) );
		out.areas[a] = { first, count };
		first += count;
	}
	if( first != lod.triangleAreas.size() )
	{
		throw std::runtime_error( "LOD rebuild: a triangle has an unknown area in mesh " + ToStdString( mesh.name ) );
	}
	return out;
}
