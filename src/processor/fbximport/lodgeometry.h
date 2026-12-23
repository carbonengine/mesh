// Copyright © 2026 CCP ehf.

#pragma once

#include "lodmeshopt.h"
#include "meshoptimizer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <thread>
#include <unordered_map>
#include <vector>

/** Geometry helpers and the LOD0 model shared by the meshoptimizer LOD method's shape step and attribute rebuild. */
namespace lod
{

constexpr uint32_t NO_INDEX = ~0u;
constexpr float HALF_FACTOR = 0.5f;

// Edge keys hold the smaller vertex in the high 32 bits
constexpr unsigned EDGE_KEY_SHIFT = 32;

inline uint64_t EdgeKey( uint32_t a, uint32_t b )
{
	return static_cast<uint64_t>( std::min( a, b ) ) << EDGE_KEY_SHIFT | std::max( a, b );
}

/** The smaller vertex of an edge key. */
inline uint32_t EdgeKeyFirst( uint64_t key )
{
	return static_cast<uint32_t>( key >> EDGE_KEY_SHIFT );
}

/** The larger vertex of an edge key. */
inline uint32_t EdgeKeySecond( uint64_t key )
{
	return static_cast<uint32_t>( key );
}

/** Runs func( i ) for i in [0, count) on all hardware threads. func must not throw. */
template <typename F>
void Parallel( size_t count, const F& func )
{
	std::atomic<size_t> next{ 0 };
	const size_t chunk = std::max<size_t>( 1, std::min<size_t>( 256, count / 200 ) );
	const unsigned threadCount = std::max( 1u, std::thread::hardware_concurrency() );
	std::vector<std::thread> threads;
	threads.reserve( threadCount );
	for( unsigned i = 0; i < threadCount; ++i )
	{
		threads.emplace_back( [&]() {
			for( size_t begin = next.fetch_add( chunk ); begin < count; begin = next.fetch_add( chunk ) )
			{
				for( size_t k = begin; k < std::min( count, begin + chunk ); ++k )
				{
					func( k );
				}
			}
		} );
	}
	for( auto& thread : threads )
	{
		thread.join();
	}
}

struct TriMesh
{
	std::vector<Vector3> pos;
	std::vector<uint32_t> idx;
	std::vector<uint32_t> area;

	[[nodiscard]] size_t Tris() const
	{
		return idx.size() / 3;
	}

	[[nodiscard]] Vector3 P( size_t t, size_t c ) const
	{
		return pos[idx[t * 3 + c]];
	}

	[[nodiscard]] Vector3 AreaNormal( size_t t ) const
	{
		return Cross( P( t, 1 ) - P( t, 0 ), P( t, 2 ) - P( t, 0 ) ) * HALF_FACTOR;
	}
};

inline Vector3 ClosestOnTri( Vector3 p, Vector3 a, Vector3 b, Vector3 c )
{
	const Vector3 ab = b - a;
	const Vector3 ac = c - a;
	const Vector3 ap = p - a;
	const float d1 = Dot( ab, ap );
	const float d2 = Dot( ac, ap );
	if( d1 <= 0 && d2 <= 0 )
	{
		return a;
	}
	const Vector3 bp = p - b;
	const float d3 = Dot( ab, bp );
	const float d4 = Dot( ac, bp );
	if( d3 >= 0 && d4 <= d3 )
	{
		return b;
	}
	const float vc = d1 * d4 - d3 * d2;
	if( vc <= 0 && d1 >= 0 && d3 <= 0 )
	{
		return a + ab * ( d1 - d3 > 0 ? d1 / ( d1 - d3 ) : 0 );
	}
	const Vector3 cp = p - c;
	const float d5 = Dot( ab, cp );
	const float d6 = Dot( ac, cp );
	if( d6 >= 0 && d5 <= d6 )
	{
		return c;
	}
	const float vb = d5 * d2 - d1 * d6;
	if( vb <= 0 && d2 >= 0 && d6 <= 0 )
	{
		return a + ac * ( d2 - d6 > 0 ? d2 / ( d2 - d6 ) : 0 );
	}
	const float va = d3 * d6 - d5 * d4;
	if( va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0 )
	{
		return b + ( c - b ) * ( ( d4 - d3 ) + ( d5 - d6 ) > 0 ? ( d4 - d3 ) / ( ( d4 - d3 ) + ( d5 - d6 ) ) : 0 );
	}
	const float s = va + vb + vc;
	if( !( s > 0 ) )
	{
		return a;
	}
	return a + ab * ( vb / s ) + ac * ( vc / s );
}

/** Bounding volume hierarchy over a mesh's triangles for closest-point queries. */
class Bvh
{
public:
	void Build( const TriMesh& mesh )
	{
		m_mesh = &mesh;
		m_nodes.clear();
		m_order.resize( mesh.Tris() );
		std::iota( m_order.begin(), m_order.end(), 0u );
		if( !m_order.empty() )
		{
			BuildNode( 0, static_cast<uint32_t>( m_order.size() ) );
		}
	}

	/** Nearest triangle that passes the filter, or NO_INDEX. best2 is the squared search radius on entry and the squared distance on exit. */
	template <typename F>
	uint32_t Nearest( Vector3 p, float& best2, const F& filter ) const
	{
		uint32_t best = NO_INDEX;
		std::array<uint32_t, STACK_SIZE> stack{};
		size_t n = 0;
		if( !m_nodes.empty() )
		{
			stack.at( n++ ) = 0;
		}
		while( n )
		{
			const Node& node = m_nodes[stack.at( --n )];
			if( BoxDist2( node, p ) >= best2 )
			{
				continue;
			}
			if( !node.right )
			{
				for( uint32_t i = node.first; i < node.first + node.count; ++i )
				{
					const uint32_t t = m_order[i];
					if( !filter( t ) )
					{
						continue;
					}
					const Vector3 d = ClosestOnTri( p, m_mesh->P( t, 0 ), m_mesh->P( t, 1 ), m_mesh->P( t, 2 ) ) - p;
					const float q = Dot( d, d );
					if( q < best2 )
					{
						best2 = q;
						best = t;
					}
				}
				continue;
			}
			uint32_t l = static_cast<uint32_t>( &node - m_nodes.data() ) + 1;
			uint32_t r = node.right;
			if( BoxDist2( m_nodes[l], p ) < BoxDist2( m_nodes[r], p ) )
			{
				std::swap( l, r );
			}
			stack.at( n++ ) = l;
			stack.at( n++ ) = r;
		}
		return best;
	}

	/** Calls visit( t ) for every triangle whose bounding box overlaps box, until visit returns false. Returns false if it was stopped. */
	template <typename F>
	[[nodiscard]] bool ForEachInBox( const CcpMath::AxisAlignedBox& box, const F& visit ) const
	{
		std::array<uint32_t, STACK_SIZE> stack{};
		size_t n = 0;
		if( !m_nodes.empty() )
		{
			stack.at( n++ ) = 0;
		}
		while( n )
		{
			const Node& node = m_nodes[stack.at( --n )];
			if( !Overlap( node.box, box ) )
			{
				continue;
			}
			if( node.right )
			{
				stack.at( n++ ) = static_cast<uint32_t>( &node - m_nodes.data() ) + 1;
				stack.at( n++ ) = node.right;
				continue;
			}
			for( uint32_t i = node.first; i < node.first + node.count; ++i )
			{
				const uint32_t t = m_order[i];
				CcpMath::AxisAlignedBox tri;
				for( size_t c = 0; c < 3; ++c )
				{
					tri.IncludePoint( m_mesh->P( t, c ) );
				}
				if( Overlap( tri, box ) && !visit( t ) )
				{
					return false;
				}
			}
		}
		return true;
	}

private:
	// Traversal stack depth; the tree is balanced, so this covers far more triangles than any mesh has
	static constexpr size_t STACK_SIZE = 128;
	// Ranges with at most this many triangles become leaves
	static constexpr uint32_t MAX_LEAF_SIZE = 4;

	struct Node
	{
		CcpMath::AxisAlignedBox box;
		uint32_t first;
		uint32_t count;
		uint32_t right;
	};

	static bool Overlap( const CcpMath::AxisAlignedBox& a, const CcpMath::AxisAlignedBox& b )
	{
		return a.m_min.x <= b.m_max.x && b.m_min.x <= a.m_max.x && a.m_min.y <= b.m_max.y && b.m_min.y <= a.m_max.y && a.m_min.z <= b.m_max.z && b.m_min.z <= a.m_max.z;
	}

	static float BoxDist2( const Node& n, Vector3 p )
	{
		const Vector3& lo = n.box.m_min;
		const Vector3& hi = n.box.m_max;
		const float x = std::max( { lo.x - p.x, 0.f, p.x - hi.x } );
		const float y = std::max( { lo.y - p.y, 0.f, p.y - hi.y } );
		const float z = std::max( { lo.z - p.z, 0.f, p.z - hi.z } );
		return x * x + y * y + z * z;
	}

	static int LongestAxis( const Vector3& d )
	{
		if( d.x >= d.y && d.x >= d.z )
		{
			return 0;
		}
		return d.y >= d.z ? 1 : 2;
	}

	static float AxisValue( const Vector3& v, int axis )
	{
		if( axis == 0 )
		{
			return v.x;
		}
		return axis == 1 ? v.y : v.z;
	}

	/** Builds the tree over m_order[b, e) in depth-first order: a node's left child directly follows it. */
	void BuildNode( uint32_t b, uint32_t e )
	{
		struct Range
		{
			uint32_t b;
			uint32_t e;
			uint32_t parent; // Node whose right child this is, or NO_INDEX
		};
		auto centre = [this]( uint32_t t ) { return m_mesh->P( t, 0 ) + m_mesh->P( t, 1 ) + m_mesh->P( t, 2 ); };
		std::vector<Range> pending{ { b, e, NO_INDEX } };
		while( !pending.empty() )
		{
			const Range range = pending.back();
			pending.pop_back();
			const auto id = static_cast<uint32_t>( m_nodes.size() );
			if( range.parent != NO_INDEX )
			{
				m_nodes[range.parent].right = id;
			}
			CcpMath::AxisAlignedBox box;
			CcpMath::AxisAlignedBox centres;
			for( uint32_t i = range.b; i < range.e; ++i )
			{
				for( size_t c = 0; c < 3; ++c )
				{
					box.IncludePoint( m_mesh->P( m_order[i], c ) );
				}
				centres.IncludePoint( centre( m_order[i] ) );
			}
			if( range.e - range.b <= MAX_LEAF_SIZE )
			{
				m_nodes.push_back( { box, range.b, range.e - range.b, 0 } );
				continue;
			}
			m_nodes.push_back( { box, range.b, 0, 0 } );
			const int axis = LongestAxis( centres.Size() );
			const uint32_t mid = ( range.b + range.e ) / 2;
			std::nth_element( m_order.begin() + range.b, m_order.begin() + mid, m_order.begin() + range.e, [&]( uint32_t p, uint32_t q ) { return AxisValue( centre( p ), axis ) < AxisValue( centre( q ), axis ); } );
			// Right is pushed first so the left subtree is built first, directly after this node
			pending.push_back( { mid, range.e, id } );
			pending.push_back( { range.b, mid, NO_INDEX } );
		}
	}

	const TriMesh* m_mesh = nullptr;
	std::vector<Node> m_nodes;
	std::vector<uint32_t> m_order;
};

struct Dsu
{
	explicit Dsu( size_t n ) :
		parent( n )
	{
		std::iota( parent.begin(), parent.end(), 0u );
	}

	uint32_t Find( uint32_t a )
	{
		while( parent[a] != a )
		{
			a = parent[a] = parent[parent[a]];
		}
		return a;
	}

	void Join( uint32_t a, uint32_t b )
	{
		parent[Find( a )] = Find( b );
	}

	std::vector<uint32_t> parent;
};

inline std::vector<uint32_t> WeldPositions( const std::vector<Vector3>& pos )
{
	std::vector<uint32_t> remap( pos.size() );
	if( !pos.empty() )
	{
		meshopt_generateVertexRemap( remap.data(), nullptr, pos.size(), pos.data(), pos.size(), sizeof( Vector3 ) );
	}
	return remap;
}

struct HalfEdge
{
	uint32_t tri;
	uint32_t corner;
};

/** Unit vector, or zero for a zero vector. */
inline Vector3 Unit( const Vector3& v )
{
	const float l = Length( v );
	return l > 0 ? v * ( 1 / l ) : Vector3( 0, 0, 0 );
}

/** Barycentric coordinates of p (on or near the triangle a, b, c); { 1, 0, 0 } for a degenerate triangle. */
std::array<float, 3> Bary( const Vector3& p, const Vector3& a, const Vector3& b, const Vector3& c );

/** LOD0 with everything the shape step needs: welded positions, connected part sizes, UV charts and chart borders. */
struct Source
{
	explicit Source( const LodSourceMesh& in );

	Source( const Source& ) = delete;
	Source& operator=( const Source& ) = delete;
	Source( Source&& ) = delete;
	Source& operator=( Source&& ) = delete;
	~Source() = default;

	TriMesh mesh;
	std::vector<Vector3> nrm;
	std::vector<std::vector<Vector2>> uv;
	std::vector<uint8_t> locked;
	Bvh bvh;
	float diameter = 0;
	std::vector<uint32_t> weld;
	// Per triangle: bounding sphere diameter of its connected part
	std::vector<float> partSize;
	// Half-edges by welded edge
	std::unordered_map<uint64_t, std::vector<HalfEdge>> edges;
	// [UV set][triangle]: chart id (a triangle index)
	std::vector<std::vector<uint32_t>> chart;
	// Per half-edge (triangle * 3 + corner, from that corner to the next): on a chart border of any UV set
	std::vector<char> border;
	// [triangle]: smooth normal region id (a triangle index): triangles joined across edges where the normals match and the area is the same.
	// Empty if LOD0 has no normals.
	std::vector<uint32_t> smooth;
};

/** @brief GenerateLodShapes on a source that is already built. */
std::vector<LodShape> GenerateLodShapes( const Source& src, const MeshOptimizerLodOptions& options, uint32_t firstTargetSize = LOD_DEFAULT_FIRST_TARGET_SIZE );

} // namespace lod
