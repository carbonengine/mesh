// Copyright © 2026 CCP ehf.

#include "markerData.h"

#include <cmf/animationmarkers.h>
#include <cmf/bufferstreams.h>
#include <cmf/declutils.h>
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

constexpr float HALF = 0.5f;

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

bool CurveKey::operator==( const CurveKey& other ) const
{
	return time == other.time && value == other.value;
}

bool CurveKey::operator!=( const CurveKey& other ) const
{
	return !( *this == other );
}

bool Curve::operator==( const Curve& other ) const
{
	return name == other.name && interpolation == other.interpolation && keys == other.keys;
}

bool Curve::operator!=( const Curve& other ) const
{
	return !( *this == other );
}

bool Track::operator==( const Track& other ) const
{
	return name == other.name && markers == other.markers && ranges == other.ranges && curves == other.curves;
}

bool Track::operator!=( const Track& other ) const
{
	return !( *this == other );
}

bool BlendSettings::operator==( const BlendSettings& other ) const
{
	return time == other.time && curve == other.curve;
}

bool BlendSettings::operator!=( const BlendSettings& other ) const
{
	return !( *this == other );
}

bool AnimationEntry::operator==( const AnimationEntry& other ) const
{
	return animationName == other.animationName && tracks == other.tracks && blendIn == other.blendIn && blendOut == other.blendOut;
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

/** Converts a curve to the structure of a CAM file, with Float32 times and values. Returns false with an error if two
* keys have the same time. */
bool ToFileCurve( const Curve& curve, cmf::MemoryAllocator& allocator, cmf::cam::Curve& fileCurve, std::string& error )
{
	auto keys = curve.keys;
	std::stable_sort( keys.begin(), keys.end(), []( const CurveKey& a, const CurveKey& b ) { return a.time < b.time; } );
	const auto same = std::adjacent_find( keys.begin(), keys.end(), []( const CurveKey& a, const CurveKey& b ) { return a.time == b.time; } );
	if( same != keys.end() )
	{
		error = "Curve '" + curve.name + "' has two keys at " + std::to_string( same->time ) + " s";
		return false;
	}
	fileCurve.name = allocator.AllocateString( curve.name );
	fileCurve.curve.valueDimension = 1;
	fileCurve.curve.interpolation = curve.interpolation;
	fileCurve.curve.knotType = cmf::ElementType::Float32;
	fileCurve.curve.valueType = cmf::ElementType::Float32;
	fileCurve.curve.knotCount = static_cast<uint32_t>( keys.size() );
	fileCurve.curve.knots = allocator.AllocateSpan<uint8_t>( keys.size() * sizeof( float ) );
	fileCurve.curve.values = allocator.AllocateSpan<uint8_t>( keys.size() * sizeof( float ) );
	for( size_t k = 0; k < keys.size(); ++k )
	{
		std::memcpy( fileCurve.curve.knots.data() + k * sizeof( float ), &keys[k].time, sizeof( float ) );
		std::memcpy( fileCurve.curve.values.data() + k * sizeof( float ), &keys[k].value, sizeof( float ) );
	}
	return true;
}

/** Returns a stream reading the times or values of a curve of a CAM file as floats. */
cmf::ConstBufferElementStream<float> GetFloatStream( cmf::ElementType type, const cmf::Span<uint8_t>& data, uint32_t count )
{
	cmf::VertexElement element = {};
	element.type = type;
	element.elementCount = 1;
	return { element, data.data(), count, cmf::GetVertexElementSize( element ) };
}

/** Converts a curve of a CAM file, whose times and values may have any element type. */
Curve FromFileCurve( const cmf::cam::Curve& fileCurve )
{
	const auto& keys = fileCurve.curve;
	const auto times = GetFloatStream( keys.knotType, keys.knots, keys.knotCount );
	const auto values = GetFloatStream( keys.valueType, keys.values, keys.knotCount );
	Curve curve;
	curve.name = cmf::ToStdString( fileCurve.name );
	curve.interpolation = keys.interpolation;
	for( uint32_t k = 0; k < keys.knotCount; ++k )
	{
		curve.keys.push_back( { times[k], values[k] } );
	}
	return curve;
}

cmf::cam::BlendSettings ToFileBlendSettings( const BlendSettings& settings )
{
	cmf::cam::BlendSettings result;
	result.time = settings.time;
	result.curve = settings.curve;
	return result;
}

/** Converts the tracks and blend settings of an animation to the structures of a CAM file. Returns false with an error
* if a curve can't be saved. */
bool ToFileAnimation( const AnimationEntry& entry, cmf::MemoryAllocator& allocator, cmf::cam::AnimationMarkers& animation, std::string& error )
{
	animation.animationName = allocator.AllocateString( entry.animationName );
	animation.blendIn = ToFileBlendSettings( entry.blendIn );
	animation.blendOut = ToFileBlendSettings( entry.blendOut );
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
		for( const auto& curve : track.curves )
		{
			if( curve.keys.empty() )
			{
				continue;
			}
			cmf::cam::Curve fileCurve;
			if( !ToFileCurve( curve, allocator, fileCurve, error ) )
			{
				std::string prefix = "Animation '";
				prefix += entry.animationName;
				prefix += "': ";
				error.insert( 0, prefix );
				return false;
			}
			cmf::Modify( fileTrack.curves, allocator ).push_back( fileCurve );
		}
		cmf::Modify( animation.tracks, allocator ).push_back( fileTrack );
	}
	return true;
}

/** Converts the tracks and blend settings of an animation of a CAM file. */
AnimationEntry FromFileAnimation( const cmf::cam::AnimationMarkers& animation )
{
	AnimationEntry entry;
	entry.animationName = cmf::ToStdString( animation.animationName );
	entry.blendIn = { animation.blendIn.time, animation.blendIn.curve };
	entry.blendOut = { animation.blendOut.time, animation.blendOut.curve };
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
		for( const auto& curve : fileTrack.curves )
		{
			track.curves.push_back( FromFileCurve( curve ) );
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
		cmf::cam::AnimationMarkers animation;
		if( !ToFileAnimation( entry, allocator, animation, error ) )
		{
			return false;
		}
		cmf::Modify( markers.animations, allocator ).push_back( animation );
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

std::string MakeUniqueCurveName( const std::vector<Track>& tracks, const std::string& base )
{
	if( !HasCurve( tracks, base ) )
	{
		return base;
	}
	for( size_t number = 2;; ++number )
	{
		auto name = base + " " + std::to_string( number );
		if( !HasCurve( tracks, name ) )
		{
			return name;
		}
	}
}

bool HasCurve( const std::vector<Track>& tracks, const std::string& name )
{
	return std::any_of( tracks.begin(), tracks.end(), [&name]( const Track& track ) { return std::any_of( track.curves.begin(), track.curves.end(), [&name]( const Curve& curve ) { return curve.name == name; } ); } );
}

std::vector<std::string> CollectCurveNames( const MarkerData& data )
{
	std::set<std::string> names;
	ForEachTrack( data, [&names]( const Track& track ) {
		for( const auto& curve : track.curves )
		{
			names.insert( curve.name );
		}
	} );
	names.erase( "" );
	return { names.begin(), names.end() };
}

float EvaluateCurve( const Curve& curve, float time )
{
	// The last key at or before the time, and the first key after it
	const CurveKey* before = nullptr;
	const CurveKey* after = nullptr;
	for( const auto& key : curve.keys )
	{
		if( key.time <= time && ( before == nullptr || key.time >= before->time ) )
		{
			before = &key;
		}
		if( key.time > time && ( after == nullptr || key.time < after->time ) )
		{
			after = &key;
		}
	}
	if( before == nullptr )
	{
		return after != nullptr ? after->value : 0.f;
	}
	if( after == nullptr || curve.interpolation == cmf::Interpolation::Step )
	{
		return before->value;
	}
	const auto t = ( time - before->time ) / ( after->time - before->time );
	return before->value + ( after->value - before->value ) * t;
}

std::pair<float, float> GetCurveValueBounds( const Curve& curve )
{
	if( curve.keys.empty() )
	{
		return { 0.f, 1.f };
	}
	const auto [lowest, highest] = std::minmax_element( curve.keys.begin(), curve.keys.end(), []( const CurveKey& a, const CurveKey& b ) { return a.value < b.value; } );
	auto low = lowest->value;
	auto high = highest->value;
	if( high - low < 1.f )
	{
		const auto middle = ( low + high ) * HALF;
		low = middle - HALF;
		high = middle + HALF;
	}
	return { low, high };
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
