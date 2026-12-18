// Copyright © 2026 CCP ehf.

#include "markerData.h"

#include <cmf/animationmarkers.h>
#include <cmf/memallocator.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <numeric>
#include <set>
#include <utility>

namespace animmarkup
{
namespace
{

/** Returns the preview meshes as the text of their metadata entry. */
std::string PreviewMeshesToJson( const std::vector<std::string>& meshes )
{
	return nlohmann::json( meshes ).dump();
}

/** Reads the text of the preview meshes metadata entry. Returns false if it is not a JSON array of strings. */
bool PreviewMeshesFromJson( const std::string& text, std::vector<std::string>& meshes )
{
	const auto json = nlohmann::json::parse( text, nullptr, false );
	if( json.is_discarded() || !json.is_array() )
	{
		return false;
	}
	std::vector<std::string> result;
	for( const auto& mesh : json )
	{
		if( !mesh.is_string() )
		{
			return false;
		}
		result.push_back( mesh.get<std::string>() );
	}
	meshes = std::move( result );
	return true;
}

}

bool Marker::operator==( const Marker& other ) const
{
	return time == other.time && name == other.name && stringArgument == other.stringArgument && numericArgument == other.numericArgument;
}

bool Marker::operator!=( const Marker& other ) const
{
	return !( *this == other );
}

bool Range::operator==( const Range& other ) const
{
	return beginTime == other.beginTime && endTime == other.endTime && name == other.name && stringArgument == other.stringArgument && numericArgument == other.numericArgument;
}

bool Range::operator!=( const Range& other ) const
{
	return !( *this == other );
}

bool Track::operator==( const Track& other ) const
{
	return name == other.name && markers == other.markers && ranges == other.ranges;
}

bool Track::operator!=( const Track& other ) const
{
	return !( *this == other );
}

bool AnimationEntry::operator==( const AnimationEntry& other ) const
{
	return animationName == other.animationName && tracks == other.tracks;
}

bool AnimationEntry::operator!=( const AnimationEntry& other ) const
{
	return !( *this == other );
}

bool MarkerData::operator==( const MarkerData& other ) const
{
	return cmfPath == other.cmfPath && animations == other.animations && previewMeshes == other.previewMeshes && invalidPreviewMeshes == other.invalidPreviewMeshes && otherMetadata == other.otherMetadata;
}

bool MarkerData::operator!=( const MarkerData& other ) const
{
	return !( *this == other );
}

const AnimationEntry* FindAnimation( const MarkerData& data, const std::string& animationName )
{
	const auto it = std::find_if( data.animations.begin(), data.animations.end(), [&animationName]( const AnimationEntry& entry ) { return entry.animationName == animationName; } );
	return it != data.animations.end() ? &*it : nullptr;
}

AnimationEntry* FindAnimation( MarkerData& data, const std::string& animationName )
{
	return const_cast<AnimationEntry*>( FindAnimation( std::as_const( data ), animationName ) ); // NOLINT(cppcoreguidelines-pro-type-const-cast): shares the lookup with the const overload
}

namespace
{

/** Converts the tracks of an animation to the structures of a CAM file. */
cmf::cam::AnimationMarkers ToFileAnimation( const AnimationEntry& entry, cmf::MemoryAllocator& allocator )
{
	cmf::cam::AnimationMarkers animation;
	animation.animationName = allocator.AllocateString( entry.animationName );
	for( const auto& track : entry.tracks )
	{
		cmf::cam::Track fileTrack;
		fileTrack.name = allocator.AllocateString( track.name );
		for( const auto& marker : track.markers )
		{
			cmf::cam::Marker fileMarker;
			fileMarker.time = marker.time;
			fileMarker.name = allocator.AllocateString( marker.name );
			fileMarker.stringArgument = allocator.AllocateString( marker.stringArgument );
			fileMarker.numericArgument = marker.numericArgument;
			cmf::Modify( fileTrack.markers, allocator ).push_back( fileMarker );
		}
		for( const auto& range : track.ranges )
		{
			cmf::cam::MarkerRange fileRange;
			fileRange.beginTime = range.beginTime;
			fileRange.endTime = range.endTime;
			fileRange.name = allocator.AllocateString( range.name );
			fileRange.stringArgument = allocator.AllocateString( range.stringArgument );
			fileRange.numericArgument = range.numericArgument;
			cmf::Modify( fileTrack.ranges, allocator ).push_back( fileRange );
		}
		cmf::Modify( animation.tracks, allocator ).push_back( fileTrack );
	}
	return animation;
}

/** Converts the tracks of an animation of a CAM file. */
AnimationEntry FromFileAnimation( const cmf::cam::AnimationMarkers& animation )
{
	AnimationEntry entry;
	entry.animationName = cmf::ToStdString( animation.animationName );
	for( const auto& fileTrack : animation.tracks )
	{
		Track track;
		track.name = cmf::ToStdString( fileTrack.name );
		for( const auto& marker : fileTrack.markers )
		{
			track.markers.push_back( { marker.time, cmf::ToStdString( marker.name ), cmf::ToStdString( marker.stringArgument ), marker.numericArgument } );
		}
		for( const auto& range : fileTrack.ranges )
		{
			track.ranges.push_back( { range.beginTime, range.endTime, cmf::ToStdString( range.name ), cmf::ToStdString( range.stringArgument ), range.numericArgument } );
		}
		entry.tracks.push_back( std::move( track ) );
	}
	return entry;
}

}

bool SaveMarkerData( const MarkerData& data, std::vector<uint8_t>& file, std::string& error )
{
	cmf::MemoryAllocator allocator;
	cmf::cam::MarkerFile markers;
	markers.cmfPath = allocator.AllocateString( data.cmfPath );
	for( const auto& entry : data.animations )
	{
		cmf::Modify( markers.animations, allocator ).push_back( ToFileAnimation( entry, allocator ) );
	}

	cmf::Metadata metadata;
	for( const auto& [key, value] : data.otherMetadata )
	{
		cmf::Modify( metadata.entries, allocator ).push_back( { allocator.AllocateString( key ), allocator.AllocateString( value ) } );
	}
	if( data.invalidPreviewMeshes )
	{
		cmf::Modify( metadata.entries, allocator ).push_back( { allocator.AllocateString( PREVIEW_MESHES_KEY ), allocator.AllocateString( *data.invalidPreviewMeshes ) } );
	}
	else if( !data.previewMeshes.empty() )
	{
		cmf::Modify( metadata.entries, allocator ).push_back( { allocator.AllocateString( PREVIEW_MESHES_KEY ), allocator.AllocateString( PreviewMeshesToJson( data.previewMeshes ) ) } );
	}

	const auto result = cmf::SaveAnimationMarkers( markers, file, metadata.entries.empty() ? nullptr : &metadata );
	if( !result )
	{
		error = result.error;
		return false;
	}
	return true;
}

bool LoadMarkerData( const void* file, size_t size, MarkerData& data, std::string& error, std::vector<std::string>* warnings )
{
	// The file is read in place, which needs 8 byte alignment
	std::vector<uint64_t> aligned( ( size + sizeof( uint64_t ) - 1 ) / sizeof( uint64_t ) );
	if( size > 0 )
	{
		std::memcpy( aligned.data(), file, size );
	}
	const auto result = cmf::cam::ValidateFile( aligned.data(), size );
	if( !result )
	{
		error = result.error;
		return false;
	}
	const auto& markers = cmf::cam::GetMarkerFile( aligned.data() );
	MarkerData loaded;
	loaded.cmfPath = cmf::ToStdString( markers.cmfPath );
	// Files store the animations sorted by name
	for( const auto& animation : markers.animations )
	{
		loaded.animations.push_back( FromFileAnimation( animation ) );
	}
	if( const auto* metadata = cmf::cam::GetMetadata( aligned.data() ) )
	{
		for( const auto& entry : metadata->entries )
		{
			auto key = cmf::ToStdString( entry.key );
			auto value = cmf::ToStdString( entry.value );
			if( key != PREVIEW_MESHES_KEY )
			{
				loaded.otherMetadata.emplace_back( std::move( key ), std::move( value ) );
			}
			else if( !PreviewMeshesFromJson( value, loaded.previewMeshes ) )
			{
				if( warnings != nullptr )
				{
					warnings->push_back( std::string( "The preview meshes in the metadata are not a JSON array of strings. They are kept unchanged until the preview meshes are set: " ) + value );
				}
				loaded.invalidPreviewMeshes = std::move( value );
			}
		}
	}
	data = std::move( loaded );
	return true;
}

bool SaveMarkerFile( const std::filesystem::path& path, const MarkerData& data, std::string& error )
{
	std::vector<uint8_t> file;
	if( !SaveMarkerData( data, file, error ) )
	{
		return false;
	}
	std::ofstream stream( path, std::ios::binary | std::ios::trunc );
	if( stream )
	{
		stream.write( reinterpret_cast<const char*>( file.data() ), static_cast<std::streamsize>( file.size() ) ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): streams write chars
	}
	if( !stream )
	{
		error = "Cannot write '" + path.u8string() + "'";
		return false;
	}
	return true;
}

bool LoadMarkerFile( const std::filesystem::path& path, MarkerData& data, std::string& error, std::vector<std::string>* warnings )
{
	std::ifstream stream( path, std::ios::binary );
	if( !stream )
	{
		error = "Cannot open '" + path.u8string() + "'";
		return false;
	}
	const std::vector<uint8_t> bytes( ( std::istreambuf_iterator<char>( stream ) ), std::istreambuf_iterator<char>() );
	if( !LoadMarkerData( bytes.data(), bytes.size(), data, error, warnings ) )
	{
		error = "'" + path.u8string() + "' is not a valid CAM file: " + error;
		return false;
	}
	return true;
}

namespace
{

/** Calls a function with every track of every animation. */
template <typename Function>
void ForEachTrack( const MarkerData& data, const Function& function )
{
	for( const auto& entry : data.animations )
	{
		for( const auto& track : entry.tracks )
		{
			function( track );
		}
	}
}

}

std::vector<std::string> CollectMarkerNames( const MarkerData& data )
{
	std::set<std::string> names;
	ForEachTrack( data, [&names]( const Track& track ) {
		for( const auto& marker : track.markers )
		{
			names.insert( marker.name );
		}
	} );
	names.erase( "" );
	return { names.begin(), names.end() };
}

std::vector<std::string> CollectRangeNames( const MarkerData& data )
{
	std::set<std::string> names;
	ForEachTrack( data, [&names]( const Track& track ) {
		for( const auto& range : track.ranges )
		{
			names.insert( range.name );
		}
	} );
	names.erase( "" );
	return { names.begin(), names.end() };
}

std::vector<std::string> CollectStringArguments( const MarkerData& data )
{
	std::set<std::string> arguments;
	ForEachTrack( data, [&arguments]( const Track& track ) {
		for( const auto& marker : track.markers )
		{
			arguments.insert( marker.stringArgument );
		}
		for( const auto& range : track.ranges )
		{
			arguments.insert( range.stringArgument );
		}
	} );
	arguments.erase( "" );
	return { arguments.begin(), arguments.end() };
}

std::string MakeUniqueTrackName( const std::vector<Track>& tracks, const std::string& base )
{
	const auto taken = [&tracks]( const std::string& name ) {
		return std::any_of( tracks.begin(), tracks.end(), [&name]( const Track& track ) { return track.name == name; } );
	};
	if( !taken( base ) )
	{
		return base;
	}
	for( size_t number = 2;; ++number )
	{
		auto name = base + " " + std::to_string( number );
		if( !taken( name ) )
		{
			return name;
		}
	}
}

std::vector<uint32_t> AssignRangeRows( const std::vector<Range>& ranges, uint32_t& rowCount )
{
	std::vector<size_t> order( ranges.size() );
	std::iota( order.begin(), order.end(), size_t{ 0 } );
	std::stable_sort( order.begin(), order.end(), [&ranges]( size_t a, size_t b ) { return ranges[a].beginTime < ranges[b].beginTime; } );
	std::vector<uint32_t> rows( ranges.size(), 0 );
	// End time of the last range of every row
	std::vector<float> rowEnds;
	for( const auto index : order )
	{
		const auto& range = ranges[index];
		// Ranges include both ends, so a range that begins where another ends overlaps it
		const auto free = std::find_if( rowEnds.begin(), rowEnds.end(), [&range]( float end ) { return range.beginTime > end; } );
		const auto row = static_cast<uint32_t>( std::distance( rowEnds.begin(), free ) );
		if( free == rowEnds.end() )
		{
			rowEnds.push_back( range.endTime );
		}
		else
		{
			*free = range.endTime;
		}
		rows[index] = row;
	}
	rowCount = static_cast<uint32_t>( std::max<size_t>( rowEnds.size(), 1 ) );
	return rows;
}

float SnapTime( float time, float gridStep, const std::vector<float>& targets, float threshold )
{
	float best = time;
	float bestDistance = threshold;
	bool snapped = false;
	for( const auto target : targets )
	{
		const auto distance = std::abs( target - time );
		if( distance <= bestDistance )
		{
			best = target;
			bestDistance = distance;
			snapped = true;
		}
	}
	if( !snapped && gridStep > 0.f )
	{
		best = std::round( time / gridStep ) * gridStep;
	}
	return std::max( best, 0.f );
}

}
