// Copyright © 2026 CCP ehf.

#pragma once

#include "cmf/cmf.h"

#include <cstdint>
#include <string>
#include <type_traits>

// Internal validation helpers shared by the CMF and CAN file validators.

namespace cmf::detail
{

/** Checks the contents of a skeleton whose spans are known to be valid. Returns an empty string when valid. */
std::string ValidateSkeleton( const cmf::Skeleton& skeleton );

/** Checks the contents of an animation curve whose spans are known to be valid: interpolation, element types, buffer
 * sizes, finite knots in ascending order and finite values. Returns an empty string when valid. */
std::string ValidateCurve( const cmf::AnimationCurve& curve );

/** Checks the contents of an animation whose spans are known to be valid. Returns an empty string when valid. */
std::string ValidateAnimation( const cmf::Animation& animation );

/** Checks the spans of a metadata structure stored in a section of sectionSize bytes starting at metadata, and that
 * its keys are non-empty and unique. Returns an empty string when valid. */
std::string ValidateMetadata( const cmf::Metadata& metadata, size_t sectionSize );

/** Recursively checks that every span reachable from value is aligned and lies within [base, base + totalSize).
 * Returns an empty string when valid, otherwise a description of the first problem found. */
template <typename T>
std::string AreSpanPointersValid( const T& value, const void* base, size_t totalSize )
{
	if constexpr( std::is_base_of_v<cmf::SpanRepr, T> )
	{
		// Total size must be multiple of element size
		if( value.byteSize % sizeof( typename T::value_type ) != 0 )
		{
			return "Total size must be multiple of element size";
		}
		// Empty spans are valid
		if( value.size() == 0 )
		{
			return "";
		}
		// Pointer must be aligned to element size
		if( reinterpret_cast<uintptr_t>( value.data() ) % alignof( typename T::value_type ) != 0 ) // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): alignment check needs the address as an integer
		{
			return "Pointer must be aligned to element size";
		}

		// Pointer must be within the base + totalSize range
		const auto* end = reinterpret_cast<const uint8_t*>( value.end() ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): byte address for the range check
		const auto* limit = static_cast<const uint8_t*>( base ) + totalSize;
		if( value.data() < base || end > limit )
		{
			return "Pointer must be within the base + totalSize range";
		}

		size_t index = 0;
		for( const auto& element : value )
		{
			auto result = AreSpanPointersValid( element, base, totalSize );
			if( !result.empty() )
			{
				return "[" + std::to_string( index ) + "] " + result;
			}
			++index;
		}
		return "";
	}
	else
	{
		std::string errorMessage;
		// EnumerateMembers only has a non-const overload; the visitor below does not modify anything.
		cmf::EnumerateMembers( const_cast<T&>( value ), [&errorMessage, base, totalSize]( auto&&, auto& value, const char* memberName ) { // NOLINT(cppcoreguidelines-pro-type-const-cast)
			if( errorMessage.empty() )
			{
				auto result = AreSpanPointersValid( value, base, totalSize );
				if( !result.empty() )
				{
					errorMessage = std::string( memberName ) + " " + result;
				}
			}
		} );
		return errorMessage;
	}
}

}
