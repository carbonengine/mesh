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
// An inset lookup only takes triangles at most this factor (plus INSET_SEARCH_EPSILON) farther than the plain lookup's point
constexpr float INSET_SEARCH_SLACK = 1.01f;
constexpr float INSET_SEARCH_EPSILON = 1e-20f;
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
// Vectors shorter than this have no direction
constexpr float MIN_DIRECTION_LENGTH = 1e-6f;
// Orthonormal's last resort: normals with |x| below this take the x axis as the tangent, others the y axis
constexpr float AXIS_FALLBACK_LIMIT = 0.9f;
// FNV-1a 64-bit hash
constexpr uint64_t FNV_OFFSET_BASIS = 1469598103934665603ull;
constexpr uint64_t FNV_PRIME = 1099511628211ull;
// Lookup key hash: odd multipliers that spread the id and label bits
constexpr uint64_t ID_HASH_MULTIPLIER = 0x9E3779B97F4A7C15ull;
constexpr uint64_t LABEL_HASH_MULTIPLIER = 0xC2B2AE3D27D4EB4Full;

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
	uint64_t h = FNV_OFFSET_BASIS;
	for( const uint32_t b : { FloatBits( p.x ), FloatBits( p.y ), FloatBits( p.z ) } )
	{
		h = ( h ^ b ) * FNV_PRIME;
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
		return static_cast<size_t>( ( static_cast<uint64_t>( k.id ) * ID_HASH_MULTIPLIER ) ^ ( static_cast<uint64_t>( k.label ) * LABEL_HASH_MULTIPLIER ) ^ k.group );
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
	if( Length( r ) > MIN_DIRECTION_LENGTH )
	{
		return Unit( r );
	}
	r = fallback - n * Dot( n, fallback );
	if( Length( r ) > MIN_DIRECTION_LENGTH )
	{
		return Unit( r );
	}
	r = std::fabs( n.x ) < AXIS_FALLBACK_LIMIT ? Vector3( 1, 0, 0 ) : Vector3( 0, 1, 0 );
	return Unit( r - n * Dot( n, r ) );
}

/** The label with the most votes; the smallest label on a tie. */
uint32_t MostVoted( const std::unordered_map<uint32_t, int>& votes )
{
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
	return best;
}

/** A Rebuilder's lookup groups. */
struct GroupTables
{
	// [group][LOD0 triangle]: label
	const std::vector<const std::vector<uint32_t>*>* label = nullptr;
	// [group]: label -> LOD0 triangles with that label
	const std::vector<std::unordered_map<uint32_t, std::vector<uint32_t>>>* tris = nullptr;
	// Locked LOD0 vertex by position hash
	const std::unordered_map<uint64_t, std::vector<uint32_t>>* lockedAt = nullptr;
	size_t smoothGroup = 0;
	size_t areaGroup = 0;
	bool hasSmooth = false;
};

/** Corner normal split candidates with the same split vertex: taken together, by their largest angle. */
struct SplitGroup
{
	const std::vector<uint32_t>* key;
	const std::vector<uint32_t>* members;
	float deg;
};

/** UV refit sample: barycentric weights on a LOD triangle and LOD0's UV there. */
struct RefitSample
{
	std::array<float, 3> w;
	Vector2 uv;
};

/** One run of Rebuilder::Rebuild: the LOD, its settings, and what each step leaves for the next. */
class RebuildPass
{
public:
	RebuildPass( const Source& src, const LodSourceMesh& source, const GroupTables& groups, const LodShape& shape, const MeshOptimizerRebuildOptions& options ) :
		m_src( &src ),
		m_source( &source ),
		m_groups( groups ),
		m_shape( &shape ),
		m_options( &options ),
		m_sets( src.uv.size() ),
		m_tris( shape.cutIndices.size() / 3 ),
		m_groupCount( groups.label->size() ),
		m_normals( groups.hasSmooth ),
		m_tangentSets( m_normals ? source.tangentSets.size() : 0 ),
		m_screen( static_cast<float>( std::max( 1u, shape.threshold ) ) ),
		m_px( src.diameter / m_screen )
	{
	}

	LodAttributes Run()
	{
		LodAttributes out;
		out.uvUsageIndices = m_source->uvUsageIndices;
		if( !m_tris || !( m_src->diameter > 0 ) || !m_src->mesh.Tris() )
		{
			return out;
		}
		LabelCutTriangles( SmoothLabels() );
		CollectLookups();
		m_hits.resize( m_keys.size() );
		Parallel( m_keys.size(), [&]( size_t k ) { m_hits[k] = LookUp( k ); } );
		ChooseTangentGroups( out );
		// Elements that aren't rebuilt come from the first UV set's lookup, else the smooth region's, else the area's: all inside the triangle's area
		if( m_sets )
		{
			m_copyGroup = 0;
		}
		else
		{
			m_copyGroup = m_normals ? m_groups.smoothGroup : m_groups.areaGroup;
		}
		m_splitCos = std::cos( m_options->normalSplitAngle * DEGREES );
		m_corners.resize( m_tris * 3 );
		Parallel( m_corners.size(), [&]( size_t i ) { BuildCorner( i ); } );
		ChooseSplits( out );
		BuildVertices( out );
		// UV refit: least-squares UVs per vertex. Every triangle is sampled; a sample's target is the UV of the closest point of the triangle's own chart in LOD0
		// (within REFIT_REACH_PX). Vertex UVs are then moved to fit those targets (damped Jacobi steps on the normal equations).
		for( size_t s = 0; s < m_sets && m_options->uvRefitIterations > 0; ++s )
		{
			RefitUvs( out, s );
		}
		FindLockedSources( out );
		SortTriangles( out );
		return out;
	}

private:
	[[nodiscard]] const TriMesh& M0() const
	{
		return m_src->mesh;
	}

	[[nodiscard]] Vector3 Closest( const Vector3& p, uint32_t q ) const
	{
		return ClosestOnTri( p, M0().P( q, 0 ), M0().P( q, 1 ), M0().P( q, 2 ) );
	}

	[[nodiscard]] std::array<float, 3> Weights( const Hit& h ) const
	{
		return Bary( h.point, M0().P( h.tri, 0 ), M0().P( h.tri, 1 ), M0().P( h.tri, 2 ) );
	}

	[[nodiscard]] Vector3 NormalAt( const Hit& h ) const
	{
		const auto w = Weights( h );
		Vector3 r( 0, 0, 0 );
		for( size_t c = 0; c < 3; ++c )
		{
			r = r + m_src->nrm[M0().idx[h.tri * 3 + c]] * w.at( c );
		}
		return Unit( r );
	}

	[[nodiscard]] Vector2 UvAt( const Hit& h, size_t s ) const
	{
		const auto w = Weights( h );
		Vector2 uv( 0, 0 );
		for( size_t c = 0; c < 3; ++c )
		{
			const Vector2& q = m_src->uv[s][M0().idx[h.tri * 3 + c]];
			uv.x += q.x * w.at( c );
			uv.y += q.y * w.at( c );
		}
		return uv;
	}

	[[nodiscard]] const Hit& HitOf( size_t corner, size_t group ) const
	{
		return m_hits[m_cornerKey[corner * m_groupCount + group]];
	}

	[[nodiscard]] Vector3 CutCentre( size_t t ) const
	{
		const std::vector<Vector3>& points = m_shape->cutPositions;
		const std::vector<uint32_t>& idx = m_shape->cutIndices;
		return ( points[idx[t * 3]] + points[idx[t * 3 + 1]] + points[idx[t * 3 + 2]] ) * ( 1.f / 3 );
	}

	/** The smooth region most samples of shape triangle t land on. */
	[[nodiscard]] uint32_t SmoothLabelOf( size_t t ) const
	{
		const LodShape& shape = *m_shape;
		const TriMesh& m0 = M0();
		const Vector3 a = shape.positions[shape.indices[t * 3]];
		const Vector3 b = shape.positions[shape.indices[t * 3 + 1]];
		const Vector3 c = shape.positions[shape.indices[t * 3 + 2]];
		const Vector3 an = Cross( b - a, c - a ) * 0.5f;
		const Vector3 nn = Unit( an );
		const uint32_t area = t < shape.triangleAreas.size() ? shape.triangleAreas[t] : 0;
		const float areaPx = Length( an ) / ( m_px * m_px );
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
				uint32_t s = m_src->bvh.Nearest( p, r2, [&]( uint32_t q ) { return m0.area[q] == area && Dot( Unit( m0.AreaNormal( q ) ), nn ) > FACING_DOT; } );
				if( s == NO_INDEX )
				{
					r2 = FLT_MAX;
					s = m_src->bvh.Nearest( p, r2, [&]( uint32_t q ) { return m0.area[q] == area; } );
				}
				if( s == NO_INDEX )
				{
					r2 = FLT_MAX;
					s = m_src->bvh.Nearest( p, r2, []( uint32_t ) { return true; } );
				}
				++votes[m_src->smooth[s]];
			}
		}
		return MostVoted( votes );
	}

	// Smooth region of each shape triangle: the one most of its samples land on
	[[nodiscard]] std::vector<uint32_t> SmoothLabels() const
	{
		const size_t shapeTris = m_shape->indices.size() / 3;
		std::vector<uint32_t> smoothLabel( shapeTris, 0 );
		if( m_normals )
		{
			Parallel( shapeTris, [&]( size_t t ) { smoothLabel[t] = SmoothLabelOf( t ); } );
		}
		return smoothLabel;
	}

	// Each cut triangle's label per group
	void LabelCutTriangles( const std::vector<uint32_t>& smoothLabel )
	{
		const LodShape& shape = *m_shape;
		m_label.resize( m_tris * m_groupCount );
		for( size_t t = 0; t < m_tris; ++t )
		{
			for( size_t s = 0; s < m_sets; ++s )
			{
				const uint32_t named = shape.cutCharts[t * m_sets + s];
				m_label[t * m_groupCount + s] = named < M0().Tris() ? m_src->chart[s][named] : NO_INDEX;
			}
			if( m_normals )
			{
				m_label[t * m_groupCount + m_groups.smoothGroup] = smoothLabel[shape.cutShapeTriangle[t]];
			}
			m_label[t * m_groupCount + m_groups.areaGroup] = shape.cutTriangleAreas[t];
		}
	}

	// Lookups, once per point and region; with insets, the mean direction into the triangles that share them
	void CollectLookups()
	{
		const std::vector<Vector3>& points = m_shape->cutPositions;
		std::unordered_map<LookupKey, uint32_t, LookupKeyHash> keyIndex;
		m_cornerKey.resize( m_tris * 3 * m_groupCount );
		for( size_t t = 0; t < m_tris; ++t )
		{
			const Vector3 cen = CutCentre( t );
			for( size_t c = 0; c < 3; ++c )
			{
				const uint32_t id = m_shape->cutIndices[t * 3 + c];
				const Vector3 d = Unit( cen - points[id] );
				for( size_t g = 0; g < m_groupCount; ++g )
				{
					const LookupKey key{ id, static_cast<uint32_t>( g ), m_label[t * m_groupCount + g] };
					auto [it, fresh] = keyIndex.emplace( key, static_cast<uint32_t>( m_keys.size() ) );
					if( fresh )
					{
						m_keys.push_back( key );
						m_insetDir.emplace_back( 0.f, 0.f, 0.f );
					}
					m_insetDir[it->second] = m_insetDir[it->second] + d;
					m_cornerKey[( t * 3 + c ) * m_groupCount + g] = it->second;
				}
			}
		}
	}

	[[nodiscard]] bool InsetFor( size_t g ) const
	{
		return g == m_groups.smoothGroup && m_normals ? m_options->cornerNormals : m_options->uvInsets;
	}

	/** The closest LOD0 point of lookup k's region (with insets, a hair inside the triangles that share it). */
	[[nodiscard]] Hit LookUp( size_t k ) const
	{
		const LookupKey& key = m_keys[k];
		const Vector3 p = m_shape->cutPositions[key.id];
		const auto& labels = *( *m_groups.label )[key.group];
		auto inRegion = [&]( uint32_t q ) { return labels[q] == key.label; };
		// Testing a few of the region's own triangles first bounds the search; a filtered search for a small region would visit most of the mesh
		const auto& regionTris = ( *m_groups.tris )[key.group];
		const auto found = regionTris.find( key.label );
		const std::vector<uint32_t>* list = found == regionTris.end() ? nullptr : &found->second;
		float r2 = FLT_MAX;
		uint32_t s = NO_INDEX;
		if( list )
		{
			const size_t step = list->size() <= CHART_SCAN ? 1 : list->size() / CHART_PROBES;
			for( size_t i = 0; i < list->size(); i += step )
			{
				const Vector3 d = Closest( p, ( *list )[i] ) - p;
				if( Dot( d, d ) < r2 || s == NO_INDEX )
				{
					r2 = Dot( d, d );
					s = ( *list )[i];
				}
			}
		}
		if( !list || list->size() > CHART_SCAN )
		{
			const uint32_t closer = m_src->bvh.Nearest( p, r2, inRegion );
			if( closer != NO_INDEX )
			{
				s = closer;
			}
		}
		if( s == NO_INDEX )
		{
			r2 = FLT_MAX;
			s = m_src->bvh.Nearest( p, r2, []( uint32_t ) { return true; } );
		}
		Hit h{ s, Closest( p, s ) };
		if( InsetFor( key.group ) && Length( m_insetDir[k] ) > MIN_DIRECTION_LENGTH && list )
		{
			const Vector3 q = p + Unit( m_insetDir[k] ) * ( INSET_PX * m_px );
			float q2 = Dot( h.point - q, h.point - q ) * INSET_SEARCH_SLACK + INSET_SEARCH_EPSILON;
			const uint32_t s2 = m_src->bvh.Nearest( q, q2, inRegion );
			if( s2 != NO_INDEX )
			{
				h = { s2, Closest( q, s2 ) };
			}
		}
		return h;
	}

	// The group whose lookup point each tangent set uses: the UV set with its usage index, else the first UV set, else the smooth region
	void ChooseTangentGroups( LodAttributes& out )
	{
		m_tangentGroup.assign( m_tangentSets, m_groups.smoothGroup );
		for( size_t k = 0; k < m_tangentSets; ++k )
		{
			if( m_sets )
			{
				m_tangentGroup[k] = 0;
			}
			for( size_t s = 0; s < m_sets && s < m_source->uvUsageIndices.size(); ++s )
			{
				if( m_source->uvUsageIndices[s] == m_source->tangentSets[k].usageIndex )
				{
					m_tangentGroup[k] = s;
				}
			}
			out.tangentUsageIndices.push_back( m_source->tangentSets[k].usageIndex );
		}
	}

	/** Of LOD0 within reach of corner point p (in smooth region sm), the normal that fits the face best; nc if none fits better. */
	[[nodiscard]] Vector3 BestFittingNormal( const Vector3& p, const Hit& h, uint32_t sm, const Vector3& face, Vector3 nc ) const
	{
		const float reach = Length( h.point - p ) + m_options->normalReach * m_px;
		float reach2 = reach * reach;
		float bestDot = -2;
		m_src->bvh.Nearest( p, reach2, [&]( uint32_t o ) {
			if( m_src->smooth[o] != sm )
			{
				return false;
			}
			const Vector3 on = Closest( p, o );
			if( Dot( on - p, on - p ) > reach * reach )
			{
				return false;
			}
			const Vector3 cand = NormalAt( { o, on } );
			if( Dot( cand, face ) > bestDot )
			{
				bestDot = Dot( cand, face );
				nc = cand;
			}
			return false; // keep the search radius: every triangle within reach is looked at
		} );
		return nc;
	}

	/** Corner i's shared normal and, with cornerNormals, its split normal. Returns true if the corner is a split candidate. */
	bool CornerNormal( Corner& cr, size_t i ) const
	{
		const size_t t = i / 3;
		const Vector3& p = m_shape->cutPositions[cr.id];
		const Hit& h = HitOf( i, m_groups.smoothGroup );
		cr.n0 = NormalAt( h );
		cr.nSplit = cr.n0;
		if( !m_options->cornerNormals )
		{
			return false;
		}
		// The shared normal stays unless this corner's own side of a crease differs by more than the split angle: then the vertex splits
		const uint32_t sm = m_label[t * m_groupCount + m_groups.smoothGroup];
		const Vector3 q = p + Unit( CutCentre( t ) - p ) * ( INSET_PX * m_px );
		float r2 = Dot( h.point - q, h.point - q ) * INSET_SEARCH_SLACK + INSET_SEARCH_EPSILON;
		const uint32_t s2 = m_src->bvh.Nearest( q, r2, [&]( uint32_t o ) { return m_src->smooth[o] == sm; } );
		Vector3 nc = s2 != NO_INDEX ? NormalAt( { s2, Closest( q, s2 ) } ) : cr.n0;
		if( m_options->normalReach > 0 )
		{
			// Of LOD0 within reach of the corner (its smooth region), the normal that fits the LOD triangle's face best
			const LodShape& shape = *m_shape;
			const uint32_t st = shape.cutShapeTriangle[t];
			const Vector3 a = shape.positions[shape.indices[st * 3]];
			const Vector3 face = Unit( Cross( shape.positions[shape.indices[st * 3 + 1]] - a, shape.positions[shape.indices[st * 3 + 2]] - a ) );
			nc = BestFittingNormal( p, h, sm, face, nc );
		}
		if( !( Dot( nc, cr.n0 ) < m_splitCos ) )
		{
			return false;
		}
		cr.nSplit = nc;
		cr.deg = std::acos( std::clamp( Dot( nc, cr.n0 ), -1.f, 1.f ) ) / DEGREES;
		return true;
	}

	void CornerTangents( Corner& cr, size_t i, bool candidate ) const
	{
		const TriMesh& m0 = M0();
		for( size_t k = 0; k < m_tangentSets; ++k )
		{
			const LodTangentSet& set = m_source->tangentSets[k];
			const Hit& th = HitOf( i, m_tangentGroup[k] );
			const auto w = Weights( th );
			Vector3 tg( 0, 0, 0 );
			for( size_t c = 0; c < 3; ++c )
			{
				tg = tg + set.tangents[m0.idx[th.tri * 3 + c]] * w.at( c );
			}
			// Handedness of LOD0's frame at the lookup triangle's first corner
			const uint32_t v0 = m0.idx[th.tri * 3];
			const float sign = Dot( Cross( set.tangents[v0], m_src->nrm[v0] ), set.binormals[v0] ) >= 0 ? 1.f : -1.f;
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

	/** Corners with the same key share a vertex. */
	[[nodiscard]] std::vector<uint32_t> CornerKey( const Corner& cr, size_t t, const Vector3& n, const std::vector<Vector3>& tangents, const std::vector<Vector3>& binormals ) const
	{
		const Vector3& p = m_shape->cutPositions[cr.id];
		std::vector<uint32_t> key{ m_shape->cutTriangleAreas[t], FloatBits( p.x ), FloatBits( p.y ), FloatBits( p.z ) };
		for( const Vector2& uv : cr.uvs )
		{
			key.push_back( Quantized( uv.x ) );
			key.push_back( Quantized( uv.y ) );
		}
		if( m_normals )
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
	}

	void BuildCorner( size_t i )
	{
		const size_t t = i / 3;
		Corner& cr = m_corners[i];
		cr.id = m_shape->cutIndices[i];
		cr.uvs.resize( m_sets );
		for( size_t s = 0; s < m_sets; ++s )
		{
			cr.uvs[s] = UvAt( HitOf( i, s ), s );
		}
		{
			const Hit& h = HitOf( i, m_copyGroup );
			const auto w = Weights( h );
			const auto c = static_cast<size_t>( std::max_element( w.begin(), w.end() ) - w.begin() );
			cr.sourceVertex = M0().idx[h.tri * 3 + c];
		}
		bool candidate = false;
		if( m_normals )
		{
			candidate = CornerNormal( cr, i );
			CornerTangents( cr, i, candidate );
		}
		cr.key0 = CornerKey( cr, t, cr.n0, cr.t0, cr.b0 );
		if( candidate )
		{
			cr.keySplit = CornerKey( cr, t, cr.nSplit, cr.tSplit, cr.bSplit );
		}
	}

	/** Split groups by largest angle, largest first. groupOf: split key -> corners. */
	[[nodiscard]] std::vector<SplitGroup> SplitGroupsByAngle( const std::map<std::vector<uint32_t>, std::vector<uint32_t>>& groupOf ) const
	{
		std::vector<SplitGroup> splitGroups;
		for( const auto& [key, members] : groupOf )
		{
			float deg = 0;
			for( const uint32_t i : members )
			{
				deg = std::max( deg, m_corners[i].deg );
			}
			splitGroups.push_back( { &key, &members, deg } );
		}
		std::stable_sort( splitGroups.begin(), splitGroups.end(), []( const SplitGroup& a, const SplitGroup& b ) { return a.deg > b.deg; } );
		return splitGroups;
	}

	/** What taking a split group would do: from gets the unsplit vertices its corners leave (and how many corners leave each). Returns the vertices it adds. */
	int64_t CostOf( const SplitGroup& g, std::map<std::vector<uint32_t>, int>& uses, std::map<const std::vector<uint32_t>*, int>& from ) const
	{
		{
			std::map<std::vector<uint32_t>, const std::vector<uint32_t>*> canonical;
			for( const uint32_t i : *g.members )
			{
				++from[canonical.emplace( m_corners[i].key0, &m_corners[i].key0 ).first->second];
			}
		}
		const auto u = uses.find( *g.key );
		int64_t cost = u != uses.end() && u->second > 0 ? 0 : 1;
		for( const auto& [key, n] : from )
		{
			cost -= uses[*key] == n ? 1 : 0;
		}
		return cost;
	}

	// Corner splits: every candidate is taken unless the allowance caps them. Candidates with the same split vertex form one group (one new vertex at most),
	// taken by angle, largest first. One that would go over the budget, and every later one that adds a vertex, keeps the shared normal.
	void ChooseSplits( LodAttributes& out )
	{
		std::map<std::vector<uint32_t>, int> uses; // corners on each vertex under the current choices
		for( const auto& c : m_corners )
		{
			++uses[c.key0];
		}
		out.unsplitVertices = uses.size();
		std::map<std::vector<uint32_t>, std::vector<uint32_t>> groupOf;
		for( uint32_t i = 0; i < static_cast<uint32_t>( m_corners.size() ); ++i )
		{
			if( !m_corners[i].keySplit.empty() )
			{
				groupOf[m_corners[i].keySplit].push_back( i );
			}
		}
		const MeshOptimizerRebuildOptions& options = *m_options;
		const double percent = options.limitNormalSplits ? options.splitAllowance * ( 1 - SizeRamp( m_screen, options.allowanceFullSize, options.allowanceZeroSize ) ) : 0;
		const double budget = options.limitNormalSplits ? percent / 100 * static_cast<double>( out.unsplitVertices ) : std::numeric_limits<double>::max();
		out.splitBudget = options.limitNormalSplits ? static_cast<size_t>( budget ) : 0;
		m_take.assign( m_corners.size(), 0 );
		bool full = false; // a candidate that adds a vertex didn't fit: later ones that add a vertex aren't taken either
		int64_t added = 0;
		for( const SplitGroup& g : SplitGroupsByAngle( groupOf ) )
		{
			std::map<const std::vector<uint32_t>*, int> from;
			const int64_t cost = CostOf( g, uses, from );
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
				m_take[i] = 1;
			}
			added += cost;
		}
	}

	void AddVertex( LodAttributes& out, const Corner& c, bool split ) const
	{
		out.positions.push_back( m_shape->cutPositions[c.id] );
		if( m_normals )
		{
			out.normals.push_back( split ? c.nSplit : c.n0 );
		}
		for( size_t s = 0; s < m_sets; ++s )
		{
			out.uvSets[s].push_back( c.uvs[s] );
		}
		for( size_t k = 0; k < m_tangentSets; ++k )
		{
			out.tangents[k].push_back( split ? c.tSplit[k] : c.t0[k] );
			out.binormals[k].push_back( split ? c.bSplit[k] : c.b0[k] );
		}
		out.sourceVertex.push_back( c.sourceVertex );
	}

	// Vertices
	void BuildVertices( LodAttributes& out )
	{
		out.uvSets.resize( m_sets );
		out.tangents.resize( m_tangentSets );
		out.binormals.resize( m_tangentSets );
		std::map<std::vector<uint32_t>, uint32_t> vertexOf;
		m_idx.reserve( m_corners.size() );
		for( size_t i = 0; i < m_corners.size(); ++i )
		{
			const Corner& c = m_corners[i];
			const bool split = m_take[i] != 0;
			auto [it, fresh] = vertexOf.emplace( split ? c.keySplit : c.key0, static_cast<uint32_t>( out.positions.size() ) );
			if( fresh )
			{
				AddVertex( out, c, split );
			}
			m_idx.push_back( it->second );
		}
	}

	/** UV refit samples of LOD triangle t for UV set s. */
	[[nodiscard]] std::vector<RefitSample> RefitSamples( const LodAttributes& out, size_t t, size_t s ) const
	{
		std::vector<RefitSample> samples;
		const Vector3 a = out.positions[m_idx[t * 3]];
		const Vector3 b = out.positions[m_idx[t * 3 + 1]];
		const Vector3 c = out.positions[m_idx[t * 3 + 2]];
		const float area = Length( Cross( b - a, c - a ) ) * 0.5f / ( m_px * m_px );
		const int n = std::max( 2, std::min( 12, static_cast<int>( std::ceil( std::sqrt( 2 * area ) ) ) ) );
		const uint32_t chart = m_label[t * m_groupCount + s];
		for( int i = 0; i < n; ++i )
		{
			for( int j = 0; j < n - i; ++j )
			{
				const float u = ( static_cast<float>( i ) + 1.f / 3 ) / static_cast<float>( n );
				const float v = ( static_cast<float>( j ) + 1.f / 3 ) / static_cast<float>( n );
				const std::array<float, 3> w{ 1 - u - v, u, v };
				const Vector3 p = a * w[0] + b * w[1] + c * w[2];
				float r2 = REFIT_REACH_PX * REFIT_REACH_PX * m_px * m_px;
				const uint32_t q = m_src->bvh.Nearest( p, r2, [&]( uint32_t o ) { return m_src->chart[s][o] == chart; } );
				if( q != NO_INDEX )
				{
					samples.push_back( { w, UvAt( { q, Closest( p, q ) }, s ) } );
				}
			}
		}
		return samples;
	}

	/** One damped Jacobi step of the UV refit. */
	void RefitStep( const std::vector<std::vector<RefitSample>>& per, std::vector<Vector2>& uvs ) const
	{
		std::vector<std::array<double, 3>> acc( uvs.size() ); // sum w * residual (u, v), sum w^2
		for( size_t t = 0; t < m_tris; ++t )
		{
			for( const RefitSample& x : per[t] )
			{
				double ru = -x.uv.x;
				double rv = -x.uv.y;
				for( size_t c = 0; c < 3; ++c )
				{
					ru += static_cast<double>( uvs[m_idx[t * 3 + c]].x ) * x.w.at( c );
					rv += static_cast<double>( uvs[m_idx[t * 3 + c]].y ) * x.w.at( c );
				}
				for( size_t c = 0; c < 3; ++c )
				{
					auto& a = acc[m_idx[t * 3 + c]];
					a[0] += x.w.at( c ) * ru;
					a[1] += x.w.at( c ) * rv;
					a[2] += static_cast<double>( x.w.at( c ) ) * x.w.at( c );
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

	void RefitUvs( LodAttributes& out, size_t s ) const
	{
		std::vector<std::vector<RefitSample>> per( m_tris );
		Parallel( m_tris, [&]( size_t t ) { per[t] = RefitSamples( out, t, s ); } );
		for( uint32_t step = 0; step < m_options->uvRefitIterations; ++step )
		{
			RefitStep( per, out.uvSets[s] );
		}
	}

	// Locked vertices: those at the position of a locked LOD0 vertex
	void FindLockedSources( LodAttributes& out ) const
	{
		const auto& lockedAt = *m_groups.lockedAt;
		if( lockedAt.empty() )
		{
			return;
		}
		out.lockedSource.assign( out.positions.size(), NO_INDEX );
		for( size_t v = 0; v < out.positions.size(); ++v )
		{
			const Vector3& p = out.positions[v];
			const auto it = lockedAt.find( PositionHash( p ) );
			if( it == lockedAt.end() )
			{
				continue;
			}
			for( const uint32_t q : it->second )
			{
				const Vector3& l = M0().pos[q];
				if( l.x == p.x && l.y == p.y && l.z == p.z )
				{
					out.lockedSource[v] = q;
					break;
				}
			}
		}
	}

	// Triangles grouped by area
	void SortTriangles( LodAttributes& out ) const
	{
		const LodShape& shape = *m_shape;
		std::vector<uint32_t> order( m_tris );
		for( uint32_t t = 0; t < static_cast<uint32_t>( m_tris ); ++t )
		{
			order[t] = t;
		}
		std::stable_sort( order.begin(), order.end(), [&]( uint32_t a, uint32_t b ) { return shape.cutTriangleAreas[a] < shape.cutTriangleAreas[b]; } );
		out.indices.reserve( m_idx.size() );
		out.triangleAreas.reserve( m_tris );
		for( const uint32_t t : order )
		{
			out.indices.insert( out.indices.end(), { m_idx[t * 3], m_idx[t * 3 + 1], m_idx[t * 3 + 2] } );
			out.triangleAreas.push_back( shape.cutTriangleAreas[t] );
		}
	}

	const Source* m_src;
	const LodSourceMesh* m_source;
	GroupTables m_groups;
	const LodShape* m_shape;
	const MeshOptimizerRebuildOptions* m_options;
	size_t m_sets;
	size_t m_tris;
	size_t m_groupCount;
	bool m_normals;
	size_t m_tangentSets;
	float m_screen;
	float m_px;
	// [cut triangle * groups + group]: label
	std::vector<uint32_t> m_label;
	std::vector<LookupKey> m_keys;
	std::vector<Vector3> m_insetDir;
	// [corner * groups + group]: lookup
	std::vector<uint32_t> m_cornerKey;
	std::vector<Hit> m_hits;
	std::vector<size_t> m_tangentGroup;
	size_t m_copyGroup = 0;
	float m_splitCos = 0;
	std::vector<Corner> m_corners;
	// Per corner: its split is taken
	std::vector<char> m_take;
	// Per corner: its vertex
	std::vector<uint32_t> m_idx;
};

/** Copies every vertex of lod from its source vertex in lod0's vertex buffer. */
void CopySourceVertices( const cmf::Mesh& mesh, const LodAttributes& lod, const cmf::MeshLod& out, cmf::BufferManager& bufferAllocator )
{
	const cmf::MeshLod& lod0 = mesh.lods[0];
	const uint32_t stride = lod0.vb.stride;
	const auto vertexCount = static_cast<uint32_t>( lod.positions.size() );
	const uint32_t vertexCount0 = cmf::GetStreamElementCount( lod0.vb );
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

template <typename T>
void WriteElement( const cmf::VertexElement& element, const std::vector<T>& values, const cmf::MeshLod& out, cmf::BufferManager& bufferAllocator )
{
	const cmf::BufferElementStream<T> stream( element, out.vb, bufferAllocator );
	for( uint32_t v = 0; v < static_cast<uint32_t>( values.size() ); ++v )
	{
		stream.set( v, values[v] );
	}
}

// Locked only where a locked LOD0 vertex is: its value there, elsewhere the copied value with the lock (red) cleared
void WriteLockedColors( const cmf::VertexElement& element, const cmf::MeshLod& lod0, const LodAttributes& lod, const cmf::MeshLod& out, cmf::BufferManager& bufferAllocator )
{
	const cmf::ConstBufferElementStream<Vector4> source( element, lod0.vb, bufferAllocator );
	const cmf::BufferElementStream<Vector4> stream( element, out.vb, bufferAllocator );
	for( uint32_t v = 0; v < static_cast<uint32_t>( lod.positions.size() ); ++v )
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

void WriteTexCoords( const cmf::VertexElement& element, const LodAttributes& lod, const cmf::MeshLod& out, cmf::BufferManager& bufferAllocator )
{
	for( size_t s = 0; s < lod.uvSets.size() && s < lod.uvUsageIndices.size(); ++s )
	{
		if( lod.uvUsageIndices[s] == element.usageIndex )
		{
			WriteElement( element, lod.uvSets[s], out, bufferAllocator );
		}
	}
}

void WriteTangentFrames( const cmf::VertexElement& element, const LodAttributes& lod, const cmf::MeshLod& out, cmf::BufferManager& bufferAllocator )
{
	for( size_t k = 0; k < lod.tangents.size(); ++k )
	{
		if( lod.tangentUsageIndices[k] == element.usageIndex )
		{
			WriteElement( element, element.usage == cmf::Usage::Tangent ? lod.tangents[k] : lod.binormals[k], out, bufferAllocator );
		}
	}
}

/** Writes the rebuilt values of one vertex element, if it was rebuilt. */
void WriteRebuiltElement( const cmf::VertexElement& element, const cmf::MeshLod& lod0, const LodAttributes& lod, const cmf::MeshLod& out, cmf::BufferManager& bufferAllocator )
{
	switch( element.usage )
	{
	case cmf::Usage::Position:
		if( element.usageIndex == 0 )
		{
			WriteElement( element, lod.positions, out, bufferAllocator );
		}
		break;
	case cmf::Usage::Normal:
		if( element.usageIndex == 0 && !lod.normals.empty() )
		{
			WriteElement( element, lod.normals, out, bufferAllocator );
		}
		break;
	case cmf::Usage::TexCoord:
		WriteTexCoords( element, lod, out, bufferAllocator );
		break;
	case cmf::Usage::Tangent:
	case cmf::Usage::Binormal:
		WriteTangentFrames( element, lod, out, bufferAllocator );
		break;
	case cmf::Usage::Color:
		if( element.usageIndex == LOCKED_VERTEX_USAGE_INDEX )
		{
			WriteLockedColors( element, lod0, lod, out, bufferAllocator );
		}
		break;
	default:
		break;
	}
}

} // namespace

lod::Rebuilder::Rebuilder( const Source& src, const LodSourceMesh& source ) :
	m_src( &src ),
	m_source( &source ),
	m_hasSmooth( !src.smooth.empty() ),
	m_smoothGroup( src.chart.size() ) // after the charts' groups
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
	GroupTables groups;
	groups.label = &m_groupLabel;
	groups.tris = &m_groupTris;
	groups.lockedAt = &m_lockedAt;
	groups.smoothGroup = m_smoothGroup;
	groups.areaGroup = m_areaGroup;
	groups.hasSmooth = m_hasSmooth;
	RebuildPass pass( *m_src, *m_source, groups, shape, options );
	return pass.Run();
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
	cmf::MeshLod out;
	out.threshold = threshold;
	out.vb = bufferAllocator.AllocateBuffer( nullptr, vertexCount * stride, stride );

	// Every element starts as a copy of its source vertex
	CopySourceVertices( mesh, lod, out, bufferAllocator );
	for( const auto& element : mesh.decl )
	{
		WriteRebuiltElement( element, lod0, lod, out, bufferAllocator );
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
