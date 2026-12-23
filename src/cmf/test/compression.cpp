// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"
#include "cmf/compression.h"
#include "meshoptimizer.h"

#include <cstring>
#include <vector>

namespace
{

// meshoptimizer's default vertex and index encoder format version; restored after encoding format 0 data.
constexpr int DEFAULT_ENCODE_VERSION = 1;

struct TestVertex
{
	float position[3];
	float uv[2];
	uint32_t color;
};

std::vector<TestVertex> MakeGridVertices( uint32_t size )
{
	std::vector<TestVertex> vertices;
	for( uint32_t y = 0; y < size; ++y )
	{
		for( uint32_t x = 0; x < size; ++x )
		{
			TestVertex vertex{};
			vertex.position[0] = static_cast<float>( x ) * 0.5f;
			vertex.position[1] = static_cast<float>( ( x * y ) % 7 ) * 0.25f;
			vertex.position[2] = static_cast<float>( y ) * 0.5f;
			vertex.uv[0] = static_cast<float>( x ) / static_cast<float>( size );
			vertex.uv[1] = static_cast<float>( y ) / static_cast<float>( size );
			vertex.color = 0xff000000u | ( x * 37u ) << 8u | ( y * 91u );
			vertices.push_back( vertex );
		}
	}
	return vertices;
}

template <typename IndexType>
std::vector<IndexType> MakeGridIndices( uint32_t size )
{
	std::vector<IndexType> indices;
	for( uint32_t y = 0; y + 1 < size; ++y )
	{
		for( uint32_t x = 0; x + 1 < size; ++x )
		{
			const auto i0 = static_cast<IndexType>( y * size + x );
			const auto i1 = static_cast<IndexType>( y * size + x + 1 );
			const auto i2 = static_cast<IndexType>( ( y + 1 ) * size + x );
			const auto i3 = static_cast<IndexType>( ( y + 1 ) * size + x + 1 );
			indices.insert( indices.end(), { i0, i2, i1, i1, i2, i3 } );
		}
	}
	return indices;
}

cmf::Section MakeSection( const std::vector<uint8_t>& compressed, size_t uncompressedSize, size_t stride, cmf::SectionCompression compression )
{
	cmf::Section section;
	section.compressedSize = static_cast<uint32_t>( compressed.size() );
	section.uncompressedSize = static_cast<uint32_t>( uncompressedSize );
	section.gpuAlignment = static_cast<uint16_t>( stride );
	section.compression = compression;
	return section;
}

template <typename T>
std::vector<T> DecompressToVector( const std::vector<uint8_t>& compressed, size_t count, cmf::SectionCompression compression )
{
	std::vector<T> result( count );
	const cmf::Section section = MakeSection( compressed, count * sizeof( T ), sizeof( T ), compression );
	cmf::Decompress( result.data(), section, compressed.data() );
	return result;
}

template <typename T>
bool BytesEqual( const std::vector<T>& a, const std::vector<T>& b )
{
	return a.size() == b.size() && std::memcmp( a.data(), b.data(), a.size() * sizeof( T ) ) == 0;
}

template <typename IndexType>
void TestIndexRoundTrip()
{
	const auto indices = MakeGridIndices<IndexType>( 16 );
	const auto compressed = cmf::Compress( indices.data(), static_cast<uint32_t>( indices.size() * sizeof( IndexType ) ), sizeof( IndexType ), cmf::SectionCompression::MeshOptimizerIndexBuffer );
	ASSERT_FALSE( compressed.empty() );
	EXPECT_EQ( meshopt_decodeIndexVersion( compressed.data(), compressed.size() ), DEFAULT_ENCODE_VERSION );
	const auto decoded = DecompressToVector<IndexType>( compressed, indices.size(), cmf::SectionCompression::MeshOptimizerIndexBuffer );
	EXPECT_TRUE( BytesEqual( indices, decoded ) );
}

template <typename IndexType>
void TestIndexFormat0Decode()
{
	const auto indices = MakeGridIndices<IndexType>( 16 );
	std::vector<uint8_t> encoded( meshopt_encodeIndexBufferBound( indices.size(), 16 * 16 ) );
	meshopt_encodeIndexVersion( 0 );
	encoded.resize( meshopt_encodeIndexBuffer( encoded.data(), encoded.size(), indices.data(), indices.size() ) );
	meshopt_encodeIndexVersion( DEFAULT_ENCODE_VERSION );
	ASSERT_FALSE( encoded.empty() );
	ASSERT_EQ( meshopt_decodeIndexVersion( encoded.data(), encoded.size() ), 0 );

	const auto decoded = DecompressToVector<IndexType>( encoded, indices.size(), cmf::SectionCompression::MeshOptimizerIndexBuffer );
	EXPECT_TRUE( BytesEqual( indices, decoded ) );
}

}

TEST( Compression, VertexBufferRoundTrip )
{
	const auto vertices = MakeGridVertices( 16 );
	const auto compressed = cmf::Compress( vertices.data(), static_cast<uint32_t>( vertices.size() * sizeof( TestVertex ) ), sizeof( TestVertex ), cmf::SectionCompression::MeshOptimizerVertexBuffer );
	ASSERT_FALSE( compressed.empty() );
	EXPECT_EQ( meshopt_decodeVertexVersion( compressed.data(), compressed.size() ), DEFAULT_ENCODE_VERSION );
	const auto decoded = DecompressToVector<TestVertex>( compressed, vertices.size(), cmf::SectionCompression::MeshOptimizerVertexBuffer );
	EXPECT_TRUE( BytesEqual( vertices, decoded ) );
}

TEST( Compression, IndexBufferRoundTrip16 )
{
	TestIndexRoundTrip<uint16_t>();
}

TEST( Compression, IndexBufferRoundTrip32 )
{
	TestIndexRoundTrip<uint32_t>();
}

TEST( Compression, DecodesFormat0VertexBuffer )
{
	const auto vertices = MakeGridVertices( 16 );
	std::vector<uint8_t> encoded( meshopt_encodeVertexBufferBound( vertices.size(), sizeof( TestVertex ) ) );
	meshopt_encodeVertexVersion( 0 );
	encoded.resize( meshopt_encodeVertexBuffer( encoded.data(), encoded.size(), vertices.data(), vertices.size(), sizeof( TestVertex ) ) );
	meshopt_encodeVertexVersion( DEFAULT_ENCODE_VERSION );
	ASSERT_FALSE( encoded.empty() );
	ASSERT_EQ( meshopt_decodeVertexVersion( encoded.data(), encoded.size() ), 0 );

	const auto decoded = DecompressToVector<TestVertex>( encoded, vertices.size(), cmf::SectionCompression::MeshOptimizerVertexBuffer );
	EXPECT_TRUE( BytesEqual( vertices, decoded ) );
}

TEST( Compression, DecodesFormat0IndexBuffer16 )
{
	TestIndexFormat0Decode<uint16_t>();
}

TEST( Compression, DecodesFormat0IndexBuffer32 )
{
	TestIndexFormat0Decode<uint32_t>();
}
