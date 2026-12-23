// Copyright © 2026 CCP ehf.

#include "lodgeometry.h"
#include "meshoptimizer.h"

#include <cfloat>

namespace lod
{

std::array<float, 3> Bary( const Vector3& p, const Vector3& a, const Vector3& b, const Vector3& c )
{
	const Vector3 u = b - a;
	const Vector3 v = c - a;
	const Vector3 w = p - a;
	const double uu = Dot( u, u );
	const double uv = Dot( u, v );
	const double vv = Dot( v, v );
	const double wu = Dot( w, u );
	const double wv = Dot( w, v );
	const double d = uu * vv - uv * uv;
	if( !( d > 0 ) )
	{
		return { 1, 0, 0 };
	}
	const auto y = static_cast<float>( ( vv * wu - uv * wv ) / d );
	const auto z = static_cast<float>( ( uu * wv - uv * wu ) / d );
	return { 1 - y - z, y, z };
}

// Normals of two corners match (one smooth region) when their dot product is above this
constexpr float SMOOTH_NORMAL_DOT = 0.9995f;

Source::Source( const LodSourceMesh& in ) : nrm( in.normals ), uv( in.uvSets ), locked( in.locked )
{
	mesh.pos = in.positions;
	mesh.idx = in.indices;
	mesh.area = in.triangleAreas;
	mesh.area.resize( mesh.Tris(), 0 );



	bvh.Build( mesh );
	if( mesh.pos.empty() || mesh.idx.empty() )
	{
		return;
	}
	diameter = meshopt_computeSphereBounds( &mesh.pos[0].x, mesh.pos.size(), sizeof( Vector3 ), nullptr, 0 ).radius * 2;
	weld = WeldPositions( mesh.pos );

	Dsu parts( mesh.pos.size() );
	for( size_t t = 0; t < mesh.Tris(); ++t )
	{
		for( size_t c = 0; c < 2; ++c )
		{
			parts.Join( weld[mesh.idx[t * 3 + c]], weld[mesh.idx[t * 3 + c + 1]] );
		}
	}
	std::unordered_map<uint32_t, std::vector<Vector3>> points;
	for( uint32_t const i : mesh.idx )
	{
		points[parts.Find( weld[i] )].push_back( mesh.pos[i] );
	}
	std::unordered_map<uint32_t, float> size;
	for( auto& [part, list] : points )
	{
		size[part] = 2 * meshopt_computeSphereBounds( &list[0].x, list.size(), sizeof( Vector3 ), nullptr, 0 ).radius;
	}
	partSize.reserve( mesh.Tris() );
	for( size_t t = 0; t < mesh.Tris(); ++t )
	{
		partSize.push_back( size[parts.Find( weld[mesh.idx[t * 3]] )] );
	}

	for( size_t t = 0; t < mesh.Tris(); ++t )
	{
		for( uint32_t c = 0; c < 3; ++c )
		{
			const uint32_t a = weld[mesh.idx[t * 3 + c]];
			const uint32_t d = weld[mesh.idx[t * 3 + ( c + 1 ) % 3]];
			edges[EdgeKey( a, d )].push_back( { static_cast<uint32_t>( t ), c } );
		}
	}

	// UV charts: triangles joined across edges where the UVs and the area match and the chart isn't mirrored
	for( const auto& u : uv )
	{
		Dsu charts( mesh.Tris() );
		auto winding = [&]( uint32_t t ) {
			const Vector2& p = u[mesh.idx[t * 3]];
			const Vector2& q = u[mesh.idx[t * 3 + 1]];
			const Vector2& r = u[mesh.idx[t * 3 + 2]];
			return ( q.x - p.x ) * ( r.y - p.y ) - ( q.y - p.y ) * ( r.x - p.x );
		};
		auto same = [&]( uint32_t i, uint32_t j ) { return std::fabs( u[i].x - u[j].x ) < 1e-5f && std::fabs( u[i].y - u[j].y ) < 1e-5f; };
		for( auto& [key, halves] : edges )
		{
			for( size_t i = 1; i < halves.size(); ++i )
			{
				for( size_t j = 0; j < i; ++j )
				{
					const uint32_t a0 = mesh.idx[halves[i].tri * 3 + halves[i].corner];
					const uint32_t a1 = mesh.idx[halves[i].tri * 3 + ( halves[i].corner + 1 ) % 3];
					uint32_t b0 = mesh.idx[halves[j].tri * 3 + halves[j].corner];
					uint32_t b1 = mesh.idx[halves[j].tri * 3 + ( halves[j].corner + 1 ) % 3];
					if( weld[a0] != weld[b0] )
					{
						std::swap( b0, b1 );
					}
					if( !same( a0, b0 ) || !same( a1, b1 ) || mesh.area[halves[i].tri] != mesh.area[halves[j].tri] )
					{
						continue;
					}
					if( winding( halves[i].tri ) * winding( halves[j].tri ) < 0 )
					{
						continue; // mirrored charts fold here
					}
					charts.Join( halves[i].tri, halves[j].tri );
				}
			}
		}
		auto& id = chart.emplace_back( mesh.Tris() );
		for( size_t t = 0; t < id.size(); ++t )
		{
			id[t] = charts.Find( static_cast<uint32_t>( t ) );
		}
	}

	// Chart borders: half-edges where any UV set's chart changes
	border.assign( mesh.idx.size(), 0 );
	for( auto& [key, halves] : edges )
	{
		for( const auto& h : halves )
		{
			for( const auto& g : halves )
			{
				for( auto& s : chart )
				{
					if( s[h.tri] != s[g.tri] )
					{
						border[h.tri * 3 + h.corner] = 1;
					}
				}
			}
		}
	}

	// Smooth normal regions: triangles joined across edges where the normals match at both ends and the area is the same
	if( nrm.size() == mesh.pos.size() )
	{
		Dsu regions( mesh.Tris() );
		for( auto& [key, halves] : edges )
		{
			for( size_t i = 1; i < halves.size(); ++i )
			{
				for( size_t j = 0; j < i; ++j )
				{
					const uint32_t a0 = mesh.idx[halves[i].tri * 3 + halves[i].corner];
					const uint32_t a1 = mesh.idx[halves[i].tri * 3 + ( halves[i].corner + 1 ) % 3];
					uint32_t b0 = mesh.idx[halves[j].tri * 3 + halves[j].corner];
					uint32_t b1 = mesh.idx[halves[j].tri * 3 + ( halves[j].corner + 1 ) % 3];
					if( weld[a0] != weld[b0] )
					{
						std::swap( b0, b1 );
					}
					if( Dot( nrm[a0], nrm[b0] ) > SMOOTH_NORMAL_DOT && Dot( nrm[a1], nrm[b1] ) > SMOOTH_NORMAL_DOT && mesh.area[halves[i].tri] == mesh.area[halves[j].tri] )
					{
						regions.Join( halves[i].tri, halves[j].tri );
					}
				}
			}
		}
		smooth.resize( mesh.Tris() );
		for( size_t t = 0; t < smooth.size(); ++t )
		{
			smooth[t] = regions.Find( static_cast<uint32_t>( t ) );
		}
	}
}

} // namespace lod
