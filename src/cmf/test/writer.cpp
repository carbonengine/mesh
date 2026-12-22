// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"
#include "cmf/writer.h"
#include "cmf/utils.h"
#include "cmf/memallocator.h"
#include "cmf/compression.h"

#include <cstdio>
#include <cstring>
#include <vector>
#include <string>
#include <array>

namespace
{

// Unit cube vertex positions (8 vertices, 3 floats each)
// A cube from (-0.5, -0.5, -0.5) to (0.5, 0.5, 0.5)
struct CubeVertex
{
	float x, y, z;
};

// 8 unique vertices of a unit cube
static const std::array<CubeVertex, 8> g_cubeVertices = { {
	{ -0.5f, -0.5f, -0.5f },
	{ 0.5f, -0.5f, -0.5f },
	{ 0.5f, 0.5f, -0.5f },
	{ -0.5f, 0.5f, -0.5f },
	{ -0.5f, -0.5f, 0.5f },
	{ 0.5f, -0.5f, 0.5f },
	{ 0.5f, 0.5f, 0.5f },
	{ -0.5f, 0.5f, 0.5f },
} };

// 12 triangles (36 indices) for a cube
static const std::array<uint32_t, 36> g_cubeIndices = { {
	// Front face
	0,
	1,
	2,
	0,
	2,
	3,
	// Back face
	4,
	6,
	5,
	4,
	7,
	6,
	// Left face
	0,
	3,
	7,
	0,
	7,
	4,
	// Right face
	1,
	5,
	6,
	1,
	6,
	2,
	// Top face
	3,
	2,
	6,
	3,
	6,
	7,
	// Bottom face
	0,
	4,
	5,
	0,
	5,
	1,
} };

// Helper: write bytes to a temporary file and return the path
struct TempFile
{
	explicit TempFile( const std::vector<uint8_t>& data )
	{
		std::string path;
#if _WIN32
		char tempPath[MAX_PATH];
		char tempFile[MAX_PATH];
		GetTempPathA( MAX_PATH, tempPath );
		GetTempFileNameA( tempPath, "cmf", 0, tempFile );
		path = tempFile;
#else
		char tempFile[] = "/tmp/cmf_test_XXXXXX";
		int fd = mkstemp( tempFile );
		if( fd >= 0 )
			close( fd );
		path = tempFile;
#endif
		FILE* f = nullptr;
#if _WIN32
		fopen_s( &f, path.c_str(), "wb" );
#else
		f = fopen( path.c_str(), "wb" );
#endif
		fwrite( data.data(), 1, data.size(), f );
		fclose( f );
		m_path = path;
	}
	~TempFile()
	{
		std::remove( m_path.c_str() );
	}

	std::string m_path;
};

// Helper: read a file into a byte vector
std::vector<uint8_t> ReadTempFile( const std::string& path )
{
	FILE* f = nullptr;
#if _WIN32
	fopen_s( &f, path.c_str(), "rb" );
#else
	f = fopen( path.c_str(), "rb" );
#endif
	if( !f )
		return {};
	fseek( f, 0, SEEK_END );
	size_t size = ftell( f );
	fseek( f, 0, SEEK_SET );
	std::vector<uint8_t> result( size );
	if( fread( result.data(), 1, size, f ) != size )
	{
		// Failed to read the whole file
		result.clear();
	}
	fclose( f );
	return result;
}

// Helper: build a cmf::Data representing a unit cube with one mesh and one LOD
struct CubeData
{
	cmf::MemoryAllocator allocator;
	cmf::BufferManager buffers;
	cmf::Data data;

	CubeData() :
		buffers( allocator )
	{
		// Allocate vertex buffer
		const uint32_t vertexStride = sizeof( CubeVertex );
		cmf::BufferView vbView = buffers.AllocateBuffer(
			g_cubeVertices.data(),
			uint32_t( g_cubeVertices.size() * vertexStride ),
			vertexStride );

		// Allocate index buffer
		const uint32_t indexStride = sizeof( uint32_t );
		cmf::BufferView ibView = buffers.AllocateBuffer(
			g_cubeIndices.data(),
			uint32_t( g_cubeIndices.size() * indexStride ),
			indexStride );

		// Vertex declaration: position (float32 x 3)
		cmf::VertexElement posElement = {};
		posElement.usage = cmf::Usage::Position;
		posElement.usageIndex = 0;
		posElement.type = cmf::ElementType::Float32;
		posElement.elementCount = 3;
		posElement.offset = 0;

		// LodMeshArea: one area covering all 36 indices
		cmf::LodMeshArea lodArea = {};
		lodArea.firstElement = 0;
		lodArea.elementCount = uint32_t( g_cubeIndices.size() ) / 3;

		// MeshLod
		cmf::MeshLod lod = {};
		lod.vb = vbView;
		lod.ib = ibView;
		cmf::Modify( lod.areas, allocator ).emplace_back( lodArea );

		// MeshArea
		cmf::MeshArea area = {};
		area.name = allocator.AllocateString( "CubeMaterial" );
		area.bounds = CcpMath::AxisAlignedBox(
			Vector3( -0.5f, -0.5f, -0.5f ),
			Vector3( 0.5f, 0.5f, 0.5f ) );

		// Mesh
		cmf::Mesh mesh = {};
		mesh.name = allocator.AllocateString( "UnitCube" );
		cmf::Modify( mesh.decl, allocator ).emplace_back( posElement );
		cmf::Modify( mesh.lods, allocator ).emplace_back( lod );
		cmf::Modify( mesh.areas, allocator ).emplace_back( area );
		mesh.topology = cmf::MeshTopology::TriangleList;
		mesh.bounds = CcpMath::AxisAlignedBox(
			Vector3( -0.5f, -0.5f, -0.5f ),
			Vector3( 0.5f, 0.5f, 0.5f ) );

		data = {};
		cmf::Modify( data.meshes, allocator ).emplace_back( mesh );
	}
};


// Helper: build a cmf::Data representing a point list with 8 points (the cube vertices) and no indices
struct PointListData
{
	cmf::MemoryAllocator allocator;
	cmf::BufferManager buffers;
	cmf::Data data;
	PointListData() :
		buffers( allocator )
	{
		// Allocate vertex buffer
		const uint32_t vertexStride = sizeof( CubeVertex );
		cmf::BufferView vbView = buffers.AllocateBuffer(
			g_cubeVertices.data(),
			uint32_t( g_cubeVertices.size() * vertexStride ),
			vertexStride );

		// Vertex declaration: position (float32 x 3)
		cmf::VertexElement posElement = {};
		posElement.usage = cmf::Usage::Position;
		posElement.usageIndex = 0;
		posElement.type = cmf::ElementType::Float32;
		posElement.elementCount = 3;
		posElement.offset = 0;

		// MeshLod
		cmf::MeshLod lod = {};
		lod.vb = vbView;

		// Mesh
		cmf::Mesh mesh = {};
		mesh.name = allocator.AllocateString( "PointList" );
		cmf::Modify( mesh.decl, allocator ).emplace_back( posElement );
		cmf::Modify( mesh.lods, allocator ).emplace_back( lod );
		mesh.topology = cmf::MeshTopology::PointList;
		mesh.bounds = CcpMath::AxisAlignedBox(
			Vector3( -0.5f, -0.5f, -0.5f ),
			Vector3( 0.5f, 0.5f, 0.5f ) );

		data = {};
		cmf::Modify( data.meshes, allocator ).emplace_back( mesh );
	}
};

constexpr uint8_t POISON_A = 0xCD;
constexpr uint8_t POISON_B = 0x5A;
constexpr float HALF_EXTENT = 0.5f;
constexpr uint8_t NO_SKELETON = 0xff;
constexpr uint32_t SECOND_LOD_THRESHOLD = 100;
constexpr float MAX_DISPLACEMENT = 0.25f;
constexpr float ANIMATION_DURATION = 2.0f;
constexpr uint32_t KNOT_COUNT = 2;

/**
 * @brief Returns the bounds of the unit cube centered at the origin.
 * @return Box from (-0.5, -0.5, -0.5) to (0.5, 0.5, 0.5).
 */
CcpMath::AxisAlignedBox UnitCubeBounds()
{
	return { Vector3( -HALF_EXTENT, -HALF_EXTENT, -HALF_EXTENT ), Vector3( HALF_EXTENT, HALF_EXTENT, HALF_EXTENT ) };
}

/**
 * @brief Allocates a span whose memory, including any struct padding, is filled with a poison byte.
 * All fields of the elements must be set explicitly afterwards.
 * @tparam T The element type.
 * @param allocator Allocator that owns the span memory.
 * @param count Number of elements to allocate.
 * @param poison Byte value used to fill the memory.
 * @return The allocated span.
 */
template <typename T>
cmf::Span<T> AllocatePoisoned( cmf::MemoryAllocator& allocator, size_t count, uint8_t poison )
{
	auto span = allocator.AllocateSpan<T>( count );
	std::memset( span.data(), poison, span.byteSize );
	return span;
}

/**
 * @brief Test data that uses every struct with padding (Mesh, MeshLod, MeshArea, MorphTarget, Animation, AnimationChannel).
 * All spans are allocated with their memory filled with a poison byte, so the padding bytes contain garbage, as they would in real use.
 * The two LODs share identical LodMeshArea and LodMorphTarget contents, which the writer deduplicates.
 */
struct PaddedData
{
	cmf::MemoryAllocator allocator;
	cmf::BufferManager buffers;
	cmf::Data data = {};

	/**
	 * @brief Builds the test data.
	 * @param poison Byte value that fills all span memory before the fields are set.
	 */
	explicit PaddedData( uint8_t poison ) :
		buffers( allocator )
	{
		const uint32_t vertexStride = sizeof( CubeVertex );
		const auto vertexBytes = static_cast<uint32_t>( g_cubeVertices.size() * vertexStride );
		const cmf::BufferView vbView = buffers.AllocateBuffer( g_cubeVertices.data(), vertexBytes, vertexStride );
		const cmf::BufferView ibView = buffers.AllocateBuffer( g_cubeIndices.data(), static_cast<uint32_t>( g_cubeIndices.size() * sizeof( uint32_t ) ), sizeof( uint32_t ) );
		const cmf::BufferView morphView = buffers.AllocateBuffer( g_cubeVertices.data(), vertexBytes, vertexStride );

		auto decl = AllocatePoisoned<cmf::VertexElement>( allocator, 1, poison );
		decl[0].usage = cmf::Usage::Position;
		decl[0].usageIndex = 0;
		decl[0].type = cmf::ElementType::Float32;
		decl[0].elementCount = 3;
		decl[0].offset = 0;

		auto morphDecl = AllocatePoisoned<cmf::VertexElement>( allocator, 1, poison );
		morphDecl[0] = decl[0];

		auto morphTargets = AllocatePoisoned<cmf::MorphTarget>( allocator, 1, poison );
		morphTargets[0].name = allocator.AllocateString( "Morph" );
		morphTargets[0].maxDisplacement = MAX_DISPLACEMENT;

		auto areas = AllocatePoisoned<cmf::MeshArea>( allocator, 1, poison );
		areas[0].name = allocator.AllocateString( "Area" );
		areas[0].bounds = UnitCubeBounds();
		areas[0].bones = {};
		areas[0].affectedByBones = false;
		areas[0].affectedByMorphTargets = true;

		auto lods = AllocatePoisoned<cmf::MeshLod>( allocator, 2, poison );
		for( size_t i = 0; i < lods.size(); ++i )
		{
			auto lodAreas = AllocatePoisoned<cmf::LodMeshArea>( allocator, 1, poison );
			lodAreas[0].firstElement = 0;
			lodAreas[0].elementCount = static_cast<uint32_t>( g_cubeIndices.size() / 3 );

			auto lodMorphTargets = AllocatePoisoned<cmf::LodMorphTarget>( allocator, 1, poison );
			lodMorphTargets[0].vb = morphView;

			lods[i].vb = vbView;
			lods[i].ib = ibView;
			lods[i].areas = lodAreas;
			lods[i].morphTargets = lodMorphTargets;
			lods[i].threshold = i == 0 ? cmf::MeshLod::MAX_THRESHOLD : SECOND_LOD_THRESHOLD;
		}

		auto meshes = AllocatePoisoned<cmf::Mesh>( allocator, 1, poison );
		cmf::Mesh& mesh = meshes[0];
		mesh.name = allocator.AllocateString( "PaddedMesh" );
		mesh.decl = decl;
		mesh.lods = lods;
		mesh.areas = areas;
		mesh.boneBindings = {};
		mesh.morphTargets.decl = morphDecl;
		mesh.morphTargets.targets = morphTargets;
		mesh.uvDensities = {};
		mesh.bounds = UnitCubeBounds();
		mesh.audioOcclusionMesh = {};
		mesh.topology = cmf::MeshTopology::TriangleList;
		mesh.skeleton = NO_SKELETON;

		const std::array<float, KNOT_COUNT> knotValues = { 0.0f, ANIMATION_DURATION };
		const std::array<float, KNOT_COUNT> curveValues = { 0.0f, 1.0f };
		auto knots = AllocatePoisoned<uint8_t>( allocator, sizeof( knotValues ), poison );
		std::memcpy( knots.data(), knotValues.data(), sizeof( knotValues ) );
		auto values = AllocatePoisoned<uint8_t>( allocator, sizeof( curveValues ), poison );
		std::memcpy( values.data(), curveValues.data(), sizeof( curveValues ) );

		auto curves = AllocatePoisoned<cmf::AnimationCurve>( allocator, 1, poison );
		curves[0].valueDimension = 1;
		curves[0].interpolation = cmf::Interpolation::Linear;
		curves[0].knotType = cmf::ElementType::Float32;
		curves[0].valueType = cmf::ElementType::Float32;
		curves[0].knotCount = KNOT_COUNT;
		curves[0].knots = knots;
		curves[0].values = values;

		auto channels = AllocatePoisoned<cmf::AnimationChannel>( allocator, 1, poison );
		channels[0].target = allocator.AllocateString( "Morph" );
		channels[0].targetType = cmf::AnimationChannelTargetType::MorphTarget;
		channels[0].curveIndex = 0;

		auto animations = AllocatePoisoned<cmf::Animation>( allocator, 1, poison );
		animations[0].name = allocator.AllocateString( "Anim" );
		animations[0].channels = channels;
		animations[0].curves = curves;
		animations[0].duration = ANIMATION_DURATION;

		data.meshes = meshes;
		data.skeletons = {};
		data.animations = animations;
	}
};

/**
 * @brief Checks that every padding byte of an object is zero. Also asserts that the type has padding at all, so the test exercises the padding mask.
 * @tparam T The type of the object.
 * @param object The object to check.
 * @param typeName Name of the type, used in failure messages.
 */
template <typename T>
void ExpectZeroPadding( const T& object, const char* typeName )
{
	const auto& padding = cmf::detail::GetPaddingMask<T>();
	ASSERT_TRUE( padding.hasPadding ) << typeName << " is expected to have padding";
	std::array<uint8_t, sizeof( T )> bytes{};
	std::memcpy( bytes.data(), &object, sizeof( T ) );
	for( size_t i = 0; i < sizeof( T ); ++i )
	{
		if( padding.mask.at( i ) == 0 )
		{
			EXPECT_EQ( bytes.at( i ), 0 ) << typeName << " padding byte " << i << " is not zero";
		}
	}
}

/**
 * @brief Parses the main Data section of a built file in place, converting span offsets to pointers.
 * @param fileBytes Contents of a CMF file. The header and Data section are modified in place.
 * @return Reference to the main Data structure inside `fileBytes`.
 */
cmf::Data& LoadMainData( std::vector<uint8_t>& fileBytes )
{
	// The file bytes are the on-disk structures, so they are accessed in place
	auto& header = *reinterpret_cast<cmf::Header*>( fileBytes.data() ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
	cmf::OffsetsToPointers( header );
	auto& data = *reinterpret_cast<cmf::Data*>( fileBytes.data() + header.sections[0].offset ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
	cmf::OffsetsToPointers( data );
	return data;
}

} // anonymous namespace

// Each gtest assertion macro expands to several branches, which inflates the cognitive complexity
TEST( WriterTest, PaddingBytesAreZero ) // NOLINT(readability-function-cognitive-complexity)
{
	const PaddedData padded( POISON_A );

	// Make sure the source data really carries garbage in the padding, otherwise this test proves nothing
	std::array<uint8_t, sizeof( cmf::MeshLod )> lodBytes{};
	std::memcpy( lodBytes.data(), padded.data.meshes[0].lods.data(), sizeof( cmf::MeshLod ) );
	ASSERT_EQ( lodBytes.back(), POISON_A );

	std::vector<uint8_t> fileBytes = cmf::BuildFile( padded.data, padded.buffers, nullptr );
	ASSERT_FALSE( fileBytes.empty() );

	const cmf::Data& loaded = LoadMainData( fileBytes );
	ASSERT_EQ( loaded.meshes.size(), 1u );
	ASSERT_EQ( loaded.animations.size(), 1u );

	const cmf::Mesh& mesh = loaded.meshes[0];
	ExpectZeroPadding( mesh, "Mesh" );
	ASSERT_EQ( mesh.lods.size(), 2u );
	for( const auto& lod : mesh.lods )
	{
		ExpectZeroPadding( lod, "MeshLod" );
	}
	ASSERT_EQ( mesh.areas.size(), 1u );
	ExpectZeroPadding( mesh.areas[0], "MeshArea" );
	ASSERT_EQ( mesh.morphTargets.targets.size(), 1u );
	ExpectZeroPadding( mesh.morphTargets.targets[0], "MorphTarget" );

	const cmf::Animation& animation = loaded.animations[0];
	ExpectZeroPadding( animation, "Animation" );
	ASSERT_EQ( animation.channels.size(), 1u );
	ExpectZeroPadding( animation.channels[0], "AnimationChannel" );
}

TEST( WriterTest, OutputDoesNotDependOnPaddingGarbage )
{
	const PaddedData first( POISON_A );
	const PaddedData second( POISON_B );

	const std::vector<uint8_t> firstBytes = cmf::BuildFile( first.data, first.buffers, nullptr );
	const std::vector<uint8_t> secondBytes = cmf::BuildFile( second.data, second.buffers, nullptr );

	ASSERT_FALSE( firstBytes.empty() );
	EXPECT_EQ( firstBytes, secondBytes );
}

// Each gtest assertion macro expands to several branches, which inflates the cognitive complexity
TEST( WriterTest, PaddedData_RoundTrip ) // NOLINT(readability-function-cognitive-complexity)
{
	const PaddedData padded( POISON_A );

	std::vector<uint8_t> fileBytes = cmf::BuildFile( padded.data, padded.buffers, nullptr );
	ASSERT_FALSE( fileBytes.empty() );

	auto validation = cmf::ValidateFile( fileBytes.data(), fileBytes.size(), { true, true, true } );
	ASSERT_TRUE( validation.valid ) << "File validation failed: " << validation.error;

	const cmf::Data& loaded = LoadMainData( fileBytes );
	ASSERT_EQ( loaded.meshes.size(), 1u );
	EXPECT_EQ( loaded.skeletons.size(), 0u );
	ASSERT_EQ( loaded.animations.size(), 1u );

	const cmf::Mesh& mesh = loaded.meshes[0];
	EXPECT_EQ( cmf::ToStdString( mesh.name ), "PaddedMesh" );
	EXPECT_EQ( mesh.topology, cmf::MeshTopology::TriangleList );
	EXPECT_EQ( mesh.skeleton, NO_SKELETON );
	EXPECT_FLOAT_EQ( mesh.bounds.m_min.x, -HALF_EXTENT );
	EXPECT_FLOAT_EQ( mesh.bounds.m_max.z, HALF_EXTENT );
	EXPECT_TRUE( mesh.boneBindings.empty() );
	EXPECT_TRUE( mesh.uvDensities.empty() );
	EXPECT_TRUE( mesh.audioOcclusionMesh.vertices.empty() );

	ASSERT_EQ( mesh.decl.size(), 1u );
	EXPECT_EQ( mesh.decl[0].usage, cmf::Usage::Position );
	EXPECT_EQ( mesh.decl[0].type, cmf::ElementType::Float32 );
	EXPECT_EQ( mesh.decl[0].elementCount, 3 );

	ASSERT_EQ( mesh.areas.size(), 1u );
	EXPECT_EQ( cmf::ToStdString( mesh.areas[0].name ), "Area" );
	EXPECT_FALSE( mesh.areas[0].affectedByBones );
	EXPECT_TRUE( mesh.areas[0].affectedByMorphTargets );
	EXPECT_FLOAT_EQ( mesh.areas[0].bounds.m_min.y, -HALF_EXTENT );
	EXPECT_FLOAT_EQ( mesh.areas[0].bounds.m_max.y, HALF_EXTENT );

	ASSERT_EQ( mesh.morphTargets.targets.size(), 1u );
	EXPECT_EQ( cmf::ToStdString( mesh.morphTargets.targets[0].name ), "Morph" );
	EXPECT_FLOAT_EQ( mesh.morphTargets.targets[0].maxDisplacement, MAX_DISPLACEMENT );
	ASSERT_EQ( mesh.morphTargets.decl.size(), 1u );
	EXPECT_EQ( mesh.morphTargets.decl[0].usage, cmf::Usage::Position );

	ASSERT_EQ( mesh.lods.size(), 2u );
	EXPECT_EQ( mesh.lods[0].threshold, cmf::MeshLod::MAX_THRESHOLD );
	EXPECT_EQ( mesh.lods[1].threshold, SECOND_LOD_THRESHOLD );
	for( const auto& lod : mesh.lods )
	{
		EXPECT_EQ( lod.vb.size, uint32_t( g_cubeVertices.size() * sizeof( CubeVertex ) ) );
		EXPECT_EQ( lod.vb.stride, sizeof( CubeVertex ) );
		EXPECT_EQ( lod.ib.size, uint32_t( g_cubeIndices.size() * sizeof( uint32_t ) ) );
		EXPECT_EQ( lod.ib.stride, sizeof( uint32_t ) );
		ASSERT_EQ( lod.areas.size(), 1u );
		EXPECT_EQ( lod.areas[0].firstElement, 0u );
		EXPECT_EQ( lod.areas[0].elementCount, uint32_t( g_cubeIndices.size() / 3 ) );
		ASSERT_EQ( lod.morphTargets.size(), 1u );
		EXPECT_EQ( lod.morphTargets[0].vb.size, uint32_t( g_cubeVertices.size() * sizeof( CubeVertex ) ) );
	}

	const cmf::Animation& animation = loaded.animations[0];
	EXPECT_EQ( cmf::ToStdString( animation.name ), "Anim" );
	EXPECT_FLOAT_EQ( animation.duration, ANIMATION_DURATION );
	ASSERT_EQ( animation.channels.size(), 1u );
	EXPECT_EQ( cmf::ToStdString( animation.channels[0].target ), "Morph" );
	EXPECT_EQ( animation.channels[0].targetType, cmf::AnimationChannelTargetType::MorphTarget );
	EXPECT_EQ( animation.channels[0].curveIndex, 0u );
	ASSERT_EQ( animation.curves.size(), 1u );
	const cmf::AnimationCurve& curve = animation.curves[0];
	EXPECT_EQ( curve.valueDimension, 1 );
	EXPECT_EQ( curve.interpolation, cmf::Interpolation::Linear );
	EXPECT_EQ( curve.knotCount, KNOT_COUNT );
	ASSERT_EQ( curve.knots.size(), KNOT_COUNT * sizeof( float ) );
	float lastKnot = 0.0f;
	std::memcpy( &lastKnot, curve.knots.data() + sizeof( float ), sizeof( float ) );
	EXPECT_FLOAT_EQ( lastKnot, ANIMATION_DURATION );
}

TEST( WriterTest, IdenticalChunksAreDeduplicated )
{
	const PaddedData padded( POISON_A );

	std::vector<uint8_t> fileBytes = cmf::BuildFile( padded.data, padded.buffers, nullptr );
	ASSERT_FALSE( fileBytes.empty() );

	auto validation = cmf::ValidateFile( fileBytes.data(), fileBytes.size(), { true, true, true } );
	ASSERT_TRUE( validation.valid ) << "File validation failed: " << validation.error;

	const cmf::Data& loaded = LoadMainData( fileBytes );
	ASSERT_EQ( loaded.meshes.size(), 1u );
	const cmf::Mesh& mesh = loaded.meshes[0];
	ASSERT_EQ( mesh.lods.size(), 2u );

	// Both LODs have identical area and morph target lists, which must be stored only once
	EXPECT_EQ( mesh.lods[0].areas.data(), mesh.lods[1].areas.data() );
	EXPECT_EQ( mesh.lods[0].morphTargets.data(), mesh.lods[1].morphTargets.data() );
	// The mesh and morph target declarations are identical as well
	EXPECT_EQ( mesh.decl.data(), mesh.morphTargets.decl.data() );
}

TEST( WriterTest, UnitCube_RoundTrip )
{
	// --- Build the cube data ---
	CubeData cube;

	// --- Write to file ---
	std::vector<uint8_t> fileBytes = cmf::BuildFile( cube.data, cube.buffers, nullptr );
	ASSERT_FALSE( fileBytes.empty() );

	TempFile tempPath( fileBytes );
	ASSERT_FALSE( tempPath.m_path.empty() );

	// --- Read back from file ---
	std::vector<uint8_t> loadedBytes = ReadTempFile( tempPath.m_path );
	ASSERT_EQ( loadedBytes.size(), fileBytes.size() );
	EXPECT_EQ( loadedBytes, fileBytes );

	// --- Validate the file ---
	auto validation = cmf::ValidateFile( loadedBytes.data(), loadedBytes.size(), { true, true, true } );
	ASSERT_TRUE( validation.valid ) << "File validation failed: " << validation.error;

	// --- Parse the loaded data ---
	cmf::Header* loadedHeader = reinterpret_cast<cmf::Header*>( loadedBytes.data() );
	cmf::OffsetsToPointers( *loadedHeader );

	// Expect at least 3 sections: Data + 2 GpuBuffers (VB, IB)
	ASSERT_GE( loadedHeader->sections.size(), 3u );
	EXPECT_EQ( loadedHeader->sections[0].type, cmf::SectionType::Data );
	EXPECT_EQ( loadedHeader->sections[1].type, cmf::SectionType::GpuBuffer );
	EXPECT_EQ( loadedHeader->sections[2].type, cmf::SectionType::GpuBuffer );

	// --- Parse the main Data section ---
	cmf::Data* loadedData = reinterpret_cast<cmf::Data*>( loadedBytes.data() + loadedHeader->sections[0].offset );
	cmf::OffsetsToPointers( *loadedData );

	// Verify mesh count
	ASSERT_EQ( loadedData->meshes.size(), 1u );
	EXPECT_EQ( loadedData->skeletons.size(), 0u );
	EXPECT_EQ( loadedData->animations.size(), 0u );

	const cmf::Mesh& loadedMesh = loadedData->meshes[0];

	// Verify mesh name
	std::string meshName( loadedMesh.name.begin(), loadedMesh.name.end() );
	EXPECT_EQ( meshName, "UnitCube" );

	// Verify vertex declaration
	ASSERT_EQ( loadedMesh.decl.size(), 1u );
	EXPECT_EQ( loadedMesh.decl[0].usage, cmf::Usage::Position );
	EXPECT_EQ( loadedMesh.decl[0].type, cmf::ElementType::Float32 );
	EXPECT_EQ( loadedMesh.decl[0].elementCount, 3 );

	// Verify topology
	EXPECT_EQ( loadedMesh.topology, cmf::MeshTopology::TriangleList );

	// Verify LODs
	ASSERT_EQ( loadedMesh.lods.size(), 1u );
	const cmf::MeshLod& loadedLod = loadedMesh.lods[0];

	// Verify LOD areas
	ASSERT_EQ( loadedLod.areas.size(), 1u );
	EXPECT_EQ( loadedLod.areas[0].firstElement, 0u );
	EXPECT_EQ( loadedLod.areas[0].elementCount, 36u / 3 );

	// Verify mesh areas
	ASSERT_EQ( loadedMesh.areas.size(), 1u );
	std::string areaName( loadedMesh.areas[0].name.begin(), loadedMesh.areas[0].name.end() );
	EXPECT_EQ( areaName, "CubeMaterial" );

	// Verify bounding box
	EXPECT_FLOAT_EQ( loadedMesh.bounds.m_min.x, -0.5f );
	EXPECT_FLOAT_EQ( loadedMesh.bounds.m_min.y, -0.5f );
	EXPECT_FLOAT_EQ( loadedMesh.bounds.m_min.z, -0.5f );
	EXPECT_FLOAT_EQ( loadedMesh.bounds.m_max.x, 0.5f );
	EXPECT_FLOAT_EQ( loadedMesh.bounds.m_max.y, 0.5f );
	EXPECT_FLOAT_EQ( loadedMesh.bounds.m_max.z, 0.5f );

	// Verify no skeleton binding
	EXPECT_EQ( loadedMesh.skeleton, 0xff );

	// --- Decompress and verify GPU buffer contents ---
	cmf::MemoryAllocator loadAllocator;
	cmf::BufferManager loadBuffers( loadAllocator );

	// Register the GPU buffer sections into a BufferManager for decompression
	for( size_t i = 0; i < loadedHeader->sections.size(); ++i )
	{
		const cmf::Section& section = loadedHeader->sections[i];

		void* sectionData = loadedBytes.data() + section.offset;
		if( section.compression != cmf::SectionCompression::None )
		{
			loadBuffers.AddCompressedBuffer(
				sectionData, section.uncompressedSize, section.gpuAlignment, section.compression, section.compressedSize );
		}
		else
		{
			loadBuffers.AddBuffer( sectionData, section.uncompressedSize, section.gpuAlignment );
		}
	}

	// Decompress and verify vertex data
	{
		const float* loadedVerts = static_cast<const float*>( loadBuffers.GetData( loadedLod.vb ) );
		ASSERT_NE( loadedVerts, nullptr );

		for( size_t i = 0; i < g_cubeVertices.size(); ++i )
		{
			EXPECT_FLOAT_EQ( loadedVerts[i * 3 + 0], g_cubeVertices[i].x ) << "Vertex " << i << " X mismatch";
			EXPECT_FLOAT_EQ( loadedVerts[i * 3 + 1], g_cubeVertices[i].y ) << "Vertex " << i << " Y mismatch";
			EXPECT_FLOAT_EQ( loadedVerts[i * 3 + 2], g_cubeVertices[i].z ) << "Vertex " << i << " Z mismatch";
		}
	}

	struct Triangle
	{
		uint32_t i0, i1, i2;

		bool operator==( const Triangle& other ) const
		{
			return ( i0 == other.i0 && i1 == other.i1 && i2 == other.i2 ) ||
				( i0 == other.i1 && i1 == other.i2 && i2 == other.i0 ) ||
				( i0 == other.i2 && i1 == other.i0 && i2 == other.i1 );
		}
	};

	// Decompress and verify index data
	{
		const Triangle* loadedIndices = static_cast<const Triangle*>( loadBuffers.GetData( loadedLod.ib ) );
		ASSERT_NE( loadedIndices, nullptr );

		const Triangle* expectedIndices = reinterpret_cast<const Triangle*>( g_cubeIndices.data() );

		std::vector<Triangle> loadedTris( loadedIndices, loadedIndices + g_cubeIndices.size() / 3 );
		std::vector<Triangle> expectedTris( expectedIndices, expectedIndices + g_cubeIndices.size() / 3 );

		for( const Triangle& tri : loadedTris )
		{
			EXPECT_TRUE( std::find( expectedTris.begin(), expectedTris.end(), tri ) != expectedTris.end() ) << "Unexpected triangle: " << tri.i0 << ", " << tri.i1 << ", " << tri.i2;
		}
	}
}

TEST( WriterTest, UnitCube_RoundTrip_WithMetadata )
{
	// --- Build the cube data with metadata ---
	CubeData cube;

	cmf::MemoryAllocator metaAllocator;
	cmf::Metadata metadata = {};

	cmf::MetadataEntry entry = {};
	entry.key = metaAllocator.AllocateString( "generator" );
	entry.value = metaAllocator.AllocateString( "unit_test" );

	auto entriesSpan = metaAllocator.AllocateSpan<cmf::MetadataEntry>( 1 );
	entriesSpan[0] = entry;
	metadata.entries = entriesSpan;

	// --- Write to file ---
	std::vector<uint8_t> fileBytes = cmf::BuildFile( cube.data, cube.buffers, &metadata );
	ASSERT_FALSE( fileBytes.empty() );

	TempFile tempPath( fileBytes );
	ASSERT_FALSE( tempPath.m_path.empty() );

	// --- Read back from file ---
	std::vector<uint8_t> loadedBytes = ReadTempFile( tempPath.m_path );
	ASSERT_EQ( loadedBytes.size(), fileBytes.size() );

	// --- Validate ---
	auto validation = cmf::ValidateFile( loadedBytes.data(), loadedBytes.size(), { true, true, true } );
	EXPECT_TRUE( validation.valid ) << "File validation failed: " << validation.error;

	// --- Parse header and verify sections ---
	cmf::Header* loadedHeader = reinterpret_cast<cmf::Header*>( loadedBytes.data() );
	cmf::OffsetsToPointers( *loadedHeader );

	// Should have Data + 2 GpuBuffers + Metadata = 4 sections
	ASSERT_GE( loadedHeader->sections.size(), 4u );

	// Find the metadata section
	bool foundMetadata = false;
	for( size_t i = 0; i < loadedHeader->sections.size(); ++i )
	{
		if( loadedHeader->sections[i].type == cmf::SectionType::Metadata )
		{
			foundMetadata = true;

			// Parse the metadata
			cmf::Metadata* loadedMetadata = reinterpret_cast<cmf::Metadata*>(
				loadedBytes.data() + loadedHeader->sections[i].offset );
			cmf::OffsetsToPointers( *loadedMetadata );

			ASSERT_EQ( loadedMetadata->entries.size(), 1u );

			std::string key( loadedMetadata->entries[0].key.begin(), loadedMetadata->entries[0].key.end() );
			std::string value( loadedMetadata->entries[0].value.begin(), loadedMetadata->entries[0].value.end() );

			EXPECT_EQ( key, "generator" );
			EXPECT_EQ( value, "unit_test" );
			break;
		}
	}
	EXPECT_TRUE( foundMetadata ) << "Metadata section not found in output file";

	// --- Verify the mesh data is still intact ---
	cmf::Data* loadedData = reinterpret_cast<cmf::Data*>( loadedBytes.data() + loadedHeader->sections[0].offset );
	cmf::OffsetsToPointers( *loadedData );

	ASSERT_EQ( loadedData->meshes.size(), 1u );
	std::string meshName( loadedData->meshes[0].name.begin(), loadedData->meshes[0].name.end() );
	EXPECT_EQ( meshName, "UnitCube" );
}


TEST( WriterTest, PointList )
{
	// --- Build the pointList data ---
	PointListData pointList;

	// --- Write to file ---
	std::vector<uint8_t> fileBytes = cmf::BuildFile( pointList.data, pointList.buffers, nullptr );
	ASSERT_FALSE( fileBytes.empty() );

	TempFile tempPath( fileBytes );
	ASSERT_FALSE( tempPath.m_path.empty() );

	// --- Read back from file ---
	std::vector<uint8_t> loadedBytes = ReadTempFile( tempPath.m_path );
	ASSERT_EQ( loadedBytes.size(), fileBytes.size() );
	EXPECT_EQ( loadedBytes, fileBytes );

	// --- Validate the file ---
	auto validation = cmf::ValidateFile( loadedBytes.data(), loadedBytes.size(), { true, true, true } );
	ASSERT_TRUE( validation.valid ) << "File validation failed: " << validation.error;

	// --- Parse the loaded data ---
	cmf::Header* loadedHeader = reinterpret_cast<cmf::Header*>( loadedBytes.data() );
	cmf::OffsetsToPointers( *loadedHeader );

	// Expect at least 3 sections: Data + 1 GpuBuffer (VB)
	ASSERT_GE( loadedHeader->sections.size(), 2u );
	EXPECT_EQ( loadedHeader->sections[0].type, cmf::SectionType::Data );
	EXPECT_EQ( loadedHeader->sections[1].type, cmf::SectionType::GpuBuffer );

	// --- Parse the main Data section ---
	cmf::Data* loadedData = reinterpret_cast<cmf::Data*>( loadedBytes.data() + loadedHeader->sections[0].offset );
	cmf::OffsetsToPointers( *loadedData );

	// Verify mesh count
	ASSERT_EQ( loadedData->meshes.size(), 1u );
	EXPECT_EQ( loadedData->skeletons.size(), 0u );
	EXPECT_EQ( loadedData->animations.size(), 0u );

	const cmf::Mesh& loadedMesh = loadedData->meshes[0];

	// Verify mesh name
	EXPECT_EQ( ToStdString( loadedMesh.name ), "PointList" );

	// Verify vertex declaration
	ASSERT_EQ( loadedMesh.decl.size(), 1u );
	EXPECT_EQ( loadedMesh.decl[0].usage, cmf::Usage::Position );
	EXPECT_EQ( loadedMesh.decl[0].type, cmf::ElementType::Float32 );
	EXPECT_EQ( loadedMesh.decl[0].elementCount, 3 );

	// Verify topology
	EXPECT_EQ( loadedMesh.topology, cmf::MeshTopology::PointList );

	// Verify LODs
	ASSERT_EQ( loadedMesh.lods.size(), 1u );
	const cmf::MeshLod& loadedLod = loadedMesh.lods[0];

	// Verify LOD areas
	ASSERT_EQ( loadedLod.areas.size(), 0u );

	// Verify mesh areas
	ASSERT_EQ( loadedMesh.areas.size(), 0u );

	// Verify bounding box
	EXPECT_FLOAT_EQ( loadedMesh.bounds.m_min.x, -0.5f );
	EXPECT_FLOAT_EQ( loadedMesh.bounds.m_min.y, -0.5f );
	EXPECT_FLOAT_EQ( loadedMesh.bounds.m_min.z, -0.5f );
	EXPECT_FLOAT_EQ( loadedMesh.bounds.m_max.x, 0.5f );
	EXPECT_FLOAT_EQ( loadedMesh.bounds.m_max.y, 0.5f );
	EXPECT_FLOAT_EQ( loadedMesh.bounds.m_max.z, 0.5f );

	// Verify no skeleton binding
	EXPECT_EQ( loadedMesh.skeleton, 0xff );

	// --- Decompress and verify GPU buffer contents ---
	cmf::MemoryAllocator loadAllocator;
	cmf::BufferManager loadBuffers( loadAllocator );

	// Register the GPU buffer sections into a BufferManager for decompression
	for( size_t i = 0; i < loadedHeader->sections.size(); ++i )
	{
		const cmf::Section& section = loadedHeader->sections[i];

		void* sectionData = loadedBytes.data() + section.offset;
		if( section.compression != cmf::SectionCompression::None )
		{
			loadBuffers.AddCompressedBuffer(
				sectionData, section.uncompressedSize, section.gpuAlignment, section.compression, section.compressedSize );
		}
		else
		{
			loadBuffers.AddBuffer( sectionData, section.uncompressedSize, section.gpuAlignment );
		}
	}

	// Decompress and verify vertex data
	{
		const float* loadedVerts = static_cast<const float*>( loadBuffers.GetData( loadedLod.vb ) );
		ASSERT_NE( loadedVerts, nullptr );

		for( size_t i = 0; i < g_cubeVertices.size(); ++i )
		{
			EXPECT_FLOAT_EQ( loadedVerts[i * 3 + 0], g_cubeVertices[i].x ) << "Vertex " << i << " X mismatch";
			EXPECT_FLOAT_EQ( loadedVerts[i * 3 + 1], g_cubeVertices[i].y ) << "Vertex " << i << " Y mismatch";
			EXPECT_FLOAT_EQ( loadedVerts[i * 3 + 2], g_cubeVertices[i].z ) << "Vertex " << i << " Z mismatch";
		}
	}
}