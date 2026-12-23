// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"
#include "lodmeshopt.h"
#include "lodsimplygon.h"
#include "options.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace
{

constexpr float PI = 3.14159265f;
constexpr uint32_t FIRST_TARGET = 256;
// Smallest target size of the chain
constexpr uint32_t MIN_TARGET = 20;
// A coarse sphere, for tests that only check validation and extraction
constexpr uint32_t SMALL_SEGMENTS = 8;
constexpr uint32_t SMALL_RINGS = 4;

struct SphereVertex
{
	Vector3 position;
	Vector3 normal;
	Vector2 uv;
	Vector4 lock;
};

/** A unit UV sphere with one UV chart (a seam where u wraps), stored as a cmf::Mesh with LOD0. */
struct SphereMesh
{
	explicit SphereMesh( uint32_t segments = 32, uint32_t rings = 16, bool lockUpperHalf = false ) :
		buffers( allocator )
	{
		std::vector<SphereVertex> vertices;
		for( uint32_t r = 0; r <= rings; ++r )
		{
			const float theta = PI * static_cast<float>( r ) / static_cast<float>( rings );
			for( uint32_t s = 0; s <= segments; ++s )
			{
				const float phi = 2 * PI * static_cast<float>( s ) / static_cast<float>( segments );
				const Vector3 p( std::sin( theta ) * std::cos( phi ), std::cos( theta ), std::sin( theta ) * std::sin( phi ) );
				const float locked = lockUpperHalf && p.y > 0.01f ? 1.f : 0.f;
				vertices.push_back( { p, p, Vector2( static_cast<float>( s ) / static_cast<float>( segments ), static_cast<float>( r ) / static_cast<float>( rings ) ), Vector4( locked, 0, 0, 1 ) } );
			}
		}
		std::vector<uint32_t> indices;
		for( uint32_t r = 0; r < rings; ++r )
		{
			for( uint32_t s = 0; s < segments; ++s )
			{
				const uint32_t a = r * ( segments + 1 ) + s;
				const uint32_t b = a + segments + 1;
				if( r != 0 )
				{
					indices.insert( indices.end(), { a, a + 1, b } );
				}
				if( r + 1 != rings )
				{
					indices.insert( indices.end(), { a + 1, b + 1, b } );
				}
			}
		}
		triangles = indices.size() / 3;

		const uint32_t stride = sizeof( SphereVertex );
		mesh.name = allocator.AllocateString( "sphere" );
		mesh.decl = allocator.AllocateSpan<cmf::VertexElement>( lockUpperHalf ? 4 : 3 );
		mesh.decl[0] = { cmf::Usage::Position, 0, cmf::ElementType::Float32, 3, static_cast<uint32_t>( offsetof( SphereVertex, position ) ) };
		mesh.decl[1] = { cmf::Usage::Normal, 0, cmf::ElementType::Float32, 3, static_cast<uint32_t>( offsetof( SphereVertex, normal ) ) };
		mesh.decl[2] = { cmf::Usage::TexCoord, 0, cmf::ElementType::Float32, 2, static_cast<uint32_t>( offsetof( SphereVertex, uv ) ) };
		if( lockUpperHalf )
		{
			mesh.decl[3] = { cmf::Usage::Color, LOCKED_VERTEX_USAGE_INDEX, cmf::ElementType::Float32, 4, static_cast<uint32_t>( offsetof( SphereVertex, lock ) ) };
		}
		mesh.lods = allocator.AllocateSpan<cmf::MeshLod>( 1 );
		mesh.lods[0].vb = buffers.AllocateBuffer( vertices.data(), static_cast<uint32_t>( vertices.size() * stride ), stride );
		mesh.lods[0].ib = buffers.AllocateBuffer( indices.data(), static_cast<uint32_t>( indices.size() * sizeof( uint32_t ) ), sizeof( uint32_t ) );
		mesh.lods[0].areas = allocator.AllocateSpan<cmf::LodMeshArea>( 1 );
		mesh.lods[0].areas[0] = { 0, static_cast<uint32_t>( indices.size() ) };
		mesh.areas = allocator.AllocateSpan<cmf::MeshArea>( 1 );
	}

	cmf::MemoryAllocator allocator;
	cmf::BufferManager buffers;
	cmf::Mesh mesh;
	size_t triangles = 0;
};

MeshOptimizerLodOptions ChainOptions( uint32_t maxLods = 10 )
{
	MeshOptimizerLodOptions options;
	options.maxLods = maxLods;
	return options;
}

/** The chain on the default sphere, computed once for the tests that only read it. */
const std::vector<LodShape>& SphereChain()
{
	static const std::vector<LodShape> chain = [] {
		const SphereMesh sphere;
		return GenerateLodShapes( ExtractLodSource( sphere.mesh, sphere.buffers ), ChainOptions(), FIRST_TARGET );
	}();
	return chain;
}

} // namespace

TEST( LodMeshOptimizer, ThresholdIsWhereErrorReachesMaximum )
{
	EXPECT_EQ( LodThresholdForError( 512, 2.f, 1.f ), 256u );
	EXPECT_EQ( LodThresholdForError( 100, 3.f, 1.f ), 33u );
	EXPECT_EQ( LodThresholdForError( 100, 3.f, 1.5f ), 50u );
	// Never above the target size, never 0
	EXPECT_EQ( LodThresholdForError( 512, 0.5f, 1.f ), 512u );
	EXPECT_EQ( LodThresholdForError( 512, 0.f, 1.f ), 512u );
	EXPECT_EQ( LodThresholdForError( 20, 1000.f, 1.f ), 1u );
}

TEST( LodMeshOptimizer, TrimKeepsSwitchSizesEvenlySpread )
{
	const std::vector<uint32_t> thresholds = { 2048, 1024, 900, 512, 256, 20 };
	const std::vector<size_t> counts = { 1000, 800, 700, 500, 300, 100 };
	EXPECT_EQ( TrimLodChain( thresholds, counts, 10 ), ( std::vector<size_t>{ 0, 1, 2, 3, 4, 5 } ) );
	// 900 sits between 1024 and 512: dropping it leaves the smallest gap
	EXPECT_EQ( TrimLodChain( thresholds, counts, 5 ), ( std::vector<size_t>{ 0, 1, 3, 4, 5 } ) );
	// 1024 and 512 both leave a 4x gap; 1024 drops fewer triangles from the LOD before it
	EXPECT_EQ( TrimLodChain( thresholds, counts, 4 ), ( std::vector<size_t>{ 0, 3, 4, 5 } ) );
	EXPECT_EQ( TrimLodChain( thresholds, counts, 3 ), ( std::vector<size_t>{ 0, 4, 5 } ) );
	EXPECT_EQ( TrimLodChain( thresholds, counts, 2 ), ( std::vector<size_t>{ 0, 5 } ) );
	EXPECT_EQ( TrimLodChain( thresholds, counts, 1 ), ( std::vector<size_t>{ 0 } ) );
	EXPECT_EQ( TrimLodChain( thresholds, counts, 0 ), ( std::vector<size_t>{ 0 } ) );
}

TEST( LodMeshOptimizer, TrimNeverRemovesLodZeroOrLast )
{
	const std::vector<size_t> counts = { 1000, 500, 200, 100 };
	// LOD1's switch size is next to LOD0's reference size, so LOD1 goes, not LOD0
	EXPECT_EQ( TrimLodChain( { 2048, 2047, 100, 20 }, counts, 3 ), ( std::vector<size_t>{ 0, 2, 3 } ) );
	// LOD2's switch size is next to the last one's, so LOD2 goes, not the last
	EXPECT_EQ( TrimLodChain( { 2048, 100, 21, 20 }, counts, 3 ), ( std::vector<size_t>{ 0, 1, 3 } ) );
}

TEST( LodMeshOptimizer, TrimTieRemovesSmallestReduction )
{
	// Removing LOD1 or LOD2 both leave a 4x gap
	const std::vector<uint32_t> thresholds = { 2048, 1024, 512, 256 };
	EXPECT_EQ( TrimLodChain( thresholds, { 1000, 900, 400, 100 }, 3 ), ( std::vector<size_t>{ 0, 2, 3 } ) );
	EXPECT_EQ( TrimLodChain( thresholds, { 1000, 400, 350, 100 }, 3 ), ( std::vector<size_t>{ 0, 1, 3 } ) );
}

TEST( LodMeshOptimizer, RejectsSkinnedMeshes )
{
	SphereMesh sphere( SMALL_SEGMENTS, SMALL_RINGS );
	EXPECT_NO_THROW( ValidateMeshOptimizerLodSource( sphere.mesh ) );
	// A skeleton without bone bindings or bone elements is rigid
	sphere.mesh.skeleton = 0;
	EXPECT_NO_THROW( ValidateMeshOptimizerLodSource( sphere.mesh ) );
	sphere.mesh.boneBindings = sphere.allocator.AllocateSpan<cmf::BoneBinding>( 1 );
	EXPECT_THROW( ValidateMeshOptimizerLodSource( sphere.mesh ), std::runtime_error );
	EXPECT_THROW( ExtractLodSource( sphere.mesh, sphere.buffers ), std::runtime_error );

	SphereMesh weighted( SMALL_SEGMENTS, SMALL_RINGS );
	weighted.mesh.decl[2].usage = cmf::Usage::BoneWeights;
	EXPECT_THROW( ValidateMeshOptimizerLodSource( weighted.mesh ), std::runtime_error );
}

TEST( LodMeshOptimizer, RejectsMorphTargets )
{
	SphereMesh sphere( SMALL_SEGMENTS, SMALL_RINGS );
	sphere.mesh.morphTargets.targets = sphere.allocator.AllocateSpan<cmf::MorphTarget>( 1 );
	EXPECT_THROW( ValidateMeshOptimizerLodSource( sphere.mesh ), std::runtime_error );
	EXPECT_THROW( ExtractLodSource( sphere.mesh, sphere.buffers ), std::runtime_error );
}

TEST( LodMeshOptimizer, ExtractsLodZero )
{
	const SphereMesh sphere( SMALL_SEGMENTS, SMALL_RINGS, true );
	const auto source = ExtractLodSource( sphere.mesh, sphere.buffers );
	EXPECT_EQ( source.positions.size(), ( SMALL_SEGMENTS + 1 ) * ( SMALL_RINGS + 1 ) );
	EXPECT_EQ( source.normals.size(), source.positions.size() );
	ASSERT_EQ( source.uvSets.size(), 1u );
	EXPECT_EQ( source.indices.size(), sphere.triangles * 3 );
	EXPECT_EQ( source.triangleAreas.size(), sphere.triangles );
	ASSERT_EQ( source.locked.size(), source.positions.size() );
	EXPECT_EQ( source.locked[0], 1 );
	EXPECT_EQ( source.locked.back(), 0 );
}

TEST( LodMeshOptimizer, ChainThresholdsFollowMeasuredError ) // NOLINT(readability-function-cognitive-complexity): gtest assertion macros expand into branches
{
	const SphereMesh sphere;
	const auto source = ExtractLodSource( sphere.mesh, sphere.buffers );
	const auto& chain = SphereChain();
	const float maxPixelError = ChainOptions().maxPixelError;
	ASSERT_GE( chain.size(), 2u );
	uint32_t target = FIRST_TARGET;
	for( size_t i = 0; i < chain.size(); ++i )
	{
		const LodShape& lod = chain[i];
		SCOPED_TRACE( "LOD" + std::to_string( i + 1 ) );
		EXPECT_EQ( lod.targetSize, target );
		EXPECT_LE( lod.threshold, lod.targetSize );
		EXPECT_EQ( lod.threshold, LodThresholdForError( lod.targetSize, lod.surfaceError, maxPixelError ) );
		// Measured again at the threshold, the error is about the maximum (sampling density follows the screen size, hence the tolerance)
		const float atThreshold = MeasureLodSurfaceError( source, lod.cutPositions, lod.cutIndices, static_cast<float>( lod.threshold ) );
		EXPECT_LE( atThreshold, maxPixelError * 1.15f );
		if( lod.threshold < lod.targetSize )
		{
			EXPECT_GE( atThreshold, maxPixelError * 0.85f );
		}
		// The cuts lie inside the shape, so the cut LOD has the shape's error
		const float shapeError = MeasureLodSurfaceError( source, lod.positions, lod.indices, static_cast<float>( lod.targetSize ) );
		EXPECT_NEAR( shapeError, lod.surfaceError, lod.surfaceError * 0.1f + 0.02f );
		target = std::max( MIN_TARGET, lod.threshold / 2 );
	}
	EXPECT_TRUE( chain.back().threshold <= MIN_TARGET || chain.back().cutIndices.size() <= 3 * 10 );
}

TEST( LodMeshOptimizer, EveryLodRemovesAtLeastTenPercent )
{
	const SphereMesh sphere;
	const auto& chain = SphereChain();
	size_t previous = sphere.triangles;
	for( const auto& lod : chain )
	{
		const size_t triangles = lod.cutIndices.size() / 3;
		EXPECT_LE( triangles, size_t( double( previous ) * 0.9 ) );
		EXPECT_LE( lod.indices.size(), lod.cutIndices.size() );
		EXPECT_EQ( lod.cutShapeTriangle.size(), triangles );
		EXPECT_EQ( lod.cutCharts.size(), triangles ); // one UV set
		previous = triangles;
	}
}

TEST( LodMeshOptimizer, ChainIsTrimmedToMaxLods ) // NOLINT(readability-function-cognitive-complexity): gtest assertion macros expand into branches
{
	const SphereMesh sphere;
	const auto& full = SphereChain();
	ASSERT_GE( full.size(), 3u );
	std::vector<uint32_t> thresholds = { FIRST_TARGET };
	std::vector<size_t> counts = { sphere.triangles };
	for( const auto& lod : full )
	{
		thresholds.push_back( lod.threshold );
		counts.push_back( lod.cutIndices.size() / 3 );
	}
	const uint32_t maxLods = 3;
	const auto trimmed = GenerateLodShapes( ExtractLodSource( sphere.mesh, sphere.buffers ), ChainOptions( maxLods ), FIRST_TARGET );
	const auto kept = TrimLodChain( thresholds, counts, maxLods );
	ASSERT_EQ( trimmed.size(), kept.size() - 1 );
	for( size_t i = 0; i < trimmed.size(); ++i )
	{
		EXPECT_EQ( trimmed[i].threshold, full[kept[i + 1] - 1].threshold );
		EXPECT_EQ( trimmed[i].cutIndices.size(), full[kept[i + 1] - 1].cutIndices.size() );
	}
	EXPECT_EQ( trimmed.back().threshold, full.back().threshold );
}

TEST( LodMeshOptimizer, LockedVerticesStay )
{
	const SphereMesh sphere( 32, 16, true );
	const auto source = ExtractLodSource( sphere.mesh, sphere.buffers );
	const auto chain = GenerateLodShapes( source, ChainOptions( 2 ), FIRST_TARGET );
	ASSERT_EQ( chain.size(), 1u );
	for( size_t v = 0; v < source.positions.size(); ++v )
	{
		if( !source.locked[v] )
		{
			continue;
		}
		const Vector3& p = source.positions[v];
		const bool found = std::any_of( chain[0].positions.begin(), chain[0].positions.end(), [&]( const Vector3& q ) { return q.x == p.x && q.y == p.y && q.z == p.z; } );
		EXPECT_TRUE( found ) << "locked vertex " << v;
	}
}

TEST( LodMeshOptimizer, EverythingLockedGivesNoLods )
{
	const SphereMesh sphere( 16, 8 );
	auto source = ExtractLodSource( sphere.mesh, sphere.buffers );
	source.locked.assign( source.positions.size(), 1 );
	EXPECT_TRUE( GenerateLodShapes( source, ChainOptions(), FIRST_TARGET ).empty() );
}

TEST( LodMeshOptimizer, OptionsJson )
{
	const auto json = nlohmann::json::parse( R"({ "method": "MeshOptimizer", "meshOptimizer": { "maxLods": 4, "maxPixelError": 2.5, "lockVertexChannel": "Lock" } })" );
	const LodOptions options = json;
	EXPECT_EQ( options.method, LodGenerationMethod::MeshOptimizer );
	EXPECT_EQ( options.meshOptimizer.maxLods, 4u );
	EXPECT_FLOAT_EQ( options.meshOptimizer.maxPixelError, 2.5f );
	EXPECT_EQ( LockVertexChannel( options ), "Lock" );
	const LodOptions back = nlohmann::json( options );
	EXPECT_EQ( back.method, LodGenerationMethod::MeshOptimizer );
	EXPECT_FLOAT_EQ( back.meshOptimizer.maxPixelError, 2.5f );

	const LodOptions defaults = nlohmann::json::parse( R"({ "method": "MeshOptimizer" })" );
	EXPECT_EQ( defaults.meshOptimizer.maxLods, 7u );
	EXPECT_FLOAT_EQ( defaults.meshOptimizer.maxPixelError, 1.f );
	EXPECT_NO_THROW( ValidateLodOptions( defaults ) );

	LodOptions bad = defaults;
	bad.meshOptimizer.maxPixelError = 0;
	EXPECT_THROW( ValidateLodOptions( bad ), std::runtime_error );
	bad = defaults;
	bad.meshOptimizer.maxLods = 0;
	EXPECT_THROW( ValidateLodOptions( bad ), std::runtime_error );
}
