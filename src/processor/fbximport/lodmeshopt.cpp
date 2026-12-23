// Copyright © 2026 CCP ehf.

#include "lodmeshopt.h"
#include "lodgeometry.h"
#include "lodrebuild.h"
#include "lodsimplygon.h"
#include "cmf/bufferstreams.h"
#include "cmf/declutils.h"
#include "meshoptimizer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>

namespace
{

using namespace lod;

// Smallest target screen size of the chain, as the Simplygon method
constexpr uint32_t MIN_SCREEN_SIZE = 20;
// Every LOD has at most this share of the triangles of the LOD before it
constexpr double MAX_TRIANGLE_RATIO = 0.9;
// Weight of vertex normals as a simplifier attribute
constexpr float NORMAL_WEIGHT = 0.1f;
// Share (%) of each UV set's costliest seam edges that get Priority, tried from KEPT_SEAM_SHARE down by halves to MIN_KEPT_SEAM_SHARE
constexpr float KEPT_SEAM_SHARE = 25.f;
constexpr float MIN_KEPT_SEAM_SHARE = 3.f;
// Kept seams may make the surface error this much worse than without them (or up to the maximum pixel error); a share whose error is over
// KEPT_SEAM_GIVE_UP times that limit ends the search
constexpr float KEPT_SEAM_ERROR_RATIO = 1.05f;
constexpr float KEPT_SEAM_GIVE_UP = 2.f;
// Calibration: MeshOptimizer's error target is searched until the shape's measured error is within [LOW, HIGH] * maximum pixel error, in at most
// CALIBRATION_STEPS simplify + measure steps; each step changes the error target at most CALIBRATION_MAX_STEP times
constexpr float CALIBRATION_LOW = 0.9f;
constexpr float CALIBRATION_HIGH = 1.1f;
constexpr int CALIBRATION_STEPS = 5;
constexpr double CALIBRATION_MAX_STEP = 8;
// Calibration tries whose log measured errors differ by at most this count as the same error (the larger error target wins)
constexpr double CALIBRATION_SAME_ERROR = 1e-4;
// Seam ranking: how far UVs jump across a seam counts for at most this share of the mesh's diameter
constexpr float SEAM_JUMP_CAP = 0.02f;
// Rounds of shrinking the shape when shape + cuts exceed the triangle cap
constexpr int SHRINK_ROUNDS = 8;
// Wrong-chart area in square pixels that isn't worth a cut; doubles, at most CUT_KEEP_ROUNDS times, while the cuts add more than MAX_CUT_SHARE
// of the shape's triangles
constexpr float FIRST_CUT_KEEP = 0.5f;
constexpr double MAX_CUT_SHARE = 0.25;
constexpr int CUT_KEEP_ROUNDS = 8;
// The largest keep, in square pixels, also when shape + cuts exceed the triangle cap
constexpr float MAX_CUT_KEEP = FIRST_CUT_KEEP * static_cast<float>( 1 << CUT_KEEP_ROUNDS );
// At most this many UV sets split simplifier vertices at chart borders
constexpr size_t MAX_KEY_SETS = 8;
constexpr size_t SURFACE_SAMPLE_LIMIT = 400000;
// Cuts: corners closer than this (px) to a cut line snap onto it
constexpr float CUT_SNAP = 0.3f;
constexpr int MAX_CUT_DEPTH = 7;
// Cut samples per LOD triangle side: at most CUT_GRID
constexpr int CUT_GRID = 80;

/** Wall time and call count of one step. */
struct StepTime
{
	double seconds = 0;
	size_t calls = 0;
};

/** Where one LOD target's time goes. */
struct Timings
{
	StepTime input;
	StepTime simplify;
	StepTime cut;
	StepTime measure;
	size_t cutTris = 0;
	size_t cutSkipped = 0;
	size_t shrinkRounds = 0;
	size_t keepRounds = 0;
	// Keep doublings to fit shape + cuts under the triangle cap
	size_t capKeepRounds = 0;
};

/** Runs func() and adds its wall time to step. */
template <typename F>
auto Timed( StepTime& step, F&& func )
{
	const auto start = std::chrono::steady_clock::now();
	auto result = func();
	step.seconds += std::chrono::duration<double>( std::chrono::steady_clock::now() - start ).count();
	++step.calls;
	return result;
}



struct Samples
{
	std::vector<Vector3> p;
	std::vector<uint32_t> tri;
};

/** Corners and centroid of each triangle, plus a grid with about the given spacing, with the total number limited. */
Samples SampleSurface( const TriMesh& m, float spacing, size_t limit )
{
	double area = 0;
	for( size_t t = 0; t < m.Tris(); ++t )
	{
		area += Length( m.AreaNormal( t ) );
	}
	spacing = std::max( spacing, static_cast<float>( std::sqrt( area / static_cast<double>( limit ) ) ) );
	Samples s;
	for( size_t t = 0; t < m.Tris(); ++t )
	{
		const Vector3 a = m.P( t, 0 );
		const Vector3 b = m.P( t, 1 );
		const Vector3 c = m.P( t, 2 );
		const int n = std::min( 200, static_cast<int>( std::ceil( std::sqrt( 2 * Length( m.AreaNormal( t ) ) ) / spacing ) ) );
		for( Vector3 const p : { a, b, c, ( a + b + c ) * ( 1.f / 3 ) } )
		{
			s.p.push_back( p );
			s.tri.push_back( static_cast<uint32_t>( t ) );
		}
		for( int i = 0; i < n && n > 1; ++i )
		{
			for( int j = 0; j < n - i; ++j )
			{
				const float u = ( static_cast<float>( i ) + 1.f / 3 ) / static_cast<float>( n );
				const float v = ( static_cast<float>( j ) + 1.f / 3 ) / static_cast<float>( n );
				s.p.push_back( a + ( b - a ) * u + ( c - a ) * v );
				s.tri.push_back( static_cast<uint32_t>( t ) );
			}
		}
	}
	return s;
}


/** Two-sided distance between the surfaces in world units. A source part can't count for more than its own size, so losing a tiny part costs that size. */
float MeasureWorst( const Source& src, const TriMesh& lod, float px )
{
	if( !lod.Tris() )
	{
		return FLT_MAX;
	}
	Bvh bvh;
	bvh.Build( lod );
	const Samples a = SampleSurface( src.mesh, px, SURFACE_SAMPLE_LIMIT );
	const Samples b = SampleSurface( lod, px, SURFACE_SAMPLE_LIMIT );
	std::vector<float> d( a.p.size() + b.p.size() );
	Parallel( d.size(), [&]( size_t i ) {
		const bool fromSource = i < a.p.size();
		float r2 = FLT_MAX;
		( fromSource ? bvh : src.bvh ).Nearest( fromSource ? a.p[i] : b.p[i - a.p.size()], r2, []( uint32_t ) { return true; } );
		d[i] = fromSource ? std::min( std::sqrt( r2 ), src.partSize[a.tri[i]] ) : std::sqrt( r2 );
	} );
	return d.empty() ? 0.f : *std::max_element( d.begin(), d.end() );
}

/** Simplifier input: vertices split by position, area, normal and (with kept seams) UV chart, with attributes and vertex flags. */
struct Input
{
	std::vector<Vector3> pos;
	std::vector<float> attr;
	size_t attrs = 0;
	std::vector<float> weights;
	std::vector<uint32_t> idx;
	std::vector<unsigned char> lock;
};

/** Per UV set and chart: world units per UV unit. */
std::vector<std::unordered_map<uint32_t, float>> WorldPerUv( const Source& src )
{
	const TriMesh& m = src.mesh;
	std::vector<std::unordered_map<uint32_t, float>> wpu( src.uv.size() );
	for( size_t s = 0; s < src.uv.size(); ++s )
	{
		std::unordered_map<uint32_t, std::array<double, 2>> sum;
		for( size_t t = 0; t < m.Tris(); ++t )
		{
			const Vector2& p = src.uv[s][m.idx[t * 3]];
			const Vector2& q = src.uv[s][m.idx[t * 3 + 1]];
			const Vector2& r = src.uv[s][m.idx[t * 3 + 2]];
			auto& a = sum[src.chart[s][t]];
			a[0] += std::fabs( ( q.x - p.x ) * ( r.y - p.y ) - ( q.y - p.y ) * ( r.x - p.x ) ) / 2;
			a[1] += Length( m.AreaNormal( t ) );
		}
		for( auto& [k, a] : sum )
		{
			wpu[s][k] = static_cast<float>( std::sqrt( a[1] / std::max( a[0], 1e-12 ) ) );
		}
	}
	return wpu;
}

/** Welded positions on the costliest seamShare % of each UV set's seam edges, ranked by length x how far the UVs jump (in world units, capped). */
std::vector<char> KeptSeams( const Source& src, float seamShare )
{
	const TriMesh& m = src.mesh;
	std::vector<char> keep( m.pos.size() );
	const auto wpu = WorldPerUv( src );
	const float cap = SEAM_JUMP_CAP * src.diameter;
	std::vector<std::vector<std::pair<float, uint64_t>>> ranked( src.uv.size() );
	for( const auto& [key, halves] : src.edges )
	{
		if( static_cast<uint32_t>( key >> 32 ) == static_cast<uint32_t>( key ) )
		{
			continue;
		}
		for( size_t g = 0; g < src.uv.size(); ++g )
		{
			float cost = 0;
			for( size_t i = 0; i < halves.size(); ++i )
			{
				for( size_t j = 0; j < i; ++j )
				{
					const uint32_t t1 = halves[i].tri;
					const uint32_t t2 = halves[j].tri;
					if( src.chart[g][t1] == src.chart[g][t2] )
					{
						continue;
					}
					const uint32_t a1 = m.idx[t1 * 3 + halves[i].corner];
					const uint32_t b1 = m.idx[t1 * 3 + ( halves[i].corner + 1 ) % 3];
					uint32_t a2 = m.idx[t2 * 3 + halves[j].corner];
					uint32_t b2 = m.idx[t2 * 3 + ( halves[j].corner + 1 ) % 3];
					if( src.weld[a1] != src.weld[a2] )
					{
						std::swap( a2, b2 );
					}
					const float len = Length( m.pos[a1] - m.pos[b1] );
					const float k1 = ( wpu[g].at( src.chart[g][t1] ) + wpu[g].at( src.chart[g][t2] ) ) * 0.5f;
					auto jump = [&]( uint32_t x, uint32_t y ) { return std::hypot( src.uv[g][x].x - src.uv[g][y].x, src.uv[g][x].y - src.uv[g][y].y ) * k1; };
					const float d = std::min( std::max( jump( a1, a2 ), jump( b1, b2 ) ), cap );
					cost = std::max( cost, len * d );
				}
			}
			if( cost > 0 )
			{
				ranked[g].emplace_back( cost, key );
			}
		}
	}
	for( auto& list : ranked )
	{
		std::sort( list.begin(), list.end(), []( const auto& x, const auto& y ) { return x.first > y.first; } );
		const auto top = static_cast<size_t>( static_cast<double>( list.size() ) * seamShare / 100 );
		for( size_t i = 0; i < top; ++i )
		{
			keep[static_cast<uint32_t>( list[i].second >> 32 )] = 1;
			keep[static_cast<uint32_t>( list[i].second )] = 1;
		}
	}
	return keep;
}

Input BuildInput( const Source& src, float seamShare )
{
	const TriMesh& m = src.mesh;
	const size_t keySets = seamShare > 0 ? std::min( src.uv.size(), MAX_KEY_SETS ) : 0;
	const bool normals = !src.nrm.empty() && src.nrm.size() == m.pos.size();
	struct Key
	{
		Vector3 p;
		uint32_t area;
		std::array<uint32_t, MAX_KEY_SETS> chart;
		Vector3 n;
	};
	std::vector<Key> keys( m.idx.size() );
	std::memset( static_cast<void*>( keys.data() ), 0, keys.size() * sizeof( Key ) );
	for( size_t i = 0; i < m.idx.size(); ++i )
	{
		keys[i].p = m.pos[m.idx[i]];
		keys[i].area = m.area[i / 3];
		for( size_t s = 0; s < keySets; ++s )
		{
			keys[i].chart[s] = src.chart[s][i / 3]; // kept seams: chart borders are vertex seams
		}
		if( normals )
		{
			keys[i].n = src.nrm[m.idx[i]];
		}
	}
	std::vector<uint32_t> remap( keys.size() );
	const size_t n = keys.empty() ? 0 : meshopt_generateVertexRemap( remap.data(), nullptr, keys.size(), keys.data(), keys.size(), sizeof( Key ) );
	Input in;
	in.pos.resize( n );
	in.lock.assign( n, 0 );
	in.idx = remap;
	in.attrs = normals ? 3 : 0;
	in.weights.assign( std::max<size_t>( in.attrs, 1 ), NORMAL_WEIGHT );
	in.attr.resize( n * std::max<size_t>( in.attrs, 1 ) );

	std::unordered_map<uint32_t, uint32_t> areaAt; // welded position -> area + 1, or NO_INDEX where areas meet
	std::vector<char> lockedAt( m.pos.size() );
	for( size_t i = 0; i < keys.size(); ++i )
	{
		const uint32_t w = src.weld[m.idx[i]];
		const uint32_t a = keys[i].area + 1;
		auto [it, fresh] = areaAt.emplace( w, a );
		if( !fresh && it->second != a )
		{
			it->second = NO_INDEX;
		}
		if( !src.locked.empty() && src.locked[m.idx[i]] )
		{
			lockedAt[w] = 1; // a locked position locks every vertex there, so seams don't open
		}
	}
	const std::vector<char> keptSeam = seamShare > 0 ? KeptSeams( src, seamShare ) : std::vector<char>();
	for( size_t i = 0; i < keys.size(); ++i )
	{
		const uint32_t v = remap[i];
		const uint32_t w = src.weld[m.idx[i]];
		in.pos[v] = keys[i].p;
		if( areaAt[w] == NO_INDEX )
		{
			in.lock[v] |= meshopt_SimplifyVertex_Protect;
		}
		if( !keptSeam.empty() && keptSeam[w] )
		{
			in.lock[v] |= meshopt_SimplifyVertex_Priority;
		}
		if( lockedAt[w] )
		{
			in.lock[v] |= meshopt_SimplifyVertex_Lock;
		}
		if( normals )
		{
			std::memcpy( &in.attr[v * in.attrs], &keys[i].n, sizeof( Vector3 ) );
		}
	}
	return in;
}

/** Simplifies to targetTris triangles or the target error (world units), whichever comes first. Parts smaller than partLimit are dropped.
 *  The error includes the attribute (normal) error. */
TriMesh Simplify( const Source& src, const Input& in, float error, float partLimit, size_t targetTris )
{
	std::vector<uint32_t> idx;
	std::vector<uint32_t> vertexArea( in.pos.size() );
	for( size_t t = 0; t < src.mesh.Tris(); ++t )
	{
		for( size_t c = 0; c < 3; ++c )
		{
			vertexArea[in.idx[t * 3 + c]] = src.mesh.area[t];
		}
		if( src.partSize[t] < partLimit )
		{
			continue;
		}
		idx.insert( idx.end(), &in.idx[t * 3], &in.idx[t * 3] + 3 );
	}
	std::vector<Vector3> pos = in.pos;
	std::vector<float> attr = in.attr;
	const unsigned options = meshopt_SimplifyErrorAbsolute | meshopt_SimplifyPermissive | meshopt_SimplifyPreserveFolds;
	size_t n = 0;
	if( !idx.empty() )
	{
		n = meshopt_simplifyWithUpdate( idx.data(), idx.size(), &pos[0].x, pos.size(), sizeof( Vector3 ), attr.data(), std::max<size_t>( in.attrs, 1 ) * sizeof( float ), in.weights.data(), in.attrs, in.lock.data(), targetTris * 3, error, options );
	}
	TriMesh r;
	r.pos = pos;
	for( size_t t = 0; t + 2 < n; t += 3 )
	{
		const Vector3 a = pos[idx[t]];
		const Vector3 b = pos[idx[t + 1]];
		const Vector3 c = pos[idx[t + 2]];
		if( !( Length( Cross( b - a, c - a ) ) > 0 ) )
		{
			continue;
		}
		r.idx.insert( r.idx.end(), { idx[t], idx[t + 1], idx[t + 2] } );
		r.area.push_back( vertexArea[idx[t]] );
	}
	return r;
}

// ---- Cuts along UV chart borders ------------------------------------------------------------------------------------------------

/** A BSP node in a LOD triangle's plane; a leaf has no children and a chart per UV set. A split node is a leaf for any keep above its wrong area. */
struct CutNode
{
	float nx = 0;
	float ny = 0;
	float d = 0;
	int pos = -1;
	int neg = -1;
	std::vector<uint32_t> label;
	// Visible wrong-chart area in square pixels, set on split nodes
	float wrong = 0;
};

struct CutSample
{
	Vector2 xy;
	Vector3 on;
	uint32_t tri;
};

/** Plans the cuts of one LOD triangle: splits its samples where that removes most wrong-chart samples, until what is left isn't visible.
 *  Only the visible area is compared with keep, so the tree for a larger keep is this one with the split nodes under it turned into leaves. */
struct Cutter
{
	const Source& src;
	// How close a chart may be to still count as right, world units
	float fine;
	// Wrong-chart area in square pixels that isn't worth a cut
	float keep;

	std::vector<uint32_t> Majority( const std::vector<CutSample>& all, const std::vector<uint32_t>& ids, size_t& wrong ) const
	{
		const size_t sets = src.chart.size();
		std::vector<uint32_t> best( sets );
		for( size_t k = 0; k < sets; ++k )
		{
			std::unordered_map<uint32_t, int> votes;
			for( uint32_t const i : ids )
			{
				++votes[src.chart[k][all[i].tri]];
			}
			int top = 0;
			for( auto& [c, n] : votes )
			{
				if( n > top || ( n == top && c < best[k] ) )
				{
					top = n;
					best[k] = c;
				}
			}
			wrong += ids.size() - static_cast<size_t>( top );
		}
		return best;
	}

	int Build( std::vector<CutNode>& tree, const std::vector<CutSample>& all, const std::vector<uint32_t>& ids, float sampleArea, int depth, const std::vector<std::array<float, 4>>& edges ) const
	{
		const size_t sets = src.chart.size();
		size_t wrong = 0;
		std::vector<uint32_t> label = Majority( all, ids, wrong );
		const int id = static_cast<int>( tree.size() );
		tree.push_back( { 0, 0, 0, -1, -1, label } );
		if( !wrong || depth > MAX_CUT_DEPTH )
		{
			return id;
		}
		size_t visible = 0;
		for( uint32_t const i : ids )
		{
			bool bad = false;
			for( size_t k = 0; k < sets && !bad; ++k )
			{
				if( src.chart[k][all[i].tri] != label[k] )
				{
					float r2 = fine * fine;
					bad = src.bvh.Nearest( all[i].on, r2, [&]( uint32_t q ) { return src.chart[k][q] == label[k]; } ) == NO_INDEX;
				}
			}
			visible += bad ? 1 : 0;
		}
		if( static_cast<float>( visible ) * sampleArea < keep )
		{
			return id;
		}
		// Candidate lines: real chart borders under this triangle, and lines between points where neighbouring samples change chart
		std::vector<std::array<float, 3>> lines;
		auto add = [&]( float x0, float y0, float x1, float y1 ) {
			const float nx = y0 - y1;
			const float ny = x1 - x0;
			const float l = std::hypot( nx, ny );
			if( l > 1e-3f )
			{
				lines.push_back( { nx / l, ny / l, -( nx * x0 + ny * y0 ) / l } );
			}
		};
		for( const auto& e : edges )
		{
			add( e[0], e[1], e[2], e[3] );
		}
		std::vector<Vector2> mids;
		for( size_t a = 1; a < ids.size(); ++a )
		{
			const auto& s = all[ids[a - 1]];
			const auto& t = all[ids[a]];
			if( std::hypot( s.xy.x - t.xy.x, s.xy.y - t.xy.y ) > 3 * std::sqrt( sampleArea ) )
			{
				continue;
			}
			for( size_t k = 0; k < sets; ++k )
			{
				if( src.chart[k][s.tri] != src.chart[k][t.tri] )
				{
					mids.push_back( ( s.xy + t.xy ) / 2 );
					break;
				}
			}
		}
		for( size_t i = 0; i < std::min<size_t>( 80, mids.size() * 2 ); ++i )
		{
			const auto& a = mids[i * 7919 % mids.size()];
			const auto& b = mids[( i * 104729 + mids.size() / 2 ) % mids.size()];
			add( a.x, a.y, b.x, b.y );
		}
		const size_t stride = std::max<size_t>( 1, lines.size() / 240 );
		size_t best = wrong;
		size_t bestLine = ~static_cast<size_t>( 0 );
		for( size_t l = 0; l < lines.size(); l += stride )
		{
			std::vector<uint32_t> side[2];
			for( uint32_t const i : ids )
			{
				side[lines[l][0] * all[i].xy.x + lines[l][1] * all[i].xy.y + lines[l][2] > 0 ? 1 : 0].push_back( i );
			}
			if( side[0].empty() || side[1].empty() )
			{
				continue;
			}
			size_t w = 0;
			Majority( all, side[0], w );
			Majority( all, side[1], w );
			if( w < best )
			{
				best = w;
				bestLine = l;
			}
		}
		if( bestLine == ~static_cast<size_t>( 0 ) || static_cast<float>( wrong - best ) * sampleArea < 0.25f )
		{
			return id;
		}
		const auto line = lines[bestLine];
		std::vector<uint32_t> side[2];
		for( uint32_t const i : ids )
		{
			side[line[0] * all[i].xy.x + line[1] * all[i].xy.y + line[2] > 0 ? 1 : 0].push_back( i );
		}
		tree[static_cast<size_t>( id )].nx = line[0];
		tree[static_cast<size_t>( id )].ny = line[1];
		tree[static_cast<size_t>( id )].d = line[2];
		tree[static_cast<size_t>( id )].wrong = static_cast<float>( visible ) * sampleArea;
		const int neg = Build( tree, all, side[0], sampleArea, depth + 1, edges );
		const int pos = Build( tree, all, side[1], sampleArea, depth + 1, edges );
		tree[static_cast<size_t>( id )].neg = neg;
		tree[static_cast<size_t>( id )].pos = pos;
		return id;
	}
};

/** A LOD cut along UV chart borders. Every cut triangle lies inside one LOD triangle. */
struct CutMesh
{
	std::vector<Vector3> points;
	std::vector<uint32_t> idx;
	std::vector<uint32_t> area;
	std::vector<uint32_t> shapeTri;
	// Per triangle and UV set: chart
	std::vector<uint32_t> labels;

	[[nodiscard]] size_t Tris() const
	{
		return idx.size() / 3;
	}

	[[nodiscard]] TriMesh Mesh() const
	{
		return { points, idx, area };
	}
};

/** True if every sample of a LOD triangle (corners a, b, c) provably lands on LOD0 triangles of one chart per UV set; label gets those charts.
 *  facing is the first filter of Cut's sample queries. Any point's nearest facing triangle is no farther than d( q ) + |point - q| for a query point q,
 *  so every sample lands within reach of the triangle, and all LOD0 triangles there that could pass the filter must share the charts. */
template <typename F>
bool SingleChart( const Source& src, Vector3 a, Vector3 b, Vector3 c, uint32_t area, Vector3 nn, F& facing, std::vector<uint32_t>& label )
{
	float reach = FLT_MAX;
	for( const Vector3 q : { a, b, c, ( a + b + c ) * ( 1.f / 3 ) } )
	{
		float r2 = FLT_MAX;
		if( src.bvh.Nearest( q, r2, facing ) == NO_INDEX )
		{
			return false; // the samples would fall back to other filters
		}
		reach = std::min( reach, std::sqrt( r2 ) + std::max( { Length( a - q ), Length( b - q ), Length( c - q ) } ) );
	}
	CcpMath::AxisAlignedBox box;
	box.IncludePoint( a );
	box.IncludePoint( b );
	box.IncludePoint( c );
	// Margin for rounding in the distances
	const float scale = std::max( { std::fabs( box.m_min.x ), std::fabs( box.m_min.y ), std::fabs( box.m_min.z ), std::fabs( box.m_max.x ), std::fabs( box.m_max.y ), std::fabs( box.m_max.z ) } );
	box.Grow( reach * 1.001f + src.diameter * 1e-4f + scale * 1e-5f );
	const size_t sets = src.chart.size();
	uint32_t first = NO_INDEX;
	const bool same = src.bvh.ForEachInBox( box, [&]( uint32_t q ) {
		// Triangles that clearly fail the filter can't be picked; borderline ones count
		if( src.mesh.area[q] != area || !( Dot( Normalize( src.mesh.AreaNormal( q ) ), nn ) > 0.29f ) )
		{
			return true;
		}
		if( first == NO_INDEX )
		{
			first = q;
			label.resize( sets );
			for( size_t k = 0; k < sets; ++k )
			{
				label[k] = src.chart[k][q];
			}
			return true;
		}
		for( size_t k = 0; k < sets; ++k )
		{
			if( src.chart[k][q] != label[k] )
			{
				return false;
			}
		}
		return true;
	} );
	return same && first != NO_INDEX;
}

/** The cuts of one LOD triangle, in its plane: a = corner 0, ex/ey = axes scaled to pixels. */
struct CutPlan
{
	std::vector<CutNode> tree;
	Vector3 a;
	Vector3 ex;
	Vector3 ey;
};

/** Plans the cuts of each LOD triangle for keep = FIRST_CUT_KEEP; Cut applies them for that keep or any larger one. */
std::vector<CutPlan> PlanCuts( const Source& src, const TriMesh& lod, float px, Timings& timings )
{
	const size_t sets = src.chart.size();
	const Cutter cutter{ src, px * 0.5f, FIRST_CUT_KEEP };
	std::vector<CutPlan> plans( lod.Tris() );
	std::vector<char> skipped( lod.Tris() );
	Parallel( lod.Tris(), [&]( size_t t ) {
		const Vector3 a = lod.P( t, 0 );
		const Vector3 b = lod.P( t, 1 );
		const Vector3 c = lod.P( t, 2 );
		const Vector3 an = lod.AreaNormal( t );
		const Vector3 nn = Normalize( an );
		const Vector3 ex = Normalize( b - a );
		const Vector3 ey = Cross( nn, ex );
		CutPlan& plan = plans[t];
		plan.a = a;
		plan.ex = ex * ( 1 / px );
		plan.ey = ey * ( 1 / px );
		if( sets == 0 )
		{
			plan.tree.push_back( {} );
			return;
		}
		auto facing = [&]( uint32_t q ) { return src.mesh.area[q] == lod.area[t] && Dot( Normalize( src.mesh.AreaNormal( q ) ), nn ) > 0.3f; };
		std::vector<uint32_t> label;
		if( SingleChart( src, a, b, c, lod.area[t], nn, facing, label ) )
		{
			// What sampling would find: no wrong samples, so the plan is a single leaf
			plan.tree.push_back( { 0, 0, 0, -1, -1, label } );
			skipped[t] = 1;
			return;
		}
		const float area = Length( an ) / ( px * px );
		const int n = std::max( 6, std::min( CUT_GRID, static_cast<int>( std::ceil( std::sqrt( 2 * area ) / 0.4f ) ) ) );
		std::vector<CutSample> samples;
		std::vector<uint32_t> ids;
		std::set<uint32_t> tris;
		for( int i = 0; i < n; ++i )
		{
			for( int j = 0; j < n - i; ++j )
			{
				const int jj = ( i & 1 ) ? n - i - 1 - j : j; // snake order keeps consecutive samples next to each other
				const float u = ( static_cast<float>( i ) + 1.f / 3 ) / static_cast<float>( n );
				const float v = ( static_cast<float>( jj ) + 1.f / 3 ) / static_cast<float>( n );
				float r2 = FLT_MAX;
				const Vector3 p = a + ( b - a ) * u + ( c - a ) * v;
				uint32_t s = src.bvh.Nearest( p, r2, facing );
				if( s == NO_INDEX )
				{
					r2 = FLT_MAX;
					s = src.bvh.Nearest( p, r2, [&]( uint32_t q ) { return src.mesh.area[q] == lod.area[t]; } );
				}
				if( s == NO_INDEX )
				{
					r2 = FLT_MAX;
					s = src.bvh.Nearest( p, r2, []( uint32_t ) { return true; } );
				}
				ids.push_back( static_cast<uint32_t>( samples.size() ) );
				samples.push_back( { Vector2( Dot( p - a, plan.ex ), Dot( p - a, plan.ey ) ), ClosestOnTri( p, src.mesh.P( s, 0 ), src.mesh.P( s, 1 ), src.mesh.P( s, 2 ) ), s } );
				tris.insert( s );
			}
		}
		std::vector<std::array<float, 4>> edges;
		for( uint32_t const s : tris )
		{
			for( size_t k = 0; k < 3; ++k )
			{
				if( src.border[s * 3 + k] )
				{
					const Vector3 p = src.mesh.P( s, k ) - a;
					const Vector3 q = src.mesh.P( s, ( k + 1 ) % 3 ) - a;
					edges.push_back( { Dot( p, plan.ex ), Dot( p, plan.ey ), Dot( q, plan.ex ), Dot( q, plan.ey ) } );
				}
			}
		}
		cutter.Build( plan.tree, samples, ids, area / static_cast<float>( samples.size() ), 0, edges );
	} );
	timings.cutTris += lod.Tris();
	timings.cutSkipped += static_cast<size_t>( std::count( skipped.begin(), skipped.end(), 1 ) );
	return plans;
}

/** Cuts the LOD's triangles where they cover more than one UV chart visibly (more than keep square pixels wrong), as planned by PlanCuts.
 *  Counts triangles only; no attributes. */
CutMesh Cut( const Source& src, const TriMesh& lod, const std::vector<CutPlan>& plans, float px, float keep )
{
	const size_t sets = src.chart.size();
	// Apply the cuts. Points made on a LOD edge are shared with every triangle on that edge, so no T-junctions are left.
	std::vector<uint32_t> weld = WeldPositions( lod.pos ); // turned into the index of the first vertex at each position
	{
		std::vector<uint32_t> first( lod.pos.size(), NO_INDEX );
		for( uint32_t i = 0; i < static_cast<uint32_t>( weld.size() ); ++i )
		{
			uint32_t& f = first[weld[i]];
			if( f == NO_INDEX )
			{
				f = i;
			}
			weld[i] = f;
		}
	}
	std::vector<Vector3> points = lod.pos;
	struct EdgePoint
	{
		float t;
		uint32_t id;
	};
	std::map<std::pair<uint32_t, uint32_t>, std::vector<EdgePoint>> edgePoints;
	struct Piece
	{
		std::vector<uint32_t> poly;
		uint32_t tri;
		std::vector<uint32_t> label;
	};
	struct Local
	{
		uint32_t id;
		std::array<float, 3> w;
	};
	std::vector<Piece> pieces;
	std::vector<std::vector<Local>> locals( lod.Tris() );
	for( size_t t = 0; t < lod.Tris(); ++t )
	{
		const CutPlan& plan = plans[t];
		auto& loc = locals[t];
		std::array<uint32_t, 3> corner{};
		for( size_t c = 0; c < 3; ++c )
		{
			corner[c] = weld[lod.idx[t * 3 + c]];
			std::array<float, 3> w{};
			w[c] = 1;
			loc.push_back( { corner[c], w } );
		}
		auto xy = [&]( uint32_t l ) {
			const Vector3 p = points[loc[l].id] - plan.a;
			return Vector2( Dot( p, plan.ex ), Dot( p, plan.ey ) );
		};
		std::function<void( int, const std::vector<uint32_t>& )> go = [&]( int node, const std::vector<uint32_t>& poly ) {
			const CutNode& cut = plan.tree[static_cast<size_t>( node )];
			if( cut.pos < 0 || cut.wrong < keep )
			{
				pieces.push_back( { poly, static_cast<uint32_t>( t ), cut.label } );
				return;
			}
			std::vector<float> side;
			for( uint32_t const l : poly )
			{
				const auto q = xy( l );
				side.push_back( cut.nx * q.x + cut.ny * q.y + cut.d );
			}
			// Snap corners close to the line onto it, but only the closest of neighbouring ones: otherwise both halves would keep the edge between them
			{
				const auto raw = side;
				const size_t n = raw.size();
				for( size_t i = 0; i < n; ++i )
				{
					const float d = std::fabs( raw[i] );
					if( d >= CUT_SNAP )
					{
						continue;
					}
					bool closest = true;
					for( size_t k = 1; k < n && closest && std::fabs( raw[( i + k ) % n] ) < CUT_SNAP; ++k )
					{
						closest = d < std::fabs( raw[( i + k ) % n] ) || ( d == std::fabs( raw[( i + k ) % n] ) && i < ( i + k ) % n );
					}
					for( size_t k = 1; k < n && closest && std::fabs( raw[( i + n - k ) % n] ) < CUT_SNAP; ++k )
					{
						closest = d < std::fabs( raw[( i + n - k ) % n] ) || ( d == std::fabs( raw[( i + n - k ) % n] ) && i < ( i + n - k ) % n );
					}
					if( closest )
					{
						side[i] = 0;
					}
				}
			}
			std::vector<uint32_t> out[2];
			for( size_t i = 0; i < poly.size(); ++i )
			{
				const size_t j = ( i + 1 ) % poly.size();
				if( side[i] >= 0 )
				{
					out[1].push_back( poly[i] );
				}
				if( side[i] <= 0 )
				{
					out[0].push_back( poly[i] );
				}
				if( side[i] * side[j] >= 0 )
				{
					continue;
				}
				const float f = side[i] / ( side[i] - side[j] );
				std::array<float, 3> w{};
				for( size_t k = 0; k < 3; ++k )
				{
					w[k] = loc[poly[i]].w[k] + ( loc[poly[j]].w[k] - loc[poly[i]].w[k] ) * f;
				}
				int zero = -1;
				for( size_t k = 0; k < 3; ++k )
				{
					if( loc[poly[i]].w[k] == 0 && loc[poly[j]].w[k] == 0 )
					{
						zero = static_cast<int>( k );
						w[k] = 0;
					}
				}
				uint32_t made = NO_INDEX;
				if( zero >= 0 )
				{
					size_t k0 = static_cast<size_t>( zero + 1 ) % 3;
					size_t k1 = static_cast<size_t>( zero + 2 ) % 3;
					if( corner[k0] > corner[k1] )
					{
						std::swap( k0, k1 );
					}
					const float len = Length( points[corner[k1]] - points[corner[k0]] ) / px;
					float along = w[k1];
					auto& list = edgePoints[{ corner[k0], corner[k1] }];
					const float t0 = loc[poly[i]].w[k1];
					const float t1 = loc[poly[j]].w[k1]; // only snap to points inside this polygon's own stretch of the edge
					for( const auto& e : list )
					{
						if( std::fabs( e.t - along ) * len < CUT_SNAP && e.t >= std::min( t0, t1 ) && e.t <= std::max( t0, t1 ) )
						{
							made = e.id;
							along = e.t;
							break;
						}
					}
					w[k1] = along;
					w[k0] = 1 - along;
					if( made == NO_INDEX )
					{
						made = static_cast<uint32_t>( points.size() );
						points.push_back( points[corner[k0]] + ( points[corner[k1]] - points[corner[k0]] ) * along );
						list.push_back( { along, made } );
					}
				}
				else // the other side of an earlier cut may already have made this point
				{
					const auto& wa = loc[poly[i]].w;
					const auto& wb = loc[poly[j]].w;
					size_t axis = 0;
					for( size_t k = 1; k < 3; ++k )
					{
						if( std::fabs( wb[k] - wa[k] ) > std::fabs( wb[axis] - wa[axis] ) )
						{
							axis = k;
						}
					}
					const float len = Length( points[loc[poly[j]].id] - points[loc[poly[i]].id] ) / px;
					float best = CUT_SNAP;
					for( const auto& l : loc )
					{
						if( wb[axis] == wa[axis] )
						{
							break;
						}
						const float g = ( l.w[axis] - wa[axis] ) / ( wb[axis] - wa[axis] );
						float off = 0;
						for( size_t k = 0; k < 3; ++k )
						{
							off = std::max( off, std::fabs( wa[k] + ( wb[k] - wa[k] ) * g - l.w[k] ) );
						}
						if( g > 0 && g < 1 && off < 2e-5f && std::fabs( g - f ) * len < best )
						{
							best = std::fabs( g - f ) * len;
							made = l.id;
						}
					}
				}
				if( made == NO_INDEX )
				{
					made = static_cast<uint32_t>( points.size() );
					points.push_back( points[corner[0]] * w[0] + points[corner[1]] * w[1] + points[corner[2]] * w[2] );
				}
				uint32_t l = NO_INDEX;
				for( uint32_t q = 0; q < static_cast<uint32_t>( loc.size() ); ++q )
				{
					if( loc[q].id == made )
					{
						l = q;
					}
				}
				if( l == NO_INDEX )
				{
					l = static_cast<uint32_t>( loc.size() );
					loc.push_back( { made, w } );
				}
				out[0].push_back( l );
				out[1].push_back( l );
			}
			std::array<bool, 2> good{};
			for( size_t s = 0; s < 2; ++s )
			{
				auto& o = out[s];
				o.erase( std::unique( o.begin(), o.end() ), o.end() );
				if( o.size() > 1 && o.front() == o.back() )
				{
					o.pop_back();
				}
				float area = 0;
				for( size_t i = 1; i + 1 < o.size(); ++i )
				{
					const auto p = xy( o[0] );
					const auto q = xy( o[i] );
					const auto r = xy( o[i + 1] );
					area += ( q.x - p.x ) * ( r.y - p.y ) - ( q.y - p.y ) * ( r.x - p.x );
				}
				good[s] = o.size() >= 3 && area > 0.02f;
			}
			// a sliver isn't worth cutting off, and dropping it would leave a hole
			if( good[0] && good[1] )
			{
				go( cut.neg, out[0] );
				go( cut.pos, out[1] );
			}
			else
			{
				go( good[1] ? cut.pos : cut.neg, poly );
			}
		};
		const size_t before = pieces.size();
		go( 0, { 0, 1, 2 } );
		if( pieces.size() == before )
		{
			pieces.push_back( { { 0, 1, 2 }, static_cast<uint32_t>( t ), plan.tree[0].label } );
		}
	}

	// Each piece, with the points other triangles put on its edges, is triangulated by clipping the best-shaped ear
	CutMesh out;
	for( auto& piece : pieces )
	{
		const size_t t = piece.tri;
		auto& loc = locals[t];
		const std::array<uint32_t, 3> corner = { loc[0].id, loc[1].id, loc[2].id };
		for( size_t z = 0; z < 3; ++z )
		{
			size_t k0 = ( z + 1 ) % 3;
			size_t k1 = ( z + 2 ) % 3;
			if( corner[k0] > corner[k1] )
			{
				std::swap( k0, k1 );
			}
			const auto it = edgePoints.find( { corner[k0], corner[k1] } );
			if( it == edgePoints.end() )
			{
				continue;
			}
			for( const auto& e : it->second )
			{
				bool have = false;
				for( const auto& l : loc )
				{
					have |= l.id == e.id;
				}
				if( !have )
				{
					std::array<float, 3> w{};
					w[k0] = 1 - e.t;
					w[k1] = e.t;
					loc.push_back( { e.id, w } );
				}
			}
		}
		std::vector<uint32_t> poly;
		for( size_t i = 0; i < piece.poly.size(); ++i )
		{
			const uint32_t a = piece.poly[i];
			const uint32_t b = piece.poly[( i + 1 ) % piece.poly.size()];
			poly.push_back( a );
			std::vector<std::pair<float, uint32_t>> on;
			const auto& wa = loc[a].w;
			const auto& wb = loc[b].w;
			size_t axis = 0;
			for( size_t k = 1; k < 3; ++k )
			{
				if( std::fabs( wb[k] - wa[k] ) > std::fabs( wb[axis] - wa[axis] ) )
				{
					axis = k;
				}
			}
			for( uint32_t l = 0; l < static_cast<uint32_t>( loc.size() ); ++l )
			{
				if( l == a || l == b || wb[axis] == wa[axis] )
				{
					continue;
				}
				const float f = ( loc[l].w[axis] - wa[axis] ) / ( wb[axis] - wa[axis] );
				if( f <= 0 || f >= 1 )
				{
					continue;
				}
				float e = 0;
				for( size_t k = 0; k < 3; ++k )
				{
					e = std::max( e, std::fabs( wa[k] + ( wb[k] - wa[k] ) * f - loc[l].w[k] ) );
				}
				if( e < 2e-5f )
				{
					on.emplace_back( f, l );
				}
			}
			std::sort( on.begin(), on.end() );
			for( const auto& o : on )
			{
				poly.push_back( o.second );
			}
		}
		const Vector3 faceNormal = lod.AreaNormal( t );
		auto quality = [&]( uint32_t i, uint32_t j, uint32_t k ) {
			const Vector3 a = points[loc[i].id];
			const Vector3 b = points[loc[j].id];
			const Vector3 c = points[loc[k].id];
			const float l = std::max( { Dot( b - a, b - a ), Dot( c - b, c - b ), Dot( a - c, a - c ) } );
			const float s = Dot( Cross( b - a, c - a ), faceNormal ) > 0 ? 1.f : -1.f;
			return l > 0 ? s * Length( Cross( b - a, c - a ) ) / l : 0;
		};
		auto areaOf = [&]( uint32_t i, uint32_t j, uint32_t k ) { return static_cast<double>( Length( Cross( points[loc[j].id] - points[loc[i].id], points[loc[k].id] - points[loc[i].id] ) ) ); };
		double left = 0;
		for( size_t k = 1; k + 1 < poly.size(); ++k )
		{
			left += areaOf( poly[0], poly[k], poly[k + 1] );
		}
		std::vector<std::array<uint32_t, 3>> tris;
		while( poly.size() > 3 )
		{
			const size_t n = poly.size();
			size_t bi = 0;
			float bq = -2;
			for( size_t i = 0; i < n; ++i )
			{
				const float q = quality( poly[( i + n - 1 ) % n], poly[i], poly[( i + 1 ) % n] );
				if( q <= 1e-5f )
				{
					continue;
				}
				if( areaOf( poly[( i + n - 1 ) % n], poly[i], poly[( i + 1 ) % n] ) > left * 0.9999 )
				{
					continue; // what is left must keep some area
				}
				if( q > bq )
				{
					bq = q;
					bi = i;
				}
			}
			if( bq < 0 )
			{
				break;
			}
			tris.push_back( { poly[( bi + n - 1 ) % n], poly[bi], poly[( bi + 1 ) % n] } );
			left -= areaOf( tris.back()[0], tris.back()[1], tris.back()[2] );
			poly.erase( poly.begin() + static_cast<std::ptrdiff_t>( bi ) );
		}
		for( size_t k = 1; k + 1 < poly.size(); ++k )
		{
			tris.push_back( { poly[0], poly[k], poly[k + 1] } );
		}
		for( const auto& tri : tris )
		{
			if( tri[0] == tri[1] || tri[1] == tri[2] || tri[0] == tri[2] )
			{
				continue; // zero-area triangles stay: dropping them would open edges
			}
			for( uint32_t const l : tri )
			{
				out.idx.push_back( loc[l].id );
			}
			out.area.push_back( lod.area[t] );
			out.shapeTri.push_back( static_cast<uint32_t>( t ) );
			for( size_t s = 0; s < sets; ++s )
			{
				out.labels.push_back( piece.label[s] );
			}
		}
	}
	out.points = std::move( points );
	return out;
}

// ---- The chain ----------------------------------------------------------------------------------------------------------------

struct Fit
{
	TriMesh shape;
	CutMesh cut;
	float keep = 0;
};

/** Cuts the shape, adding the cut triangles on top of its own. keep doubles (at most CUT_KEEP_ROUNDS times) while the cuts add more than MAX_CUT_SHARE of
 *  the shape's triangles; if it runs out, the last cuts stay. If shape + cuts exceed maxTris, the cuts yield first: keep keeps doubling until they fit,
 *  up to MAX_CUT_KEEP. If they still don't fit, the shape is simplified further, in proportion, and cut again from the first keep, until it fits.
 *  Returns a fit without cut triangles if it doesn't. */
Fit CutShape( const Source& src, const Input& in, TriMesh shape, float px, size_t maxTris, Timings& timings )
{
	size_t budget = shape.Tris();
	if( budget > maxTris )
	{
		budget = maxTris;
		shape = Timed( timings.simplify, [&]() { return Simplify( src, in, FLT_MAX, px, budget ); } );
	}
	for( int round = 0;; ++round )
	{
		float keep = FIRST_CUT_KEEP;
		const std::vector<CutPlan> plans = Timed( timings.cut, [&]() { return PlanCuts( src, shape, px, timings ); } );
		CutMesh cut = Timed( timings.cut, [&]() { return Cut( src, shape, plans, px, keep ); } );
		const double maxCuts = static_cast<double>( shape.Tris() ) * MAX_CUT_SHARE;
		// Higher keeps only turn split nodes of the same plans into leaves
		for( int k = 0; k < CUT_KEEP_ROUNDS; ++k )
		{
			if( static_cast<double>( cut.Tris() - shape.Tris() ) <= maxCuts )
			{
				break;
			}
			++timings.keepRounds;
			keep *= 2;
			cut = Timed( timings.cut, [&]() { return Cut( src, shape, plans, px, keep ); } );
		}
		// The cuts yield before the shape, but only up to MAX_CUT_KEEP: coarser keeps until shape + cuts fit
		while( cut.Tris() > maxTris && keep < MAX_CUT_KEEP )
		{
			++timings.capKeepRounds;
			keep *= 2;
			cut = Timed( timings.cut, [&]() { return Cut( src, shape, plans, px, keep ); } );
		}
		const size_t total = cut.Tris();
		if( total <= maxTris )
		{
			return { std::move( shape ), std::move( cut ), keep };
		}
		if( round >= SHRINK_ROUNDS )
		{
			return {};
		}
		++timings.shrinkRounds;
		// Cuts grow about with the shape, so shrink it in proportion
		budget = std::min( budget - 1, static_cast<size_t>( static_cast<double>( budget ) * static_cast<double>( maxTris ) / static_cast<double>( total ) * 0.99 ) );
		shape = Timed( timings.simplify, [&]() { return Simplify( src, in, FLT_MAX, px, budget ); } );
	}
}

/** A shape simplified to the maximum pixel error, and the MeshOptimizer error target (world units) that gave it. */
struct Calibrated
{
	TriMesh shape;
	float errorTarget = 0;
	float error = 0; // measured, pixels
	int steps = 0;
};

/** Searches MeshOptimizer's error target, from seed (world units), until the shape's measured error is within [CALIBRATION_LOW, CALIBRATION_HIGH] * maxPixelError,
 *  without a triangle limit (the triangle cap applies after the cuts). Searches in log space: a secant between the closest tries above and below, else assuming error grows like the target. */
Calibrated CalibrateShape( const Source& src, const Input& in, float px, float maxPixelError, float seed, Timings& timings )
{
	struct Try
	{
		double x; // log error target
		double y; // log measured / maximum pixel error
		Calibrated result;
	};
	std::vector<Try> tries;
	const double low = std::log( static_cast<double>( CALIBRATION_LOW ) );
	const double high = std::log( static_cast<double>( CALIBRATION_HIGH ) );
	const double maxStep = std::log( CALIBRATION_MAX_STEP );
	double x = std::log( static_cast<double>( std::max( seed, FLT_MIN ) ) );
	for( int i = 0; i < CALIBRATION_STEPS; ++i )
	{
		Try t{ x, 0, {} };
		t.result.errorTarget = static_cast<float>( std::exp( x ) );
		t.result.shape = Timed( timings.simplify, [&]() { return Simplify( src, in, t.result.errorTarget, px, 0 ); } );
		t.result.error = Timed( timings.measure, [&]() { return MeasureWorst( src, t.result.shape, px ) / px; } );
		t.y = std::log( static_cast<double>( std::max( t.result.error, FLT_MIN ) ) / static_cast<double>( maxPixelError ) );
		tries.push_back( std::move( t ) );
		const Try& last = tries.back();
		if( last.y >= low && last.y <= high )
		{
			break;
		}
		// Bracket by error target, not by error: the measured error is flat over wide ranges, so the try closest in error may be far from the jump
		const Try* below = nullptr;
		const Try* above = nullptr;
		for( const Try& k : tries )
		{
			if( k.y < 0 && ( !below || k.x > below->x ) )
			{
				below = &k;
			}
			if( k.y >= 0 && ( !above || k.x < above->x ) )
			{
				above = &k;
			}
		}
		double next = last.x - last.y;
		if( below && above && above->x > below->x )
		{
			const double f = below->y / ( below->y - above->y );
			next = below->x + ( above->x - below->x ) * std::clamp( f, 0.1, 0.9 );
		}
		else if( tries.size() >= 2 )
		{
			const Try& prev = tries[tries.size() - 2];
			const double slope = ( last.y - prev.y ) / ( last.x - prev.x );
			next = last.x - last.y / ( std::isfinite( slope ) && slope > 0 ? std::clamp( slope, 0.25, 4.0 ) : 1.0 );
		}
		x = std::clamp( next, last.x - maxStep, last.x + maxStep );
	}
	// Within the maximum error (with tolerance) and closest to it, else the least error; at the same error, the larger error target (fewer triangles)
	size_t best = 0;
	for( size_t k = 1; k < tries.size(); ++k )
	{
		const Try& t = tries[k];
		const Try& b = tries[best];
		const bool fits = t.y <= high;
		const bool bestFits = b.y <= high;
		const bool same = std::fabs( t.y - b.y ) <= CALIBRATION_SAME_ERROR;
		const bool better = fits ? ( !bestFits || ( !same && t.y > b.y ) ) : ( !bestFits && !same && t.y < b.y );
		if( better || ( fits == bestFits && same && t.x > b.x ) )
		{
			best = k;
		}
	}
	Calibrated out = std::move( tries[best].result );
	out.steps = static_cast<int>( tries.size() );
	return out;
}

void Compact( const std::vector<Vector3>& pos, const std::vector<uint32_t>& idx, std::vector<Vector3>& outPos, std::vector<uint32_t>& outIdx )
{
	std::vector<uint32_t> remap( pos.size(), NO_INDEX );
	outPos.clear();
	outIdx.clear();
	outIdx.reserve( idx.size() );
	for( uint32_t const i : idx )
	{
		if( remap[i] == NO_INDEX )
		{
			remap[i] = static_cast<uint32_t>( outPos.size() );
			outPos.push_back( pos[i] );
		}
		outIdx.push_back( remap[i] );
	}
}

struct ChainLod
{
	LodShape shape;
	size_t triangles = 0;
	double seconds = 0;
};

} // namespace

uint32_t LodThresholdForError( uint32_t targetSize, float surfaceError, float maxPixelError )
{
	if( !( surfaceError > 0 ) || !( maxPixelError > 0 ) )
	{
		return std::max( 1u, targetSize );
	}
	const double size = static_cast<double>( targetSize ) * static_cast<double>( maxPixelError ) / static_cast<double>( surfaceError );
	const uint32_t threshold = size >= static_cast<double>( targetSize ) ? targetSize : static_cast<uint32_t>( std::floor( size ) );
	return std::max( 1u, threshold );
}

std::vector<size_t> TrimLodChain( const std::vector<uint32_t>& thresholds, const std::vector<size_t>& triangleCounts, uint32_t maxLods )
{
	constexpr double TIE_TOLERANCE = 1e-9;
	std::vector<size_t> kept( thresholds.size() );
	std::iota( kept.begin(), kept.end(), static_cast<size_t>( 0 ) );
	const size_t limit = std::max<size_t>( 1, maxLods );
	while( kept.size() > limit )
	{
		double minGap = std::numeric_limits<double>::max();
		double minDrop = std::numeric_limits<double>::max();
		size_t candidate = 0;
		for( size_t i = 1; i + 1 < kept.size(); ++i )
		{
			// Log-scale gap between the switch sizes on either side once LOD i is gone
			const double gap = std::log( static_cast<double>( std::max( 1u, thresholds[kept[i - 1]] ) ) / static_cast<double>( std::max( 1u, thresholds[kept[i + 1]] ) ) );
			const auto previous = static_cast<double>( triangleCounts[kept[i - 1]] );
			const double drop = previous > 0 ? ( previous - static_cast<double>( triangleCounts[kept[i]] ) ) / previous : 0;
			const bool tie = std::abs( gap - minGap ) <= TIE_TOLERANCE;
			if( ( !tie && gap < minGap ) || ( tie && drop < minDrop ) )
			{
				minGap = gap;
				minDrop = drop;
				candidate = i;
			}
		}
		if( candidate == 0 )
		{
			kept.pop_back();
		}
		else
		{
			kept.erase( kept.begin() + static_cast<std::ptrdiff_t>( candidate ) );
		}
	}
	return kept;
}

void ValidateMeshOptimizerLodSource( const cmf::Mesh& mesh )
{
	const std::string name = ToStdString( mesh.name );
	if( mesh.topology != cmf::MeshTopology::TriangleList )
	{
		throw std::runtime_error( "Mesh " + name + " is not a triangle list; the MeshOptimizer LOD method needs triangles." );
	}
	if( mesh.lods.empty() )
	{
		throw std::runtime_error( "Mesh " + name + " has no LOD0." );
	}
	const auto* position = cmf::FindElement( mesh.decl, cmf::Usage::Position );
	if( !position || position->elementCount != 3 )
	{
		throw std::runtime_error( "Mesh " + name + " has no 3-component vertex positions, which LOD generation needs." );
	}
	// A skeleton reference alone is fine: without bone bindings and bone elements, the vertices are rigid
	if( !mesh.boneBindings.empty() || cmf::FindElement( mesh.decl, cmf::Usage::BoneIndices ) || cmf::FindElement( mesh.decl, cmf::Usage::BoneWeights ) )
	{
		throw std::runtime_error( "Mesh " + name + " is skinned; the MeshOptimizer LOD method supports static meshes only." );
	}
	if( !mesh.morphTargets.targets.empty() )
	{
		throw std::runtime_error( "Mesh " + name + " has morph targets; the MeshOptimizer LOD method supports static meshes only." );
	}
}

LodSourceMesh ExtractLodSource( const cmf::Mesh& mesh, const cmf::BufferManager& bufferManager )
{
	ValidateMeshOptimizerLodSource( mesh );
	const auto& lod = mesh.lods[0];
	LodSourceMesh out;

	const cmf::ConstBufferElementStream<Vector3> positions( *cmf::FindElement( mesh.decl, cmf::Usage::Position ), lod.vb, bufferManager );
	out.positions.reserve( positions.size() );
	for( auto position : positions )
	{
		out.positions.push_back( position );
	}
	if( const auto* normal = cmf::FindElement( mesh.decl, cmf::Usage::Normal ) )
	{
		const cmf::ConstBufferElementStream<Vector3> normals( *normal, lod.vb, bufferManager );
		for( auto normal : normals )
		{
			out.normals.push_back( normal );
		}
	}
	std::vector<const cmf::VertexElement*> uvElements;
	for( const auto& element : mesh.decl )
	{
		if( element.usage == cmf::Usage::TexCoord )
		{
			uvElements.push_back( &element );
		}
	}
	std::sort( uvElements.begin(), uvElements.end(), []( const cmf::VertexElement* a, const cmf::VertexElement* b ) { return a->usageIndex < b->usageIndex; } );
	for( const auto* element : uvElements )
	{
		out.uvUsageIndices.push_back( element->usageIndex );
		const cmf::ConstBufferElementStream<Vector2> uvs( *element, lod.vb, bufferManager );
		auto& set = out.uvSets.emplace_back();
		set.reserve( uvs.size() );
		for( auto uv : uvs )
		{
			set.push_back( uv );
		}
	}
	if( !out.normals.empty() )
	{
		for( const auto& element : mesh.decl )
		{
			const auto* binormal = cmf::FindElement( mesh.decl, cmf::Usage::Binormal, element.usageIndex );
			if( element.usage != cmf::Usage::Tangent || element.elementCount < 3 || !binormal || binormal->elementCount < 3 )
			{
				continue;
			}
			LodTangentSet set;
			set.usageIndex = element.usageIndex;
			const cmf::ConstBufferElementStream<Vector3> tangents( element, lod.vb, bufferManager );
			const cmf::ConstBufferElementStream<Vector3> binormals( *binormal, lod.vb, bufferManager );
			for( uint32_t i = 0; i < tangents.size(); ++i )
			{
				set.tangents.push_back( tangents[i] );
				set.binormals.push_back( binormals[i] );
			}
			out.tangentSets.push_back( std::move( set ) );
		}
		std::sort( out.tangentSets.begin(), out.tangentSets.end(), []( const LodTangentSet& a, const LodTangentSet& b ) { return a.usageIndex < b.usageIndex; } );
	}
	if( const auto* lockElement = cmf::FindElement( mesh.decl, cmf::Usage::Color, LOCKED_VERTEX_USAGE_INDEX ) )
	{
		const cmf::ConstBufferElementStream<Vector4> colors( *lockElement, lod.vb, bufferManager );
		out.locked.resize( colors.size() );
		for( uint32_t i = 0; i < colors.size(); ++i )
		{
			out.locked[i] = colors[i].x > 0 ? 1 : 0;
		}
	}

	const cmf::ConstIndexBufferStream indices( lod.ib, bufferManager );
	if( indices.size() % 3 != 0 )
	{
		throw std::runtime_error( "Mesh " + ToStdString( mesh.name ) + " has an index count that is not a multiple of 3." );
	}
	out.indices.reserve( indices.size() );
	for( unsigned int indice : indices )
	{
		if( indice >= out.positions.size() )
		{
			throw std::runtime_error( "Mesh " + ToStdString( mesh.name ) + " has an index out of range." );
		}
		out.indices.push_back( indice );
	}
	out.triangleAreas.assign( out.indices.size() / 3, 0 );
	for( uint32_t a = 0; a < static_cast<uint32_t>( lod.areas.size() ); ++a )
	{
		// firstElement and elementCount count triangles
		const auto& area = lod.areas[a];
		const size_t end = std::min<size_t>( out.triangleAreas.size(), static_cast<size_t>( area.firstElement ) + area.elementCount );
		for( size_t t = area.firstElement; t < end; ++t )
		{
			out.triangleAreas[t] = a;
		}
	}
	return out;
}

float MeasureLodSurfaceError( const LodSourceMesh& source, const std::vector<Vector3>& positions, const std::vector<uint32_t>& indices, float screenSize )
{
	const Source src( source );
	if( !( src.diameter > 0 ) || !( screenSize > 0 ) )
	{
		return 0;
	}
	TriMesh lod;
	lod.pos = positions;
	lod.idx = indices;
	const float px = src.diameter / screenSize;
	return MeasureWorst( src, lod, px ) / px;
}

std::vector<LodShape> GenerateLodShapes( const LodSourceMesh& source, const MeshOptimizerLodOptions& options, uint32_t firstTargetSize )
{
	const Source src( source );
	return lod::GenerateLodShapes( src, options, firstTargetSize );
}

std::vector<LodShape> lod::GenerateLodShapes( const Source& src, const MeshOptimizerLodOptions& options, uint32_t firstTargetSize )
{
	if( !src.mesh.Tris() || !( src.diameter > 0 ) )
	{
		return {};
	}
	Timings timings;
	std::map<float, Input> inputs; // by kept seam share
	auto inputFor = [&]( float share ) -> const Input& {
		auto it = inputs.find( share );
		if( it == inputs.end() )
		{
			it = inputs.emplace( share, Timed( timings.input, [&]() { return BuildInput( src, share ); } ) ).first;
		}
		return it->second;
	};

	std::vector<ChainLod> chain;
	size_t previous = src.mesh.Tris();
	uint32_t target = firstTargetSize;
	// MeshOptimizer error target per maximum pixel error (world units), learnt along this mesh's chain: MeshOptimizer's error is not our measured error
	float ratio = 1;
	while( target >= MIN_SCREEN_SIZE )
	{
		const auto start = std::chrono::steady_clock::now();
		timings = Timings();
		const float px = src.diameter / static_cast<float>( target );
		const auto maxTris = static_cast<size_t>( static_cast<double>( previous ) * MAX_TRIANGLE_RATIO );
		if( maxTris == 0 )
		{
			break;
		}
		const float maxError = options.maxPixelError * px;
		auto measure = [&]( const TriMesh& lod ) { return Timed( timings.measure, [&]() { return MeasureWorst( src, lod, px ) / px; } ); };

		// The shape alone at the maximum pixel error (at least 10% smaller than the LOD before it), then the cuts on top
		const Input& plain = inputFor( 0 );
		const float startRatio = ratio;
		Calibrated calibrated = CalibrateShape( src, plain, px, options.maxPixelError, ratio * maxError, timings );
		if( !calibrated.shape.Tris() )
		{
			break;
		}
		ratio = calibrated.errorTarget / maxError;
		const float shapeError = calibrated.error;
		const size_t shapeTris = calibrated.shape.Tris();
		Fit chosen = CutShape( src, plain, std::move( calibrated.shape ), px, maxTris, timings );
		if( !chosen.cut.Tris() )
		{
			break; // locked vertices leave too little to remove
		}
		float error = measure( chosen.cut.Mesh() );
		float share = 0;
		// Seams only get what is left once the LOD is as good as it is without them, in as many triangles
		const size_t plainTris = chosen.cut.Tris();
		const float limit = std::max( options.maxPixelError, error * KEPT_SEAM_ERROR_RATIO );
		std::ostringstream seamErrors;
		seamErrors << " 0%:" << error;
		for( float top = KEPT_SEAM_SHARE; top >= MIN_KEPT_SEAM_SHARE; top *= 0.5f )
		{
			const Input& in = inputFor( top );
			Fit fit = CutShape( src, in, Timed( timings.simplify, [&]() { return Simplify( src, in, calibrated.errorTarget, px, 0 ); } ), px, plainTris, timings );
			if( !fit.cut.Tris() )
			{
				continue;
			}
			const float e = measure( fit.cut.Mesh() );
			seamErrors << " " << top << "%:" << e;
			if( e <= limit )
			{
				chosen = std::move( fit );
				error = e;
				share = top;
				break;
			}
			if( e > limit * KEPT_SEAM_GIVE_UP )
			{
				break; // far off: smaller shares rarely get within the limit, and each try costs a cut
			}
		}

		ChainLod lod;
		lod.shape.targetSize = target;
		lod.shape.surfaceError = error;
		lod.shape.threshold = LodThresholdForError( target, error, options.maxPixelError );
		lod.shape.keptSeamShare = share;
		lod.shape.cutKeep = chosen.keep;
		Compact( chosen.shape.pos, chosen.shape.idx, lod.shape.positions, lod.shape.indices );
		lod.shape.triangleAreas = chosen.shape.area;
		Compact( chosen.cut.points, chosen.cut.idx, lod.shape.cutPositions, lod.shape.cutIndices );
		lod.shape.cutTriangleAreas = chosen.cut.area;
		lod.shape.cutShapeTriangle = chosen.cut.shapeTri;
		lod.shape.cutCharts = chosen.cut.labels;
		lod.triangles = chosen.cut.Tris();
		lod.seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - start ).count();
		auto step = []( const char* name, const StepTime& t ) {
			std::ostringstream s;
			s << ", " << name << " " << t.seconds << " s/" << t.calls;
			return s.str();
		};
		std::cerr << "LOD target " << target << " px: " << lod.seconds << " s" << step( "input", timings.input ) << step( "simplify", timings.simplify ) << step( "cut", timings.cut )
				  << step( "measure", timings.measure ) << ", " << calibrated.steps << " calibration steps, shape " << shapeTris << " tris " << shapeError << " px, ratio " << startRatio
				  << " -> " << ratio << ", " << timings.shrinkRounds << " shrink rounds, " << timings.keepRounds << " keep rounds, " << timings.capKeepRounds << " cap keep rounds, " << timings.cutSkipped << "/" << timings.cutTris << " cut plans skipped, kept seams" << seamErrors.str()
				  << ", chosen " << share << "%, " << chosen.shape.Tris() << " + " << lod.triangles - chosen.shape.Tris() << " tris, keep " << chosen.keep << ", error " << error << " px\n";
		previous = lod.triangles;
		const uint32_t threshold = lod.shape.threshold;
		chain.push_back( std::move( lod ) );
		if( threshold <= MIN_SCREEN_SIZE )
		{
			break;
		}
		target = std::max( MIN_SCREEN_SIZE, threshold / 2 );
	}

	// LOD0 has no threshold of its own: the first target size stands in for it
	std::vector<uint32_t> thresholds{ firstTargetSize };
	std::vector<size_t> counts{ src.mesh.Tris() };
	for( const auto& lod : chain )
	{
		thresholds.push_back( lod.shape.threshold );
		counts.push_back( lod.triangles );
	}
	std::vector<LodShape> result;
	for( size_t const k : TrimLodChain( thresholds, counts, options.maxLods ) )
	{
		if( k > 0 )
		{
			result.push_back( std::move( chain[k - 1].shape ) );
		}
	}
	return result;
}

void MeshOptimizerGenerateLods( cmf::Mesh& mesh, const MeshOptimizerLodOptions& options, cmf::MemoryAllocator& allocator, cmf::BufferManager& bufferAllocator )
{
	const auto start = std::chrono::steady_clock::now();
	const LodSourceMesh source = ExtractLodSource( mesh, bufferAllocator );
	const Source src( source );
	const auto shapes = lod::GenerateLodShapes( src, options );
	const lod::Rebuilder rebuilder( src, source );
	std::vector<cmf::MeshLod> lods;
	for( const auto& shape : shapes )
	{
		const auto rebuildStart = std::chrono::steady_clock::now();
		const LodAttributes attributes = rebuilder.Rebuild( shape, options.rebuild );
		if( attributes.indices.empty() )
		{
			break;
		}
		lods.push_back( WriteMeshLod( mesh, attributes, shape.threshold, allocator, bufferAllocator ) );
		const double seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - rebuildStart ).count();
		std::cerr << "LOD" << lods.size() << ": threshold " << shape.threshold << " px, " << attributes.indices.size() / 3 << " triangles, " << attributes.positions.size()
				  << " vertices (" << attributes.unsplitVertices << " without corner normal splits, split budget " << attributes.splitBudget << "), rebuild " << seconds << " s\n";
	}
	for( const auto& lod : lods )
	{
		cmf::Modify( mesh.lods, allocator ).push_back( lod );
	}
	const double seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - start ).count();
	std::cerr << "Mesh " << ToStdString( mesh.name ) << ": LOD0 " << source.indices.size() / 3 << " triangles, " << lods.size() << " LODs in " << seconds << " s\n";
}
