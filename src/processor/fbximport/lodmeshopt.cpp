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
// Charts count as having at least this much UV area
constexpr double MIN_UV_AREA = 1e-12;
// Candidate cut lines shorter than this (px) have no direction
constexpr float MIN_LINE_LENGTH = 1e-3f;
// At most this many candidate cut lines between points where samples change chart, picked with these strides
constexpr size_t MAX_SAMPLE_LINES = 80;
constexpr size_t SAMPLE_LINE_STRIDE = 7919;
constexpr size_t SAMPLE_LINE_OTHER_STRIDE = 104729;
// A split must make at least this many square pixels right
constexpr float MIN_SPLIT_GAIN = 0.25f;
// Cut sample queries prefer LOD0 triangles that face at least this much like the LOD triangle; SingleChart also counts those a hair below
constexpr float CUT_FACING_DOT = 0.3f;
constexpr float SINGLE_CHART_FACING_DOT = 0.29f;
// SingleChart's margins for rounding: on the reach, by the source diameter and by the coordinates' scale
constexpr float REACH_MARGIN = 1.001f;
constexpr float DIAMETER_MARGIN = 1e-4f;
constexpr float SCALE_MARGIN = 1e-5f;
// Points within this (barycentric) distance of a polygon edge lie on it
constexpr float ON_EDGE_EPSILON = 2e-5f;
// A cut half with less than this twice-area (square pixels) is a sliver
constexpr float MIN_HALF_AREA = 0.02f;
// Ear clipping: ears of this quality or less are degenerate; an ear may take at most EAR_AREA_LIMIT of the area left
constexpr float MIN_EAR_QUALITY = 1e-5f;
constexpr double EAR_AREA_LIMIT = 0.9999;
// Shrinking: the shape's new triangle budget is a bit below the proportional one
constexpr double SHRINK_MARGIN = 0.99;
// Calibration: a secant step lands within [SECANT_MIN, SECANT_MAX] of the bracket; slopes are clamped to [MIN_SLOPE, MAX_SLOPE]
constexpr double CALIBRATION_SECANT_MIN = 0.1;
constexpr double CALIBRATION_SECANT_MAX = 0.9;
constexpr double CALIBRATION_MIN_SLOPE = 0.25;
constexpr double CALIBRATION_MAX_SLOPE = 4.0;
// TrimLodChain: gaps that differ by at most this are a tie
constexpr double TRIM_TIE_TOLERANCE = 1e-9;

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
auto Timed( StepTime& step, const F& func )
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
			wpu[s][k] = static_cast<float>( std::sqrt( a[1] / std::max( a[0], MIN_UV_AREA ) ) );
		}
	}
	return wpu;
}

/** Cost of the seam on one welded edge in UV set g: its length x how far the UVs jump across it (in world units, at most cap); 0 if it is no seam. */
float SeamCost( const Source& src, const std::vector<std::unordered_map<uint32_t, float>>& wpu, float cap, const std::vector<HalfEdge>& halves, size_t g )
{
	const TriMesh& m = src.mesh;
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
			const float k1 = ( wpu[g].at( src.chart[g][t1] ) + wpu[g].at( src.chart[g][t2] ) ) * HALF_FACTOR;
			auto jump = [&]( uint32_t x, uint32_t y ) { return std::hypot( src.uv[g][x].x - src.uv[g][y].x, src.uv[g][x].y - src.uv[g][y].y ) * k1; };
			const float d = std::min( std::max( jump( a1, a2 ), jump( b1, b2 ) ), cap );
			cost = std::max( cost, len * d );
		}
	}
	return cost;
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
		if( EdgeKeyFirst( key ) == EdgeKeySecond( key ) )
		{
			continue;
		}
		for( size_t g = 0; g < src.uv.size(); ++g )
		{
			const float cost = SeamCost( src, wpu, cap, halves, g );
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
			keep[EdgeKeyFirst( list[i].second )] = 1;
			keep[EdgeKeySecond( list[i].second )] = 1;
		}
	}
	return keep;
}

/** Simplifier vertex key of each LOD0 corner: corners with the same key are one simplifier vertex. */
struct InputKey
{
	Vector3 p;
	uint32_t area = 0;
	std::array<uint32_t, MAX_KEY_SETS> chart{};
	Vector3 n;
};

std::vector<InputKey> InputKeys( const Source& src, size_t keySets, bool normals )
{
	const TriMesh& m = src.mesh;
	std::vector<InputKey> keys( m.idx.size() );
	// The keys are compared as bytes: padding must be zero
	std::memset( static_cast<void*>( keys.data() ), 0, keys.size() * sizeof( InputKey ) );
	for( size_t i = 0; i < m.idx.size(); ++i )
	{
		keys[i].p = m.pos[m.idx[i]];
		keys[i].area = m.area[i / 3];
		for( size_t s = 0; s < keySets; ++s )
		{
			keys[i].chart.at( s ) = src.chart[s][i / 3]; // kept seams: chart borders are vertex seams
		}
		if( normals )
		{
			keys[i].n = src.nrm[m.idx[i]];
		}
	}
	return keys;
}

Input BuildInput( const Source& src, float seamShare )
{
	const TriMesh& m = src.mesh;
	const size_t keySets = seamShare > 0 ? std::min( src.uv.size(), MAX_KEY_SETS ) : 0;
	const bool normals = !src.nrm.empty() && src.nrm.size() == m.pos.size();
	const std::vector<InputKey> keys = InputKeys( src, keySets, normals );
	std::vector<uint32_t> remap( keys.size() );
	const size_t n = keys.empty() ? 0 : meshopt_generateVertexRemap( remap.data(), nullptr, keys.size(), keys.data(), keys.size(), sizeof( InputKey ) );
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
	const Source* src;
	// How close a chart may be to still count as right, world units
	float fine;
	// Wrong-chart area in square pixels that isn't worth a cut
	float keep;

	std::vector<uint32_t> Majority( const std::vector<CutSample>& all, const std::vector<uint32_t>& ids, size_t& wrong ) const
	{
		const size_t sets = src->chart.size();
		std::vector<uint32_t> best( sets );
		for( size_t k = 0; k < sets; ++k )
		{
			std::unordered_map<uint32_t, int> votes;
			for( uint32_t const i : ids )
			{
				++votes[src->chart[k][all[i].tri]];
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

	/** Samples whose chart differs from label in some UV set with no chart of label within fine. */
	[[nodiscard]] size_t VisibleWrong( const std::vector<CutSample>& all, const std::vector<uint32_t>& ids, const std::vector<uint32_t>& label ) const
	{
		const size_t sets = src->chart.size();
		size_t visible = 0;
		for( uint32_t const i : ids )
		{
			bool bad = false;
			for( size_t k = 0; k < sets && !bad; ++k )
			{
				if( src->chart[k][all[i].tri] != label[k] )
				{
					float r2 = fine * fine;
					bad = src->bvh.Nearest( all[i].on, r2, [&]( uint32_t q ) { return src->chart[k][q] == label[k]; } ) == NO_INDEX;
				}
			}
			visible += bad ? 1 : 0;
		}
		return visible;
	}

	// Candidate lines: real chart borders under this triangle, and lines between points where neighbouring samples change chart
	[[nodiscard]] std::vector<std::array<float, 3>> CandidateLines( const std::vector<CutSample>& all, const std::vector<uint32_t>& ids, float sampleArea, const std::vector<std::array<float, 4>>& edges ) const
	{
		const size_t sets = src->chart.size();
		std::vector<std::array<float, 3>> lines;
		auto add = [&]( float x0, float y0, float x1, float y1 ) {
			const float nx = y0 - y1;
			const float ny = x1 - x0;
			const float l = std::hypot( nx, ny );
			if( l > MIN_LINE_LENGTH )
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
				if( src->chart[k][s.tri] != src->chart[k][t.tri] )
				{
					mids.push_back( ( s.xy + t.xy ) / 2 );
					break;
				}
			}
		}
		for( size_t i = 0; i < std::min<size_t>( MAX_SAMPLE_LINES, mids.size() * 2 ); ++i )
		{
			const auto& a = mids[i * SAMPLE_LINE_STRIDE % mids.size()];
			const auto& b = mids[( i * SAMPLE_LINE_OTHER_STRIDE + mids.size() / 2 ) % mids.size()];
			add( a.x, a.y, b.x, b.y );
		}
		return lines;
	}

	/** The samples on the negative and positive side of a line. */
	static void Split( const std::vector<CutSample>& all, const std::vector<uint32_t>& ids, const std::array<float, 3>& line, std::vector<uint32_t>& neg, std::vector<uint32_t>& pos )
	{
		for( uint32_t const i : ids )
		{
			( line[0] * all[i].xy.x + line[1] * all[i].xy.y + line[2] > 0 ? pos : neg ).push_back( i );
		}
	}

	/** The line whose split leaves the fewest wrong samples, if that is fewer than wrong; ~0 if none. */
	size_t BestLine( const std::vector<CutSample>& all, const std::vector<uint32_t>& ids, const std::vector<std::array<float, 3>>& lines, size_t& best ) const
	{
		const size_t stride = std::max<size_t>( 1, lines.size() / 240 );
		size_t bestLine = ~static_cast<size_t>( 0 );
		for( size_t l = 0; l < lines.size(); l += stride )
		{
			std::vector<uint32_t> neg;
			std::vector<uint32_t> pos;
			Split( all, ids, lines[l], neg, pos );
			if( neg.empty() || pos.empty() )
			{
				continue;
			}
			size_t w = 0;
			Majority( all, neg, w );
			Majority( all, pos, w );
			if( w < best )
			{
				best = w;
				bestLine = l;
			}
		}
		return bestLine;
	}

	/** Adds a node for the samples ids to the tree. Returns true if it splits them, into neg and pos. */
	bool AddNode( std::vector<CutNode>& tree, const std::vector<CutSample>& all, const std::vector<uint32_t>& ids, float sampleArea, int depth, const std::vector<std::array<float, 4>>& edges, std::vector<uint32_t>& neg, std::vector<uint32_t>& pos ) const
	{
		size_t wrong = 0;
		const std::vector<uint32_t> label = Majority( all, ids, wrong );
		const size_t id = tree.size();
		tree.push_back( { 0, 0, 0, -1, -1, label } );
		if( !wrong || depth > MAX_CUT_DEPTH )
		{
			return false;
		}
		const size_t visible = VisibleWrong( all, ids, label );
		if( static_cast<float>( visible ) * sampleArea < keep )
		{
			return false;
		}
		const std::vector<std::array<float, 3>> lines = CandidateLines( all, ids, sampleArea, edges );
		size_t best = wrong;
		const size_t bestLine = BestLine( all, ids, lines, best );
		if( bestLine == ~static_cast<size_t>( 0 ) || static_cast<float>( wrong - best ) * sampleArea < MIN_SPLIT_GAIN )
		{
			return false;
		}
		const auto line = lines[bestLine];
		Split( all, ids, line, neg, pos );
		tree[id].nx = line[0];
		tree[id].ny = line[1];
		tree[id].d = line[2];
		tree[id].wrong = static_cast<float>( visible ) * sampleArea;
		return true;
	}

	/** Builds the tree depth first, the negative side of each split first: nodes are numbered in that order. */
	void Build( std::vector<CutNode>& tree, const std::vector<CutSample>& all, const std::vector<uint32_t>& ids, float sampleArea, const std::vector<std::array<float, 4>>& edges ) const
	{
		struct Pending
		{
			std::vector<uint32_t> ids;
			int depth;
			// Node whose child this is, or -1
			int parent;
			bool positive;
		};
		std::vector<Pending> pending{ { ids, 0, -1, false } };
		while( !pending.empty() )
		{
			const Pending job = std::move( pending.back() );
			pending.pop_back();
			const int id = static_cast<int>( tree.size() );
			if( job.parent >= 0 )
			{
				CutNode& parent = tree[static_cast<size_t>( job.parent )];
				( job.positive ? parent.pos : parent.neg ) = id;
			}
			std::vector<uint32_t> neg;
			std::vector<uint32_t> pos;
			if( AddNode( tree, all, job.ids, sampleArea, job.depth, edges, neg, pos ) )
			{
				pending.push_back( { std::move( pos ), job.depth + 1, id, true } );
				pending.push_back( { std::move( neg ), job.depth + 1, id, false } );
			}
		}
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
	box.Grow( reach * REACH_MARGIN + src.diameter * DIAMETER_MARGIN + scale * SCALE_MARGIN );
	const size_t sets = src.chart.size();
	uint32_t first = NO_INDEX;
	const bool same = src.bvh.ForEachInBox( box, [&]( uint32_t q ) {
		// Triangles that clearly fail the filter can't be picked; borderline ones count
		if( src.mesh.area[q] != area || !( Dot( Normalize( src.mesh.AreaNormal( q ) ), nn ) > SINGLE_CHART_FACING_DOT ) )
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

/** Samples of LOD triangle t on an n x n grid, in snake order, with the LOD0 triangles they land on. */
template <typename F>
void SampleCutTriangle( const Source& src, const TriMesh& lod, size_t t, const CutPlan& plan, int n, const F& facing, std::vector<CutSample>& samples, std::vector<uint32_t>& ids, std::set<uint32_t>& tris )
{
	const Vector3 a = lod.P( t, 0 );
	const Vector3 b = lod.P( t, 1 );
	const Vector3 c = lod.P( t, 2 );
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
}

/** Chart border edges of the given LOD0 triangles, in the plan's plane. */
std::vector<std::array<float, 4>> PlanBorderEdges( const Source& src, const std::set<uint32_t>& tris, const CutPlan& plan )
{
	std::vector<std::array<float, 4>> edges;
	for( uint32_t const s : tris )
	{
		for( size_t k = 0; k < 3; ++k )
		{
			if( src.border[s * 3 + k] )
			{
				const Vector3 p = src.mesh.P( s, k ) - plan.a;
				const Vector3 q = src.mesh.P( s, ( k + 1 ) % 3 ) - plan.a;
				edges.push_back( { Dot( p, plan.ex ), Dot( p, plan.ey ), Dot( q, plan.ex ), Dot( q, plan.ey ) } );
			}
		}
	}
	return edges;
}

/** Plans the cuts of LOD triangle t. Returns true if it is skipped: it provably lies on one chart per UV set. */
bool PlanCut( const Source& src, const TriMesh& lod, size_t t, float px, const Cutter& cutter, CutPlan& plan )
{
	const size_t sets = src.chart.size();
	const Vector3 a = lod.P( t, 0 );
	const Vector3 b = lod.P( t, 1 );
	const Vector3 c = lod.P( t, 2 );
	const Vector3 an = lod.AreaNormal( t );
	const Vector3 nn = Normalize( an );
	const Vector3 ex = Normalize( b - a );
	const Vector3 ey = Cross( nn, ex );
	plan.a = a;
	plan.ex = ex * ( 1 / px );
	plan.ey = ey * ( 1 / px );
	if( sets == 0 )
	{
		plan.tree.push_back( {} );
		return false;
	}
	auto facing = [&]( uint32_t q ) { return src.mesh.area[q] == lod.area[t] && Dot( Normalize( src.mesh.AreaNormal( q ) ), nn ) > CUT_FACING_DOT; };
	std::vector<uint32_t> label;
	if( SingleChart( src, a, b, c, lod.area[t], nn, facing, label ) )
	{
		// What sampling would find: no wrong samples, so the plan is a single leaf
		plan.tree.push_back( { 0, 0, 0, -1, -1, label } );
		return true;
	}
	const float area = Length( an ) / ( px * px );
	const int n = std::max( 6, std::min( CUT_GRID, static_cast<int>( std::ceil( std::sqrt( 2 * area ) / 0.4f ) ) ) );
	std::vector<CutSample> samples;
	std::vector<uint32_t> ids;
	std::set<uint32_t> tris;
	SampleCutTriangle( src, lod, t, plan, n, facing, samples, ids, tris );
	cutter.Build( plan.tree, samples, ids, area / static_cast<float>( samples.size() ), PlanBorderEdges( src, tris, plan ) );
	return false;
}

/** Plans the cuts of each LOD triangle for keep = FIRST_CUT_KEEP; Cut applies them for that keep or any larger one. */
std::vector<CutPlan> PlanCuts( const Source& src, const TriMesh& lod, float px, Timings& timings )
{
	const Cutter cutter{ &src, px * 0.5f, FIRST_CUT_KEEP };
	std::vector<CutPlan> plans( lod.Tris() );
	std::vector<char> skipped( lod.Tris() );
	Parallel( lod.Tris(), [&]( size_t t ) { skipped[t] = PlanCut( src, lod, t, px, cutter, plans[t] ) ? 1 : 0; } );
	timings.cutTris += lod.Tris();
	timings.cutSkipped += static_cast<size_t>( std::count( skipped.begin(), skipped.end(), 1 ) );
	return plans;
}

/** Barycentric weights on a LOD triangle. */
using Weights3 = std::array<float, 3>;

/** The weight that changes most from wa to wb. */
size_t LargestChange( const Weights3& wa, const Weights3& wb )
{
	size_t axis = 0;
	for( size_t k = 1; k < 3; ++k )
	{
		if( std::fabs( wb.at( k ) - wa.at( k ) ) > std::fabs( wb.at( axis ) - wa.at( axis ) ) )
		{
			axis = k;
		}
	}
	return axis;
}

/** How far w is from the point at f between wa and wb, in the largest weight difference. */
float OffEdge( const Weights3& wa, const Weights3& wb, float f, const Weights3& w )
{
	float off = 0;
	for( size_t k = 0; k < 3; ++k )
	{
		off = std::max( off, std::fabs( wa.at( k ) + ( wb.at( k ) - wa.at( k ) ) * f - w.at( k ) ) );
	}
	return off;
}

/** Applies the cut plans of a LOD for one keep; see Cut. */
class CutBuilder
{
public:
	CutBuilder( const Source& src, const TriMesh& lod, const std::vector<CutPlan>& plans, float px, float keep ) :
		m_src( &src ),
		m_lod( &lod ),
		m_plans( &plans ),
		m_px( px ),
		m_keep( keep ),
		m_points( lod.pos ),
		m_locals( lod.Tris() )
	{
	}

	CutMesh Build()
	{
		WeldToFirst();
		for( size_t t = 0; t < m_lod->Tris(); ++t )
		{
			CutTriangle( t );
		}
		// Each piece, with the points other triangles put on its edges, is triangulated by clipping the best-shaped ear
		CutMesh out;
		for( const auto& piece : m_pieces )
		{
			std::vector<Local>& loc = m_locals[piece.tri];
			AddEdgePoints( loc );
			const std::vector<uint32_t> poly = PieceBoundary( piece, loc );
			Emit( out, piece, ClipEars( piece.tri, poly, loc ), loc );
		}
		out.points = std::move( m_points );
		return out;
	}

private:
	struct EdgePoint
	{
		float t;
		uint32_t id;
	};
	struct Piece
	{
		std::vector<uint32_t> poly;
		uint32_t tri;
		std::vector<uint32_t> label;
	};
	struct Local
	{
		uint32_t id;
		Weights3 w;
	};

	// Points made on a LOD edge are shared with every triangle on that edge, so no T-junctions are left: m_weld is the first vertex at each position
	void WeldToFirst()
	{
		m_weld = WeldPositions( m_lod->pos );
		std::vector<uint32_t> first( m_lod->pos.size(), NO_INDEX );
		for( uint32_t i = 0; i < static_cast<uint32_t>( m_weld.size() ); ++i )
		{
			uint32_t& f = first[m_weld[i]];
			if( f == NO_INDEX )
			{
				f = i;
			}
			m_weld[i] = f;
		}
	}

	/** The corners of a LOD triangle, as points, from its locals. */
	static std::array<uint32_t, 3> Corners( const std::vector<Local>& loc )
	{
		return { loc[0].id, loc[1].id, loc[2].id };
	}

	[[nodiscard]] Vector2 Xy( size_t t, uint32_t l ) const
	{
		const CutPlan& plan = ( *m_plans )[t];
		const Vector3 p = m_points[m_locals[t][l].id] - plan.a;
		return { Dot( p, plan.ex ), Dot( p, plan.ey ) };
	}

	void CutTriangle( size_t t )
	{
		const CutPlan& plan = ( *m_plans )[t];
		auto& loc = m_locals[t];
		for( size_t c = 0; c < 3; ++c )
		{
			Weights3 w{};
			w.at( c ) = 1;
			loc.push_back( { m_weld[m_lod->idx[t * 3 + c]], w } );
		}
		const size_t before = m_pieces.size();
		// Depth first, the negative side of each cut first
		std::vector<std::pair<int, std::vector<uint32_t>>> pending{ { 0, { 0, 1, 2 } } };
		while( !pending.empty() )
		{
			const auto [node, poly] = std::move( pending.back() );
			pending.pop_back();
			const CutNode& cut = plan.tree[static_cast<size_t>( node )];
			if( cut.pos < 0 || cut.wrong < m_keep )
			{
				m_pieces.push_back( { poly, static_cast<uint32_t>( t ), cut.label } );
				continue;
			}
			std::vector<uint32_t> neg;
			std::vector<uint32_t> pos;
			SplitPolygon( t, cut, poly, neg, pos );
			const bool goodNeg = GoodHalf( t, neg );
			const bool goodPos = GoodHalf( t, pos );
			// a sliver isn't worth cutting off, and dropping it would leave a hole
			if( goodNeg && goodPos )
			{
				pending.emplace_back( cut.pos, std::move( pos ) );
				pending.emplace_back( cut.neg, std::move( neg ) );
			}
			else
			{
				pending.emplace_back( goodPos ? cut.pos : cut.neg, poly );
			}
		}
		if( m_pieces.size() == before )
		{
			m_pieces.push_back( { { 0, 1, 2 }, static_cast<uint32_t>( t ), plan.tree[0].label } );
		}
	}

	/** Signed distances (px) of the polygon's corners to the cut line. Corners close to the line snap onto it, but only the closest of neighbouring ones:
	 *  otherwise both halves would keep the edge between them. */
	[[nodiscard]] std::vector<float> SnappedSides( size_t t, const CutNode& cut, const std::vector<uint32_t>& poly ) const
	{
		std::vector<float> side;
		for( uint32_t const l : poly )
		{
			const auto q = Xy( t, l );
			side.push_back( cut.nx * q.x + cut.ny * q.y + cut.d );
		}
		const auto raw = side;
		const size_t n = raw.size();
		auto nearLine = [&]( size_t k ) { return std::fabs( raw[k] ) < CUT_SNAP; };
		auto closer = [&]( size_t i, size_t k ) { return std::fabs( raw[i] ) < std::fabs( raw[k] ) || ( std::fabs( raw[i] ) == std::fabs( raw[k] ) && i < k ); };
		for( size_t i = 0; i < n; ++i )
		{
			if( std::fabs( raw[i] ) >= CUT_SNAP )
			{
				continue;
			}
			bool closest = true;
			for( size_t k = 1; k < n && closest && nearLine( ( i + k ) % n ); ++k )
			{
				closest = closer( i, ( i + k ) % n );
			}
			for( size_t k = 1; k < n && closest && nearLine( ( i + n - k ) % n ); ++k )
			{
				closest = closer( i, ( i + n - k ) % n );
			}
			if( closest )
			{
				side[i] = 0;
			}
		}
		return side;
	}

	/** The point where the cut crosses the LOD edge opposite corner zero: an existing point on that edge within CUT_SNAP, or a new one. Moves w onto the edge. */
	uint32_t PointOnLodEdge( size_t t, const Local& li, const Local& lj, size_t zero, Weights3& w )
	{
		const auto corner = Corners( m_locals[t] );
		size_t k0 = ( zero + 1 ) % 3;
		size_t k1 = ( zero + 2 ) % 3;
		if( corner.at( k0 ) > corner.at( k1 ) )
		{
			std::swap( k0, k1 );
		}
		const Vector3 p0 = m_points[corner.at( k0 )];
		const Vector3 p1 = m_points[corner.at( k1 )];
		const float len = Length( p1 - p0 ) / m_px;
		float along = w.at( k1 );
		auto& list = m_edgePoints[{ corner.at( k0 ), corner.at( k1 ) }];
		const float t0 = li.w.at( k1 );
		const float t1 = lj.w.at( k1 ); // only snap to points inside this polygon's own stretch of the edge
		uint32_t made = NO_INDEX;
		for( const auto& e : list )
		{
			if( std::fabs( e.t - along ) * len < CUT_SNAP && e.t >= std::min( t0, t1 ) && e.t <= std::max( t0, t1 ) )
			{
				made = e.id;
				along = e.t;
				break;
			}
		}
		w.at( k1 ) = along;
		w.at( k0 ) = 1 - along;
		if( made == NO_INDEX )
		{
			made = static_cast<uint32_t>( m_points.size() );
			m_points.push_back( p0 + ( p1 - p0 ) * along );
			list.push_back( { along, made } );
		}
		return made;
	}

	/** A point the other side of an earlier cut already made where this cut crosses li - lj (at f), or NO_INDEX. */
	[[nodiscard]] uint32_t ExistingPoint( size_t t, const Local& li, const Local& lj, float f ) const
	{
		const Weights3& wa = li.w;
		const Weights3& wb = lj.w;
		const size_t axis = LargestChange( wa, wb );
		const float len = Length( m_points[lj.id] - m_points[li.id] ) / m_px;
		float best = CUT_SNAP;
		uint32_t made = NO_INDEX;
		for( const auto& l : m_locals[t] )
		{
			if( wb.at( axis ) == wa.at( axis ) )
			{
				break;
			}
			const float g = ( l.w.at( axis ) - wa.at( axis ) ) / ( wb.at( axis ) - wa.at( axis ) );
			const float off = OffEdge( wa, wb, g, l.w );
			if( g > 0 && g < 1 && off < ON_EDGE_EPSILON && std::fabs( g - f ) * len < best )
			{
				best = std::fabs( g - f ) * len;
				made = l.id;
			}
		}
		return made;
	}

	/** The local index of point made in LOD triangle t (the last one if there are several), added with weights w if it has none. */
	uint32_t LocalFor( size_t t, uint32_t made, const Weights3& w )
	{
		auto& loc = m_locals[t];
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
		return l;
	}

	/** The point (local index) where the cut crosses the polygon edge li - lj, at f from li. */
	uint32_t CrossingPoint( size_t t, const Local& li, const Local& lj, float f )
	{
		Weights3 w{};
		for( size_t k = 0; k < 3; ++k )
		{
			w.at( k ) = li.w.at( k ) + ( lj.w.at( k ) - li.w.at( k ) ) * f;
		}
		int zero = -1;
		for( size_t k = 0; k < 3; ++k )
		{
			if( li.w.at( k ) == 0 && lj.w.at( k ) == 0 )
			{
				zero = static_cast<int>( k );
				w.at( k ) = 0;
			}
		}
		uint32_t made = zero >= 0 ? PointOnLodEdge( t, li, lj, static_cast<size_t>( zero ), w ) : ExistingPoint( t, li, lj, f );
		if( made == NO_INDEX )
		{
			const auto corner = Corners( m_locals[t] );
			made = static_cast<uint32_t>( m_points.size() );
			m_points.push_back( m_points[corner[0]] * w[0] + m_points[corner[1]] * w[1] + m_points[corner[2]] * w[2] );
		}
		return LocalFor( t, made, w );
	}

	/** Splits a polygon (local indices of LOD triangle t) along the cut line. */
	void SplitPolygon( size_t t, const CutNode& cut, const std::vector<uint32_t>& poly, std::vector<uint32_t>& neg, std::vector<uint32_t>& pos )
	{
		const std::vector<float> side = SnappedSides( t, cut, poly );
		for( size_t i = 0; i < poly.size(); ++i )
		{
			const size_t j = ( i + 1 ) % poly.size();
			if( side[i] >= 0 )
			{
				pos.push_back( poly[i] );
			}
			if( side[i] <= 0 )
			{
				neg.push_back( poly[i] );
			}
			if( side[i] * side[j] >= 0 )
			{
				continue;
			}
			const float f = side[i] / ( side[i] - side[j] );
			// Copies: CrossingPoint may add locals
			const Local li = m_locals[t][poly[i]];
			const Local lj = m_locals[t][poly[j]];
			const uint32_t l = CrossingPoint( t, li, lj, f );
			neg.push_back( l );
			pos.push_back( l );
		}
	}

	/** Cleans up one half of a split polygon; true if it is worth keeping (not a sliver). */
	bool GoodHalf( size_t t, std::vector<uint32_t>& o ) const
	{
		o.erase( std::unique( o.begin(), o.end() ), o.end() );
		if( o.size() > 1 && o.front() == o.back() )
		{
			o.pop_back();
		}
		float area = 0;
		for( size_t i = 1; i + 1 < o.size(); ++i )
		{
			const auto p = Xy( t, o[0] );
			const auto q = Xy( t, o[i] );
			const auto r = Xy( t, o[i + 1] );
			area += ( q.x - p.x ) * ( r.y - p.y ) - ( q.y - p.y ) * ( r.x - p.x );
		}
		return o.size() >= 3 && area > MIN_HALF_AREA;
	}

	/** Adds the points other triangles made on the LOD triangle's edges to its locals. */
	void AddEdgePoints( std::vector<Local>& loc ) const
	{
		const auto corner = Corners( loc );
		for( size_t z = 0; z < 3; ++z )
		{
			size_t k0 = ( z + 1 ) % 3;
			size_t k1 = ( z + 2 ) % 3;
			if( corner.at( k0 ) > corner.at( k1 ) )
			{
				std::swap( k0, k1 );
			}
			const auto it = m_edgePoints.find( { corner.at( k0 ), corner.at( k1 ) } );
			if( it == m_edgePoints.end() )
			{
				continue;
			}
			for( const auto& e : it->second )
			{
				const bool have = std::any_of( loc.begin(), loc.end(), [&]( const Local& l ) { return l.id == e.id; } );
				if( !have )
				{
					Weights3 w{};
					w.at( k0 ) = 1 - e.t;
					w.at( k1 ) = e.t;
					loc.push_back( { e.id, w } );
				}
			}
		}
	}

	/** Locals strictly inside polygon edge a - b, ordered from a. */
	static std::vector<std::pair<float, uint32_t>> PointsOnEdge( const std::vector<Local>& loc, uint32_t a, uint32_t b )
	{
		std::vector<std::pair<float, uint32_t>> on;
		const Weights3& wa = loc[a].w;
		const Weights3& wb = loc[b].w;
		const size_t axis = LargestChange( wa, wb );
		for( uint32_t l = 0; l < static_cast<uint32_t>( loc.size() ); ++l )
		{
			if( l == a || l == b || wb.at( axis ) == wa.at( axis ) )
			{
				continue;
			}
			const float f = ( loc[l].w.at( axis ) - wa.at( axis ) ) / ( wb.at( axis ) - wa.at( axis ) );
			if( f <= 0 || f >= 1 )
			{
				continue;
			}
			if( OffEdge( wa, wb, f, loc[l].w ) < ON_EDGE_EPSILON )
			{
				on.emplace_back( f, l );
			}
		}
		std::sort( on.begin(), on.end() );
		return on;
	}

	/** The piece's polygon with every local that lies on its edges. */
	static std::vector<uint32_t> PieceBoundary( const Piece& piece, const std::vector<Local>& loc )
	{
		std::vector<uint32_t> poly;
		for( size_t i = 0; i < piece.poly.size(); ++i )
		{
			const uint32_t a = piece.poly[i];
			const uint32_t b = piece.poly[( i + 1 ) % piece.poly.size()];
			poly.push_back( a );
			for( const auto& o : PointsOnEdge( loc, a, b ) )
			{
				poly.push_back( o.second );
			}
		}
		return poly;
	}

	/** Shape quality of a triangle of locals: area over the longest side squared, negative if it faces away from the face. */
	[[nodiscard]] float Quality( const std::vector<Local>& loc, const Vector3& faceNormal, uint32_t i, uint32_t j, uint32_t k ) const
	{
		const Vector3 a = m_points[loc[i].id];
		const Vector3 b = m_points[loc[j].id];
		const Vector3 c = m_points[loc[k].id];
		const float l = std::max( { Dot( b - a, b - a ), Dot( c - b, c - b ), Dot( a - c, a - c ) } );
		const float s = Dot( Cross( b - a, c - a ), faceNormal ) > 0 ? 1.f : -1.f;
		return l > 0 ? s * Length( Cross( b - a, c - a ) ) / l : 0;
	}

	[[nodiscard]] double AreaOf( const std::vector<Local>& loc, uint32_t i, uint32_t j, uint32_t k ) const
	{
		return static_cast<double>( Length( Cross( m_points[loc[j].id] - m_points[loc[i].id], m_points[loc[k].id] - m_points[loc[i].id] ) ) );
	}

	/** Index in poly (of size n) of the best-shaped ear that leaves some area, or n if there is none. */
	[[nodiscard]] size_t BestEar( const std::vector<Local>& loc, const Vector3& faceNormal, const std::vector<uint32_t>& poly, double left ) const
	{
		const size_t n = poly.size();
		size_t bi = n;
		float bq = -2;
		for( size_t i = 0; i < n; ++i )
		{
			const float q = Quality( loc, faceNormal, poly[( i + n - 1 ) % n], poly[i], poly[( i + 1 ) % n] );
			if( q <= MIN_EAR_QUALITY )
			{
				continue;
			}
			if( AreaOf( loc, poly[( i + n - 1 ) % n], poly[i], poly[( i + 1 ) % n] ) > left * EAR_AREA_LIMIT )
			{
				continue; // what is left must keep some area
			}
			if( q > bq )
			{
				bq = q;
				bi = i;
			}
		}
		return bi;
	}

	/** Triangulates a polygon of locals of LOD triangle t by clipping the best-shaped ear, then fanning what is left. */
	[[nodiscard]] std::vector<std::array<uint32_t, 3>> ClipEars( size_t t, std::vector<uint32_t> poly, const std::vector<Local>& loc ) const
	{
		const Vector3 faceNormal = m_lod->AreaNormal( t );
		double left = 0;
		for( size_t k = 1; k + 1 < poly.size(); ++k )
		{
			left += AreaOf( loc, poly[0], poly[k], poly[k + 1] );
		}
		std::vector<std::array<uint32_t, 3>> tris;
		while( poly.size() > 3 )
		{
			const size_t n = poly.size();
			const size_t bi = BestEar( loc, faceNormal, poly, left );
			if( bi == n )
			{
				break;
			}
			tris.push_back( { poly[( bi + n - 1 ) % n], poly[bi], poly[( bi + 1 ) % n] } );
			left -= AreaOf( loc, tris.back()[0], tris.back()[1], tris.back()[2] );
			poly.erase( poly.begin() + static_cast<std::ptrdiff_t>( bi ) );
		}
		for( size_t k = 1; k + 1 < poly.size(); ++k )
		{
			tris.push_back( { poly[0], poly[k], poly[k + 1] } );
		}
		return tris;
	}

	void Emit( CutMesh& out, const Piece& piece, const std::vector<std::array<uint32_t, 3>>& tris, const std::vector<Local>& loc ) const
	{
		const size_t sets = m_src->chart.size();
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
			out.area.push_back( m_lod->area[piece.tri] );
			out.shapeTri.push_back( piece.tri );
			for( size_t s = 0; s < sets; ++s )
			{
				out.labels.push_back( piece.label[s] );
			}
		}
	}

	const Source* m_src;
	const TriMesh* m_lod;
	const std::vector<CutPlan>* m_plans;
	float m_px;
	float m_keep;
	std::vector<uint32_t> m_weld;
	std::vector<Vector3> m_points;
	std::map<std::pair<uint32_t, uint32_t>, std::vector<EdgePoint>> m_edgePoints;
	std::vector<Piece> m_pieces;
	std::vector<std::vector<Local>> m_locals;
};

/** Cuts the LOD's triangles where they cover more than one UV chart visibly (more than keep square pixels wrong), as planned by PlanCuts.
 *  Counts triangles only; no attributes. */
CutMesh Cut( const Source& src, const TriMesh& lod, const std::vector<CutPlan>& plans, float px, float keep )
{
	CutBuilder builder( src, lod, plans, px, keep );
	return builder.Build();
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
		budget = std::min( budget - 1, static_cast<size_t>( static_cast<double>( budget ) * static_cast<double>( maxTris ) / static_cast<double>( total ) * SHRINK_MARGIN ) );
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

/** One calibration try. */
struct CalibrationTry
{
	double x; // log error target
	double y; // log measured / maximum pixel error
	Calibrated result;
};

/** The next log error target after the last try. Brackets by error target, not by error: the measured error is flat over wide ranges, so the try closest
 *  in error may be far from the jump. A secant between the closest tries above and below, else assuming error grows like the target. */
double NextCalibrationTarget( const std::vector<CalibrationTry>& tries )
{
	const CalibrationTry& last = tries.back();
	const CalibrationTry* below = nullptr;
	const CalibrationTry* above = nullptr;
	for( const CalibrationTry& k : tries )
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
		next = below->x + ( above->x - below->x ) * std::clamp( f, CALIBRATION_SECANT_MIN, CALIBRATION_SECANT_MAX );
	}
	else if( tries.size() >= 2 )
	{
		const CalibrationTry& prev = tries[tries.size() - 2];
		const double slope = ( last.y - prev.y ) / ( last.x - prev.x );
		next = last.x - last.y / ( std::isfinite( slope ) && slope > 0 ? std::clamp( slope, CALIBRATION_MIN_SLOPE, CALIBRATION_MAX_SLOPE ) : 1.0 );
	}
	const double maxStep = std::log( CALIBRATION_MAX_STEP );
	return std::clamp( next, last.x - maxStep, last.x + maxStep );
}

/** Within the maximum error (high, with tolerance) and closest to it, else the least error; at the same error, the larger error target (fewer triangles). */
size_t BestCalibrationTry( const std::vector<CalibrationTry>& tries, double high )
{
	size_t best = 0;
	for( size_t k = 1; k < tries.size(); ++k )
	{
		const CalibrationTry& t = tries[k];
		const CalibrationTry& b = tries[best];
		const bool fits = t.y <= high;
		const bool bestFits = b.y <= high;
		const bool same = std::fabs( t.y - b.y ) <= CALIBRATION_SAME_ERROR;
		bool better = false;
		if( fits )
		{
			better = !bestFits || ( !same && t.y > b.y );
		}
		else
		{
			better = !bestFits && !same && t.y < b.y;
		}
		if( better || ( fits == bestFits && same && t.x > b.x ) )
		{
			best = k;
		}
	}
	return best;
}

/** Searches MeshOptimizer's error target, from seed (world units), until the shape's measured error is within [CALIBRATION_LOW, CALIBRATION_HIGH] * maxPixelError,
 *  without a triangle limit (the triangle cap applies after the cuts). Searches in log space (see NextCalibrationTarget). */
Calibrated CalibrateShape( const Source& src, const Input& in, float px, float maxPixelError, float seed, Timings& timings )
{
	std::vector<CalibrationTry> tries;
	const double low = std::log( static_cast<double>( CALIBRATION_LOW ) );
	const double high = std::log( static_cast<double>( CALIBRATION_HIGH ) );
	double x = std::log( static_cast<double>( std::max( seed, FLT_MIN ) ) );
	for( int i = 0; i < CALIBRATION_STEPS; ++i )
	{
		CalibrationTry t{ x, 0, {} };
		t.result.errorTarget = static_cast<float>( std::exp( x ) );
		t.result.shape = Timed( timings.simplify, [&]() { return Simplify( src, in, t.result.errorTarget, px, 0 ); } );
		t.result.error = Timed( timings.measure, [&]() { return MeasureWorst( src, t.result.shape, px ) / px; } );
		t.y = std::log( static_cast<double>( std::max( t.result.error, FLT_MIN ) ) / static_cast<double>( maxPixelError ) );
		tries.push_back( std::move( t ) );
		const CalibrationTry& last = tries.back();
		if( last.y >= low && last.y <= high )
		{
			break;
		}
		x = NextCalibrationTarget( tries );
	}
	Calibrated out = std::move( tries[BestCalibrationTry( tries, high )].result );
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

/** Texture coordinate sets of LOD0, ordered by usage index. */
void ReadUvSets( const cmf::Mesh& mesh, const cmf::BufferManager& bufferManager, LodSourceMesh& out )
{
	const auto& lod = mesh.lods[0];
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
}

/** Tangent frame sets of LOD0 (3-component tangents with a 3-component binormal of the same usage index), ordered by usage index. */
void ReadTangentSets( const cmf::Mesh& mesh, const cmf::BufferManager& bufferManager, LodSourceMesh& out )
{
	const auto& lod = mesh.lods[0];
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

/** LOD0's indices and the mesh area of each triangle. */
void ReadTriangles( const cmf::Mesh& mesh, const cmf::BufferManager& bufferManager, LodSourceMesh& out )
{
	const auto& lod = mesh.lods[0];
	const cmf::ConstIndexBufferStream indices( lod.ib, bufferManager );
	if( indices.size() % 3 != 0 )
	{
		throw std::runtime_error( "Mesh " + ToStdString( mesh.name ) + " has an index count that is not a multiple of 3." );
	}
	out.indices.reserve( indices.size() );
	for( const uint32_t index : indices )
	{
		if( index >= out.positions.size() )
		{
			throw std::runtime_error( "Mesh " + ToStdString( mesh.name ) + " has an index out of range." );
		}
		out.indices.push_back( index );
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
}

/** Kept seam shares to try, largest first: KEPT_SEAM_SHARE halving down to MIN_KEPT_SEAM_SHARE. */
std::vector<float> KeptSeamShares()
{
	std::vector<float> shares;
	float top = KEPT_SEAM_SHARE;
	while( top >= MIN_KEPT_SEAM_SHARE )
	{
		shares.push_back( top );
		top *= HALF_FACTOR;
	}
	return shares;
}

/** Simplifier inputs by kept seam share, built on first use. */
class InputCache
{
public:
	InputCache( const Source& src, Timings& timings ) :
		m_src( &src ),
		m_timings( &timings )
	{
	}

	const Input& For( float share )
	{
		auto it = m_inputs.find( share );
		if( it == m_inputs.end() )
		{
			it = m_inputs.emplace( share, Timed( m_timings->input, [&]() { return BuildInput( *m_src, share ); } ) ).first;
		}
		return it->second;
	}

private:
	const Source* m_src;
	Timings* m_timings;
	std::map<float, Input> m_inputs;
};

float MeasureTimed( const Source& src, const TriMesh& lod, float px, Timings& timings )
{
	return Timed( timings.measure, [&]() { return MeasureWorst( src, lod, px ) / px; } );
}

/** Kept seams: tries the shares from KEPT_SEAM_SHARE down with the shape's error target and as many triangles as chosen has; the first whose error is within
 *  limit replaces chosen. Seams only get what is left once the LOD is as good as it is without them. Returns the chosen share (0: none) and sets error. */
float ChooseKeptSeams( const Source& src, InputCache& inputs, float errorTarget, float px, float limit, Fit& chosen, float& error, Timings& timings, std::ostringstream& seamErrors )
{
	const size_t plainTris = chosen.cut.Tris();
	for( const float top : KeptSeamShares() )
	{
		const Input& in = inputs.For( top );
		Fit fit = CutShape( src, in, Timed( timings.simplify, [&]() { return Simplify( src, in, errorTarget, px, 0 ); } ), px, plainTris, timings );
		if( !fit.cut.Tris() )
		{
			continue;
		}
		const float e = MeasureTimed( src, fit.cut.Mesh(), px, timings );
		seamErrors << " " << top << "%:" << e;
		if( e <= limit )
		{
			chosen = std::move( fit );
			error = e;
			return top;
		}
		if( e > limit * KEPT_SEAM_GIVE_UP )
		{
			break; // far off: smaller shares rarely get within the limit, and each try costs a cut
		}
	}
	return 0;
}

std::string StepTiming( const char* name, const StepTime& t )
{
	std::ostringstream s;
	s << ", " << name << " " << t.seconds << " s/" << t.calls;
	return s.str();
}

/** LOD0 has no threshold of its own: the first target size stands in for it. */
std::vector<LodShape> TrimmedChain( std::vector<ChainLod>& chain, uint32_t firstTargetSize, size_t sourceTris, uint32_t maxLods )
{
	std::vector<uint32_t> thresholds{ firstTargetSize };
	std::vector<size_t> counts{ sourceTris };
	for( const auto& lod : chain )
	{
		thresholds.push_back( lod.shape.threshold );
		counts.push_back( lod.triangles );
	}
	std::vector<LodShape> result;
	for( size_t const k : TrimLodChain( thresholds, counts, maxLods ) )
	{
		if( k > 0 )
		{
			result.push_back( std::move( chain[k - 1].shape ) );
		}
	}
	return result;
}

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
			const bool tie = std::abs( gap - minGap ) <= TRIM_TIE_TOLERANCE;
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
	ReadUvSets( mesh, bufferManager, out );
	if( !out.normals.empty() )
	{
		ReadTangentSets( mesh, bufferManager, out );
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

	ReadTriangles( mesh, bufferManager, out );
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
	InputCache inputs( src, timings );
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

		// The shape alone at the maximum pixel error (at least 10% smaller than the LOD before it), then the cuts on top
		const Input& plain = inputs.For( 0 );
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
		float error = MeasureTimed( src, chosen.cut.Mesh(), px, timings );
		// Seams only get what is left once the LOD is as good as it is without them, in as many triangles
		const float limit = std::max( options.maxPixelError, error * KEPT_SEAM_ERROR_RATIO );
		std::ostringstream seamErrors;
		seamErrors << " 0%:" << error;
		const float share = ChooseKeptSeams( src, inputs, calibrated.errorTarget, px, limit, chosen, error, timings, seamErrors );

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
		std::cerr << "LOD target " << target << " px: " << lod.seconds << " s" << StepTiming( "input", timings.input ) << StepTiming( "simplify", timings.simplify ) << StepTiming( "cut", timings.cut )
				  << StepTiming( "measure", timings.measure ) << ", " << calibrated.steps << " calibration steps, shape " << shapeTris << " tris " << shapeError << " px, ratio " << startRatio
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
	return TrimmedChain( chain, firstTargetSize, src.mesh.Tris(), options.maxLods );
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
