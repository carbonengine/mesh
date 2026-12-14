// Copyright © 2026 CCP ehf.

#include "cmf/animationmarkers.h"

#include "cmf/memallocator.h"
#include "cmf/writer.h"
#include "validationutils.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <string_view>

namespace cmf
{
namespace
{

constexpr uint32_t SECTION_ALIGNMENT = 8;
constexpr size_t CRC_END = offsetof( cam::Header, crc32 ) + sizeof( cam::Header::crc32 );

const cam::Header& GetHeader( const void* file )
{
	return *static_cast<const cam::Header*>( file );
}

bool IsValidTime( float time )
{
	return std::isfinite( time ) && time >= 0.f;
}

std::string LocateError( size_t track, const char* kind, size_t index, const char* error )
{
	return "Track " + std::to_string( track ) + " " + kind + " " + std::to_string( index ) + ": " + error;
}

std::string ValidateHeader( const uint8_t* bytes, size_t size )
{
	if( reinterpret_cast<uintptr_t>( bytes ) % alignof( cam::Header ) != 0 ) // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): alignment check needs the address as an integer
	{
		return "File data is not aligned";
	}
	if( size < sizeof( cam::Header ) )
	{
		return "File is too small";
	}
	const auto& header = GetHeader( bytes );
	if( header.signature != cam::FILE_SIGNATURE )
	{
		return "Invalid file signature";
	}
	if( header.version != cam::FILE_VERSION )
	{
		return "Unsupported file version " + std::to_string( header.version );
	}
	if( header.headerSize < sizeof( cam::Header ) || header.headerSize > size )
	{
		return "Invalid header size";
	}
	if( ComputeCrc32( bytes + CRC_END, size - CRC_END ) != header.crc32 )
	{
		return "CRC mismatch";
	}
	auto error = detail::AreSpanPointersValid( header, &header, header.headerSize );
	if( !error.empty() )
	{
		return "Invalid header: " + error;
	}
	const auto& sections = header.sections;
	if( sections.empty() || sections[0].type != cam::SectionType::Markers )
	{
		return "The first section must be the Markers section";
	}
	if( sections.size() > 2 )
	{
		return "Too many sections";
	}
	if( sections.size() == 2 && sections[1].type != cam::SectionType::Metadata )
	{
		return "Invalid section type";
	}
	if( sections.size() == 2 && sections[1].size < sizeof( cmf::Metadata ) )
	{
		return "Metadata section is too small";
	}
	size_t lastEnd = header.headerSize;
	for( const auto& section : sections )
	{
		if( section.offset % SECTION_ALIGNMENT != 0 || section.offset < lastEnd || static_cast<size_t>( section.offset ) + section.size > size )
		{
			return "Invalid section bounds";
		}
		lastEnd = static_cast<size_t>( section.offset ) + section.size;
	}
	return {};
}

// Checks the times of a track and, if requireSorted is set, their order
std::string ValidateTrack( const cam::Track& track, size_t trackIndex, bool requireSorted )
{
	for( size_t i = 0; i < track.markers.size(); ++i )
	{
		const auto time = track.markers[i].time;
		if( !IsValidTime( time ) )
		{
			return LocateError( trackIndex, "marker", i, "the time must be finite and not negative" );
		}
		if( requireSorted && i > 0 && time < track.markers[i - 1].time )
		{
			return LocateError( trackIndex, "marker", i, "markers must be sorted by time" );
		}
	}
	for( size_t i = 0; i < track.ranges.size(); ++i )
	{
		const auto& range = track.ranges[i];
		if( !IsValidTime( range.beginTime ) || !IsValidTime( range.endTime ) )
		{
			return LocateError( trackIndex, "range", i, "the times must be finite and not negative" );
		}
		if( range.endTime < range.beginTime )
		{
			return LocateError( trackIndex, "range", i, "the range ends before it begins" );
		}
		if( requireSorted && i > 0 && range.beginTime < track.ranges[i - 1].beginTime )
		{
			return LocateError( trackIndex, "range", i, "ranges must be sorted by begin time" );
		}
	}
	return {};
}

// Checks the names of the animations: not empty, unique and, if requireSorted is set, sorted
std::string ValidateAnimationNames( const cam::MarkerFile& file, bool requireSorted )
{
	std::set<std::string_view> names;
	for( size_t i = 0; i < file.animations.size(); ++i )
	{
		const auto name = ToStdStringView( file.animations[i].animationName );
		if( name.empty() )
		{
			return "Animation " + std::to_string( i ) + ": the animation name is empty";
		}
		if( !names.insert( name ).second )
		{
			return "Animation '" + std::string( name ) + "' is in the file more than once";
		}
		if( requireSorted && i > 0 && name < ToStdStringView( file.animations[i - 1].animationName ) )
		{
			return "Animation '" + std::string( name ) + "': animations must be sorted by name";
		}
	}
	return {};
}

// Checks the contents of a MarkerFile whose spans are valid
std::string ValidateContents( const cam::MarkerFile& file, bool requireSorted )
{
	if( file.cmfPath.empty() )
	{
		return "The CMF path is empty";
	}
	auto error = ValidateAnimationNames( file, requireSorted );
	if( !error.empty() )
	{
		return error;
	}
	for( const auto& animation : file.animations )
	{
		for( size_t i = 0; i < animation.tracks.size() && error.empty(); ++i )
		{
			error = ValidateTrack( animation.tracks[i], i, requireSorted );
		}
		if( !error.empty() )
		{
			return "Animation '" + ToStdString( animation.animationName ) + "': " + error;
		}
	}
	return error;
}

std::string ValidateMarkersSection( const uint8_t* bytes )
{
	const auto& section = GetHeader( bytes ).sections[0];
	if( section.size < sizeof( cam::MarkerFile ) )
	{
		return "Markers section is too small";
	}
	const auto& file = cam::GetMarkerFile( bytes );
	const auto error = detail::AreSpanPointersValid( file, &file, section.size );
	if( !error.empty() )
	{
		return "Invalid marker data: " + error;
	}
	return ValidateContents( file, true );
}

uint32_t Align( size_t offset )
{
	return static_cast<uint32_t>( ( offset + SECTION_ALIGNMENT - 1 ) / SECTION_ALIGNMENT * SECTION_ALIGNMENT );
}

// Sorts the animations by name and the markers and ranges of every track of a flattened MarkerFile whose spans are
// still pointers
void SortContents( cam::MarkerFile& file )
{
	std::sort( file.animations.begin(), file.animations.end(), []( const cam::AnimationMarkers& a, const cam::AnimationMarkers& b ) { return ToStdStringView( a.animationName ) < ToStdStringView( b.animationName ); } );
	for( auto& animation : file.animations )
	{
		for( auto& track : animation.tracks )
		{
			std::stable_sort( track.markers.begin(), track.markers.end(), []( const cam::Marker& a, const cam::Marker& b ) { return a.time < b.time; } );
			std::stable_sort( track.ranges.begin(), track.ranges.end(), []( const cam::MarkerRange& a, const cam::MarkerRange& b ) { return a.beginTime < b.beginTime; } );
		}
	}
}

}

ValidationResult SaveAnimationMarkers( const cam::MarkerFile& markers, std::vector<uint8_t>& file, const cmf::Metadata* metadata )
{
	const auto error = ValidateContents( markers, false );
	if( !error.empty() )
	{
		return { false, error };
	}

	auto content = Flatten( markers );
	auto& flattenedMarkers = *reinterpret_cast<cam::MarkerFile*>( content.data.get() ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): Flatten returns the flattened root structure
	SortContents( flattenedMarkers );
	PointersToOffsets( flattenedMarkers );

	FlattenedBuffer flattenedMetadata;
	if( metadata != nullptr )
	{
		flattenedMetadata = Flatten( *metadata );
		PointersToOffsets( *reinterpret_cast<cmf::Metadata*>( flattenedMetadata.data.get() ) ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): Flatten returns the flattened root structure
	}

	MemoryAllocator allocator;
	cam::Header header;
	Modify( header.sections, allocator ).push_back( { 0, static_cast<uint32_t>( content.size ), cam::SectionType::Markers } );
	if( flattenedMetadata.data )
	{
		Modify( header.sections, allocator ).push_back( { 0, static_cast<uint32_t>( flattenedMetadata.size ), cam::SectionType::Metadata } );
	}
	auto flattenedHeader = Flatten( header );
	auto& fileHeader = *reinterpret_cast<cam::Header*>( flattenedHeader.data.get() ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): Flatten returns the flattened root structure
	fileHeader.headerSize = static_cast<uint32_t>( flattenedHeader.size );
	size_t offset = fileHeader.headerSize;
	for( auto& section : fileHeader.sections )
	{
		section.offset = Align( offset );
		offset = static_cast<size_t>( section.offset ) + section.size;
	}
	std::vector<uint8_t> result( offset, 0 );
	const auto& sections = fileHeader.sections;
	std::memcpy( result.data() + sections[0].offset, content.data.get(), content.size );
	if( flattenedMetadata.data )
	{
		std::memcpy( result.data() + sections[1].offset, flattenedMetadata.data.get(), flattenedMetadata.size );
	}
	PointersToOffsets( fileHeader );
	std::memcpy( result.data(), flattenedHeader.data.get(), flattenedHeader.size );

	const auto crc = ComputeCrc32( result.data() + CRC_END, result.size() - CRC_END );
	std::memcpy( result.data() + offsetof( cam::Header, crc32 ), &crc, sizeof( crc ) );

	// The metadata is only checked in the written file
	auto validation = cam::ValidateFile( result.data(), result.size() );
	if( validation )
	{
		file = std::move( result );
	}
	return validation;
}

namespace cam
{

ValidationResult ValidateFile( const void* data, size_t size )
{
	const auto* bytes = static_cast<const uint8_t*>( data );
	auto error = ValidateHeader( bytes, size );
	if( error.empty() )
	{
		error = ValidateMarkersSection( bytes );
	}
	if( error.empty() )
	{
		const auto* metadata = GetMetadata( bytes );
		if( metadata != nullptr )
		{
			error = detail::ValidateMetadata( *metadata, GetHeader( bytes ).sections[1].size );
			if( !error.empty() )
			{
				error = "Invalid metadata: " + error;
			}
		}
	}
	return { error.empty(), error };
}

const MarkerFile& GetMarkerFile( const void* file )
{
	const auto* bytes = static_cast<const uint8_t*>( file );
	return *reinterpret_cast<const MarkerFile*>( bytes + GetHeader( file ).sections[0].offset ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): the section holds a MarkerFile structure
}

const cmf::Metadata* GetMetadata( const void* file )
{
	const auto& sections = GetHeader( file ).sections;
	if( sections.size() < 2 )
	{
		return nullptr;
	}
	const auto* bytes = static_cast<const uint8_t*>( file );
	return reinterpret_cast<const cmf::Metadata*>( bytes + sections[1].offset ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): the section holds a Metadata structure
}

const AnimationMarkers* FindAnimationMarkers( const MarkerFile& markers, std::string_view animationName )
{
	const auto& animations = markers.animations;
	const auto* it = std::lower_bound( animations.begin(), animations.end(), animationName, []( const AnimationMarkers& a, std::string_view name ) { return ToStdStringView( a.animationName ) < name; } );
	return it != animations.end() && ToStdStringView( it->animationName ) == animationName ? it : nullptr;
}
}

}
