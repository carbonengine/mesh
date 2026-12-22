// Copyright © 2025 CCP ehf.

#pragma once

#include "cmf.h"
#include "cmf/memallocator.h"
#include <vector>
#include <memory>
#include <array>
#include <algorithm>
#include <cstring>

namespace cmf
{


template <typename T>
constexpr bool ContainsSpans()
{
	if constexpr( std::is_base_of_v<SpanRepr, T> )
	{
		return true;
	}
	else
	{
		bool containsSpans = false;
		T t{};
		EnumerateMembers( t, [&containsSpans]( auto&&, auto&& value, const char* ) {
			containsSpans |= ContainsSpans<typename std::remove_reference<decltype( value )>::type>();
		} );
		return containsSpans;
	}
}

template <typename T>
size_t _GetSpanSizes( const T& value, size_t chunkAlignment )
{
	size_t size = 0;
	if constexpr( std::is_base_of_v<SpanRepr, T> )
	{
		size = chunkAlignment + value.byteSize;
		for( auto& element : value )
		{
			size += _GetSpanSizes( element, chunkAlignment );
		}
	}
	else
	{
		EnumerateMembers( const_cast<T&>( value ), [&size, chunkAlignment]( auto&&, auto& value, const char* ) {
			size += _GetSpanSizes( value, chunkAlignment );
		} );
	}
	return size;
}


template <typename T>
size_t GetFlattenedDataSizeEstimate( const T& value, size_t chunkAlignment )
{
	return sizeof( value ) + _GetSpanSizes( value, chunkAlignment );
}


namespace detail
{

/**
 * @brief Marks the bytes occupied by a value in a byte mask. For CMF data types, each member listed by EnumerateMembers is
 * marked recursively instead, so bytes that stay unmarked are struct padding.
 * @tparam T The type of the value.
 * @param value The value (the outermost object or one of its members) whose bytes are marked.
 * @param objectAddress Address of the outermost object, used to turn member addresses into byte offsets within the mask.
 * @param mask Mask covering the outermost object; bytes occupied by `value` are set to 0xff.
 */
template <typename T>
void MarkMemberBytes( T& value, uintptr_t objectAddress, uint8_t* mask )
{
	if constexpr( IsCmfDataType<T>::value )
	{
		EnumerateMembers( value, [objectAddress, mask]( auto&&, auto& member, const char* ) {
			MarkMemberBytes( member, objectAddress, mask );
		} );
	}
	else
	{
		constexpr uint8_t memberByte = 0xff;
		// Member offsets can only be computed generically from addresses
		const auto memberAddress = reinterpret_cast<uintptr_t>( &value ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
		std::fill_n( mask + ( memberAddress - objectAddress ), sizeof( T ), memberByte );
	}
}

/**
 * @brief Byte mask that tells which bytes of a type are members and which are padding.
 * @tparam T The type described by the mask.
 */
template <typename T>
struct PaddingMask
{
	/// 0xff for bytes occupied by members, 0x00 for padding bytes
	std::array<uint8_t, sizeof( T )> mask{};
	/// True if the type has at least one padding byte
	bool hasPadding = false;
};

/**
 * @brief Returns the padding mask of a type. The mask is computed from EnumerateMembers on first use and cached.
 * @tparam T The type to get the mask for.
 * @return The padding mask of `T`.
 */
template <typename T>
const PaddingMask<T>& GetPaddingMask()
{
	static const PaddingMask<T> result = [] {
		PaddingMask<T> padding;
		T object{};
		const auto objectAddress = reinterpret_cast<uintptr_t>( &object ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): see MarkMemberBytes
		MarkMemberBytes( object, objectAddress, padding.mask.data() );
		padding.hasPadding = std::find( padding.mask.begin(), padding.mask.end(), static_cast<uint8_t>( 0 ) ) != padding.mask.end();
		return padding;
	}();
	return result;
}

/**
 * @brief Sets all padding bytes of consecutive objects to zero, so that the serialized output does not depend on whatever
 * garbage the padding happened to contain. Does nothing for types that are not CMF data types or have no padding.
 * @tparam T The type of the objects.
 * @param bytes Pointer to the first byte of the first object.
 * @param count Number of consecutive objects of type `T` stored at `bytes`.
 */
template <typename T>
void ZeroPadding( uint8_t* bytes, size_t count )
{
	if constexpr( IsCmfDataType<T>::value )
	{
		const auto& padding = GetPaddingMask<T>();
		if( !padding.hasPadding )
		{
			return;
		}
		const uint8_t* mask = padding.mask.data();
		for( size_t i = 0; i < count; ++i )
		{
			uint8_t* object = bytes + i * sizeof( T );
			for( size_t j = 0; j < sizeof( T ); ++j )
			{
				object[j] &= mask[j];
			}
		}
	}
}

}

struct FlattenedBuffer
{
	std::unique_ptr<uint8_t[]> data;
	size_t size = 0;
};

struct FlattenVisitor
{
	template <typename P, typename T>
	void operator()( P&&, T& value, const char* )
	{
		EnumerateMembers( value, *this );
	}

	// SpanRepr is a pointer/offset union by design, see span.h
	// NOLINTBEGIN(cppcoreguidelines-pro-type-union-access)
	template <typename P, typename T>
	void operator()( P&&, Span<T>& value, const char* )
	{
		const size_t sizeBeforeChunk = m_buffer.size;

		auto padding = ( m_buffer.size + m_chunkAlignment - 1 ) / m_chunkAlignment * m_chunkAlignment - m_buffer.size;
		std::fill_n( m_buffer.data.get() + m_buffer.size, padding, 0 );
		m_buffer.size += padding;

		uint8_t* chunkData = m_buffer.data.get() + m_buffer.size;
		memcpy( chunkData, value.ptr, value.byteSize );
		detail::ZeroPadding<T>( chunkData, value.size() );

		if constexpr( !ContainsSpans<T>() )
		{
			// Compare after zeroing the padding, so that padding garbage cannot affect deduplication
			for( auto& chunk : m_chunks )
			{
				if( chunk.byteSize == value.byteSize && memcmp( chunk.ptr, chunkData, value.byteSize ) == 0 )
				{
					m_buffer.size = sizeBeforeChunk;
					value.ptr = chunk.ptr;
					return;
				}
			}
		}

		value.ptr = chunkData;
		m_buffer.size += value.byteSize;

		if constexpr( !ContainsSpans<T>() )
		{
			m_chunks.push_back( value );
		}

		for( auto& element : value )
		{
			if constexpr( std::is_same_v<T, String> )
			{
				operator()( value, element, "" );
			}
			else if constexpr( std::is_base_of_v<SpanRepr, typename std::remove_reference<T>::type> )
			{
				operator()( value, element, "" );
			}
			else
			{
				EnumerateMembers( element, *this );
			}
		}
	};
	// NOLINTEND(cppcoreguidelines-pro-type-union-access)

	FlattenedBuffer& m_buffer;
	size_t m_chunkAlignment = 8;
	std::vector<SpanRepr> m_chunks;
};

template <typename T>
FlattenedBuffer Flatten( const T& root, size_t chunkAlignment = 8 )
{
	size_t size = GetFlattenedDataSizeEstimate( root, chunkAlignment );
	FlattenedBuffer result{ std::make_unique<uint8_t[]>( size ), 0 };

	memcpy( result.data.get(), &root, sizeof( T ) );
	result.size = sizeof( T );
	detail::ZeroPadding<T>( result.data.get(), 1 );

	EnumerateMembers( *reinterpret_cast<T*>( result.data.get() ), FlattenVisitor{ result, chunkAlignment } );
	return result;
}

/**
 * @brief Builds a file by serializing data and buffers into a byte vector. The resulting vector can be written to a file to create a valid CMF file. 
 * The function takes care of flattening the data structure, aligning buffer data, and including optional metadata if provided. Only buffers referenced 
 * by the data structure will be included in the output. The caller is responsible for ensuring that the data and buffers provided are valid and consistent with each other.
 * @param data The data to be serialized into the file.
 * @param buffers The buffer manager containing buffers to be included in the file.
 * @param metadata Optional metadata to include in the file. If null, no metadata is added.
 * @return A vector of bytes representing the built file contents.
 */
CARBON_MESH_EXPORT std::vector<uint8_t> BuildFile( const Data& data, const BufferManager& buffers, const Metadata* metadata = nullptr );



}