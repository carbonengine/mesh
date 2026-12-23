// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"
#include "lodmeshopt.h"
#include "lodrebuild.h"
#include "lodsimplygon.h"
#include "options.h"
#include "cmf/bufferstreams.h"
#include "cmf/declutils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <map>
#include <string>
#include <utility>
#include <tuple>
#include <vector>

namespace
{

struct GridVertex
{
	Vector3 position;
	Vector3 normal;
	Vector2 uv;
	Vector4 color;
	Vector4 extra;
};

constexpr Vector4 RED( 1, 0, 0, 1 );
constexpr Vector4 BLUE( 0, 0, 1, 1 );

// The grid: 2 halves of 2 x 2 quads, 16 triangles
constexpr uint32_t GRID_TRIANGLES = 16;
constexpr uint32_t GRID_ELEMENTS = 5;

std::vector<GridVertex> GridVertices( bool twoAreas )
{
	std::vector<GridVertex> vertices;
	for( int half = 0; half < 2; ++half )
	{
		for( int y = 0; y <= 2; ++y )
		{
			for( int x = 0; x <= 2; ++x )
			{
				const auto px = static_cast<float>( half * 2 + x );
				const float u = px / 4 + ( !twoAreas && half ? 10.f : 0.f );
				const Vector4 color = twoAreas && half ? BLUE : RED;
				vertices.push_back( { Vector3( px, static_cast<float>( y ), 0 ), Vector3( 0, 0, 1 ), Vector2( u, static_cast<float>( y ) / 2 ), color, Vector4( 0, static_cast<float>( half ), 0, 1 ) } );
			}
		}
	}
	return vertices;
}

/** Triangles of each area (with one area, all are in the first). */
std::array<std::vector<uint32_t>, 2> GridIndices( bool twoAreas )
{
	std::array<std::vector<uint32_t>, 2> indices;
	for( uint32_t half = 0; half < 2; ++half )
	{
		const uint32_t first = half * 9;
		auto& list = indices.at( twoAreas ? half : 0 );
		for( uint32_t y = 0; y < 2; ++y )
		{
			for( uint32_t x = 0; x < 2; ++x )
			{
				const uint32_t a = first + y * 3 + x;
				list.insert( list.end(), { a, a + 1, a + 4, a, a + 4, a + 3 } );
			}
		}
	}
	return indices;
}

/** A flat grid of quads in z = 0, 4 x 2 quads of size 1, split at x = 2: the left half is area 0 (red), the right half area 1 (blue) if twoAreas, else
 *  one area with UV chart A on the left and chart B (u + 10) on the right. Vertices at x = 2 are duplicated for each half. */
struct GridMesh
{
	explicit GridMesh( bool twoAreas ) :
		buffers( allocator )
	{
		const std::vector<GridVertex> vertices = GridVertices( twoAreas );
		const std::array<std::vector<uint32_t>, 2> indices = GridIndices( twoAreas );
		std::vector<uint32_t> all = indices[0];
		all.insert( all.end(), indices[1].begin(), indices[1].end() );

		const uint32_t stride = sizeof( GridVertex );
		mesh.name = allocator.AllocateString( "grid" );
		mesh.decl = allocator.AllocateSpan<cmf::VertexElement>( GRID_ELEMENTS );
		mesh.decl[0] = { cmf::Usage::Position, 0, cmf::ElementType::Float32, 3, static_cast<uint32_t>( offsetof( GridVertex, position ) ) };
		mesh.decl[1] = { cmf::Usage::Normal, 0, cmf::ElementType::Float32, 3, static_cast<uint32_t>( offsetof( GridVertex, normal ) ) };
		mesh.decl[2] = { cmf::Usage::TexCoord, 0, cmf::ElementType::Float32, 2, static_cast<uint32_t>( offsetof( GridVertex, uv ) ) };
		mesh.decl[3] = { cmf::Usage::Color, 0, cmf::ElementType::Float32, 4, static_cast<uint32_t>( offsetof( GridVertex, color ) ) };
		mesh.decl[4] = { cmf::Usage::Color, 1, cmf::ElementType::Float32, 4, static_cast<uint32_t>( offsetof( GridVertex, extra ) ) };
		const uint32_t areaCount = twoAreas ? 2 : 1;
		mesh.lods = allocator.AllocateSpan<cmf::MeshLod>( 1 );
		mesh.lods[0].vb = buffers.AllocateBuffer( vertices.data(), static_cast<uint32_t>( vertices.size() * stride ), stride );
		mesh.lods[0].ib = buffers.AllocateBuffer( all.data(), static_cast<uint32_t>( all.size() * sizeof( uint32_t ) ), sizeof( uint32_t ) );
		mesh.lods[0].areas = allocator.AllocateSpan<cmf::LodMeshArea>( areaCount );
		mesh.lods[0].areas[0] = { 0, static_cast<uint32_t>( indices[0].size() / 3 ) };
		if( twoAreas )
		{
			mesh.lods[0].areas[1] = { static_cast<uint32_t>( indices[0].size() / 3 ), static_cast<uint32_t>( indices[1].size() / 3 ) };
		}
		mesh.areas = allocator.AllocateSpan<cmf::MeshArea>( areaCount );
	}

	cmf::MemoryAllocator allocator;
	cmf::BufferManager buffers;
	cmf::Mesh mesh;
};

/** LOD0 itself as a LOD shape, uncut: positions welded, each triangle naming its own charts. */
LodShape IdentityShape( const LodSourceMesh& source, uint32_t threshold )
{
	LodShape shape;
	shape.threshold = threshold;
	shape.targetSize = threshold;
	std::map<std::tuple<float, float, float>, uint32_t> weld;
	for( const uint32_t i : source.indices )
	{
		const Vector3& p = source.positions[i];
		auto [it, fresh] = weld.emplace( std::make_tuple( p.x, p.y, p.z ), static_cast<uint32_t>( shape.positions.size() ) );
		if( fresh )
		{
			shape.positions.push_back( p );
		}
		shape.indices.push_back( it->second );
	}
	shape.triangleAreas = source.triangleAreas;
	shape.cutPositions = shape.positions;
	shape.cutIndices = shape.indices;
	shape.cutTriangleAreas = shape.triangleAreas;
	const size_t tris = shape.indices.size() / 3;
	for( uint32_t t = 0; t < static_cast<uint32_t>( tris ); ++t )
	{
		shape.cutShapeTriangle.push_back( t );
		for( size_t s = 0; s < source.uvSets.size(); ++s )
		{
			shape.cutCharts.push_back( t );
		}
	}
	return shape;
}

bool Same( const Vector3& a, const Vector3& b, float tolerance = 1e-5f )
{
	return std::fabs( a.x - b.x ) <= tolerance && std::fabs( a.y - b.y ) <= tolerance && std::fabs( a.z - b.z ) <= tolerance;
}

/** A roof: two slopes at 45 degrees meeting at a ridge along z, each slope 10 rows of 0.1 across. Ridge vertices have the mean normal of both slopes,
 *  every other vertex its slope's normal: one smooth region whose normal turns 45 degrees within 0.1 of the ridge. */
LodSourceMesh Roof()
{
	LodSourceMesh roof;
	const float s = std::sqrt( 0.5f );
	const int rows = 10;
	auto add = [&]( const Vector3& p, const Vector3& n ) {
		roof.positions.push_back( p );
		roof.normals.push_back( n );
		return static_cast<uint32_t>( roof.positions.size() - 1 );
	};
	const uint32_t ridge0 = add( Vector3( 0, s, 0 ), Vector3( 0, 1, 0 ) );
	const uint32_t ridge1 = add( Vector3( 0, s, 1 ), Vector3( 0, 1, 0 ) );
	for( int side = 0; side < 2; ++side )
	{
		const float dir = side ? 1.f : -1.f;
		const Vector3 normal( dir * s, s, 0 );
		uint32_t prev0 = ridge0;
		uint32_t prev1 = ridge1;
		for( int r = 1; r <= rows; ++r )
		{
			const float d = static_cast<float>( r ) / static_cast<float>( rows ) * s;
			const uint32_t a = add( Vector3( dir * d, s - d, 0 ), normal );
			const uint32_t b = add( Vector3( dir * d, s - d, 1 ), normal );
			if( side )
			{
				roof.indices.insert( roof.indices.end(), { prev0, prev1, b, prev0, b, a } );
			}
			else
			{
				roof.indices.insert( roof.indices.end(), { prev0, a, b, prev0, b, prev1 } );
			}
			prev0 = a;
			prev1 = b;
		}
	}
	roof.triangleAreas.assign( roof.indices.size() / 3, 0 );
	return roof;
}

// The roof's 6 corners as 4 triangles
constexpr std::array<uint32_t, 12> ROOF_TRIANGLES{ 0, 2, 3, 0, 3, 1, 0, 1, 5, 0, 5, 4 };
// Roof vertices above this are on the ridge
constexpr float RIDGE_MIN_Y = 0.5f;

/** The roof simplified to its 6 corners (4 triangles), uncut. */
LodShape RoofShape( uint32_t threshold )
{
	const float s = std::sqrt( 0.5f );
	LodShape shape;
	shape.threshold = threshold;
	shape.targetSize = threshold;
	shape.positions = { Vector3( 0, s, 0 ), Vector3( 0, s, 1 ), Vector3( -s, 0, 0 ), Vector3( -s, 0, 1 ), Vector3( s, 0, 0 ), Vector3( s, 0, 1 ) };
	shape.indices.assign( ROOF_TRIANGLES.begin(), ROOF_TRIANGLES.end() );
	shape.triangleAreas.assign( 4, 0 );
	shape.cutPositions = shape.positions;
	shape.cutIndices = shape.indices;
	shape.cutTriangleAreas = shape.triangleAreas;
	shape.cutShapeTriangle = { 0, 1, 2, 3 };
	return shape;
}

} // namespace

TEST( LodRebuild, ExtractReadsAreasInTriangles )
{
	const GridMesh grid( true );
	const auto source = ExtractLodSource( grid.mesh, grid.buffers );
	ASSERT_EQ( source.triangleAreas.size(), GRID_TRIANGLES );
	for( size_t t = 0; t < GRID_TRIANGLES; ++t )
	{
		EXPECT_EQ( source.triangleAreas[t], t < 8 ? 0u : 1u ) << "triangle " << t;
	}
	EXPECT_EQ( source.uvUsageIndices, std::vector<uint8_t>{ 0 } );
}

TEST( LodRebuild, UvsComeFromEachTrianglesChart ) // NOLINT(readability-function-cognitive-complexity): gtest assertion macros expand into branches
{
	const GridMesh grid( false );
	const auto source = ExtractLodSource( grid.mesh, grid.buffers );
	for( const auto& [insets, iterations] : { std::make_pair( false, 0u ), std::make_pair( true, 0u ), std::make_pair( true, 20u ) } )
	{
		MeshOptimizerRebuildOptions options;
		options.uvInsets = insets;
		options.uvRefitIterations = iterations;
		const auto lod = RebuildLodAttributes( source, IdentityShape( source, 64 ), options );
		SCOPED_TRACE( std::to_string( insets ) + " " + std::to_string( iterations ) );
		// Insets look UVs up 0.01 px inside the triangles
		const float tolerance = insets ? 1e-3f : 1e-5f;
		// The seam vertices stay split by chart, nothing else is
		EXPECT_EQ( lod.positions.size(), source.positions.size() );
		ASSERT_EQ( lod.uvSets.size(), 1u );
		for( size_t t = 0; t < lod.indices.size() / 3; ++t )
		{
			// All corners of a triangle on one chart, each with LOD0's UV there
			const bool right = lod.uvSets[0][lod.indices[t * 3]].x >= 5;
			for( size_t c = 0; c < 3; ++c )
			{
				const uint32_t v = lod.indices[t * 3 + c];
				const Vector3& p = lod.positions[v];
				EXPECT_EQ( lod.uvSets[0][v].x >= 5, right );
				EXPECT_NEAR( lod.uvSets[0][v].x, p.x / 4 + ( right ? 10.f : 0.f ), tolerance );
				EXPECT_NEAR( lod.uvSets[0][v].y, p.y / 2, tolerance );
			}
		}
	}
}

TEST( LodRebuild, ColorsStayInTheirAreaAndDeclarationIsKept ) // NOLINT(readability-function-cognitive-complexity): gtest assertion macros expand into branches
{
	GridMesh grid( true );
	const auto source = ExtractLodSource( grid.mesh, grid.buffers );
	const auto lod = RebuildLodAttributes( source, IdentityShape( source, 64 ), MeshOptimizerRebuildOptions() );
	const cmf::MeshLod written = WriteMeshLod( grid.mesh, lod, 64, grid.allocator, grid.buffers );
	EXPECT_EQ( written.threshold, 64u );
	EXPECT_EQ( written.vb.stride, grid.mesh.lods[0].vb.stride );
	EXPECT_EQ( written.ib.stride, sizeof( uint32_t ) );
	ASSERT_EQ( written.areas.size(), 2u );
	EXPECT_EQ( written.areas[0].firstElement, 0u );
	EXPECT_EQ( written.areas[0].elementCount, 8u );
	EXPECT_EQ( written.areas[1].firstElement, 8u );
	EXPECT_EQ( written.areas[1].elementCount, 8u );

	const cmf::ConstBufferElementStream<Vector3> positions( grid.mesh.decl[0], written.vb, grid.buffers );
	const cmf::ConstBufferElementStream<Vector4> colors( grid.mesh.decl[3], written.vb, grid.buffers );
	const cmf::ConstBufferElementStream<Vector4> extra( grid.mesh.decl[4], written.vb, grid.buffers );
	const cmf::ConstIndexBufferStream indices( written.ib, grid.buffers );
	ASSERT_EQ( indices.size(), 48u );
	for( uint32_t i = 0; i < indices.size(); ++i )
	{
		const uint32_t area = i / 3 < 8 ? 0 : 1;
		const Vector4 color = colors[indices[i]];
		const Vector4 expected = area ? BLUE : RED;
		EXPECT_EQ( color.x, expected.x ) << "index " << i;
		EXPECT_EQ( color.z, expected.z ) << "index " << i;
		EXPECT_EQ( extra[indices[i]].y, float( area ) ) << "index " << i;
		EXPECT_TRUE( Same( positions[indices[i]], lod.positions[indices[i]] ) );
	}
}

TEST( LodRebuild, LockedChannelOnlyOnLockedPositions )
{
	GridMesh grid( false );
	// Use the extra channel as the lock channel: lock the vertex at ( 1, 1 ) only
	grid.mesh.decl[4].usageIndex = LOCKED_VERTEX_USAGE_INDEX;
	auto* data = static_cast<GridVertex*>( grid.buffers.GetData( grid.mesh.lods[0].vb ) );
	const uint32_t count = cmf::GetStreamElementCount( grid.mesh.lods[0].vb );
	for( uint32_t v = 0; v < count; ++v )
	{
		data[v].extra = Vector4( data[v].position.x == 1 && data[v].position.y == 1 ? 1.f : 0.f, 0, 0, 1 );
	}
	const auto source = ExtractLodSource( grid.mesh, grid.buffers );
	const auto lod = RebuildLodAttributes( source, IdentityShape( source, 64 ), MeshOptimizerRebuildOptions() );
	const cmf::MeshLod written = WriteMeshLod( grid.mesh, lod, 64, grid.allocator, grid.buffers );
	const cmf::ConstBufferElementStream<Vector4> lock( grid.mesh.decl[4], written.vb, grid.buffers );
	for( uint32_t v = 0; v < lock.size(); ++v )
	{
		EXPECT_EQ( lock[v].x > 0, Same( lod.positions[v], Vector3( 1, 1, 0 ), 0 ) ) << "vertex " << v;
	}
}

TEST( LodRebuild, CornerNormalsSplitWhereTheFaceTurns ) // NOLINT(readability-function-cognitive-complexity): gtest assertion macros expand into branches
{
	const LodSourceMesh roof = Roof();
	const LodShape shape = RoofShape( 4 );
	MeshOptimizerRebuildOptions options;
	options.limitNormalSplits = false;

	// The ridge corners take their own slope's normal: the 2 ridge vertices split into 4
	const auto split = RebuildLodAttributes( roof, shape, options );
	EXPECT_EQ( split.positions.size(), 8u );
	EXPECT_EQ( split.unsplitVertices, 6u );
	for( size_t t = 0; t < split.indices.size() / 3; ++t )
	{
		const Vector3 a = split.positions[split.indices[t * 3]];
		const Vector3 face = Normalize( Cross( split.positions[split.indices[t * 3 + 1]] - a, split.positions[split.indices[t * 3 + 2]] - a ) );
		for( size_t c = 0; c < 3; ++c )
		{
			EXPECT_TRUE( Same( split.normals[split.indices[t * 3 + c]], face, 1e-3f ) ) << "triangle " << t << " corner " << c;
		}
	}

	// Without the fix, and with the allowance at this small size, the ridge keeps the shared normal
	options.cornerNormals = false;
	const auto shared = RebuildLodAttributes( roof, shape, options );
	options.cornerNormals = true;
	options.limitNormalSplits = true;
	const auto capped = RebuildLodAttributes( roof, shape, options );
	for( const auto* lod : { &shared, &capped } )
	{
		EXPECT_EQ( lod->positions.size(), 6u );
		for( size_t v = 0; v < lod->positions.size(); ++v )
		{
			if( lod->positions[v].y > RIDGE_MIN_Y )
			{
				// The inset lookup may land a hair down one slope
				EXPECT_GT( Dot( lod->normals[v], Vector3( 0, 1, 0 ) ), 0.998f ) << "vertex " << v;
			}
		}
	}
	EXPECT_EQ( capped.splitBudget, 0u );

	// A larger split angle than the turn: no split
	options.limitNormalSplits = false;
	constexpr float largerThanTheTurn = 50;
	options.normalSplitAngle = largerThanTheTurn;
	EXPECT_EQ( RebuildLodAttributes( roof, shape, options ).positions.size(), 6u );
}

TEST( LodRebuild, GeneratedLodsKeepDeclarationAndAreas )
{
	// The full method on a small mesh: every LOD writes with LOD0's declaration
	GridMesh grid( true );
	cmf::Mesh& mesh = grid.mesh;
	const MeshOptimizerLodOptions options;
	MeshOptimizerGenerateLods( mesh, options, grid.allocator, grid.buffers );
	for( size_t l = 1; l < mesh.lods.size(); ++l )
	{
		EXPECT_EQ( mesh.lods[l].vb.stride, mesh.lods[0].vb.stride );
		EXPECT_LT( mesh.lods[l].threshold, l == 1 ? cmf::MeshLod::MAX_THRESHOLD : mesh.lods[l - 1].threshold );
		ASSERT_EQ( mesh.lods[l].areas.size(), 2u );
	}
}

TEST( LodRebuild, OptionsJson )
{
	const auto json = nlohmann::json::parse( R"({ "method": "MeshOptimizer", "meshOptimizer": { "rebuild": { "uvInsets": false, "uvRefitIterations": 5,
		"cornerNormals": false, "normalReach": 1.5, "normalSplitAngle": 30, "limitNormalSplits": false, "splitAllowance": 25,
		"allowanceFullSize": 320, "allowanceZeroSize": 40 } } })" );
	const LodOptions options = json;
	const MeshOptimizerRebuildOptions& r = options.meshOptimizer.rebuild;
	EXPECT_FALSE( r.uvInsets );
	EXPECT_EQ( r.uvRefitIterations, 5u );
	EXPECT_FALSE( r.cornerNormals );
	EXPECT_FLOAT_EQ( r.normalReach, 1.5f );
	EXPECT_FLOAT_EQ( r.normalSplitAngle, 30.f );
	EXPECT_FALSE( r.limitNormalSplits );
	EXPECT_FLOAT_EQ( r.splitAllowance, 25.f );
	EXPECT_FLOAT_EQ( r.allowanceFullSize, 320.f );
	EXPECT_FLOAT_EQ( r.allowanceZeroSize, 40.f );
	EXPECT_NO_THROW( ValidateLodOptions( options ) );
	const LodOptions back = nlohmann::json( options );
	EXPECT_EQ( back.meshOptimizer.rebuild.uvRefitIterations, 5u );
	EXPECT_FLOAT_EQ( back.meshOptimizer.rebuild.allowanceZeroSize, 40.f );

	// Defaults are the seamkeep values
	const LodOptions defaults = nlohmann::json::parse( R"({ "method": "MeshOptimizer", "meshOptimizer": { "rebuild": {} } })" );
	const MeshOptimizerRebuildOptions& d = defaults.meshOptimizer.rebuild;
	EXPECT_TRUE( d.uvInsets );
	EXPECT_EQ( d.uvRefitIterations, 20u );
	EXPECT_TRUE( d.cornerNormals );
	EXPECT_FLOAT_EQ( d.normalReach, 0.5f );
	EXPECT_FLOAT_EQ( d.normalSplitAngle, 15.f );
	EXPECT_TRUE( d.limitNormalSplits );
	EXPECT_FLOAT_EQ( d.splitAllowance, 10.f );
	EXPECT_FLOAT_EQ( d.allowanceFullSize, 160.f );
	EXPECT_FLOAT_EQ( d.allowanceZeroSize, 20.f );

	auto rejects = [&]( auto change ) {
		LodOptions bad = defaults;
		change( bad.meshOptimizer.rebuild );
		EXPECT_THROW( ValidateLodOptions( bad ), std::runtime_error );
	};
	rejects( []( MeshOptimizerRebuildOptions& o ) { o.normalReach = -1; } );
	constexpr float overHalfATurn = 200;
	constexpr float negativeShare = -5;
	constexpr float belowZeroSize = 10;
	rejects( []( MeshOptimizerRebuildOptions& o ) { o.normalSplitAngle = overHalfATurn; } );
	rejects( []( MeshOptimizerRebuildOptions& o ) { o.splitAllowance = negativeShare; } );
	rejects( []( MeshOptimizerRebuildOptions& o ) { o.allowanceZeroSize = 0; } );
	rejects( []( MeshOptimizerRebuildOptions& o ) { o.allowanceFullSize = belowZeroSize; } );
}
