// Copyright © 2026 CCP ehf.

#include "markerData.h"
#include "testutils.h"

#include <cmf/animationmarkers.h>

#include <cstring>
#include <limits>
#include <utility>

namespace animmarkuptest
{
namespace
{

using animmarkup::MarkerData;
using animmarkup::Range;
using animmarkup::Track;

constexpr float STEP_TIME = 0.4f;
constexpr float LATE_TIME = 1.25f;
constexpr float LOUDNESS = 0.75f;
constexpr float SNAP_GRID = 0.1f;
constexpr float SNAP_THRESHOLD = 0.05f;

/** Markers of the Move animation with two tracks and of the Lift animation with one. */
MarkerData MakeMarkers()
{
	MarkerData data;
	data.cmfPath = CHARACTER_REFERENCE;
	Track feet;
	feet.name = "Feet";
	feet.markers.push_back( { STEP_TIME, "Footstep", "left", LOUDNESS } );
	feet.markers.push_back( { LATE_TIME, "Footstep", "right", 1.f } );
	feet.ranges.push_back( { 0.f, STEP_TIME, "Planted", "", 0.f } );
	Track empty;
	empty.name = "Empty";
	Track sounds;
	sounds.name = "Sounds";
	sounds.markers.push_back( { 0.f, "Grunt", "", 0.f } );
	// Sorted by name
	data.animations = { { networktest::LIFT_ANIMATION, { sounds } }, { networktest::MOVE_ANIMATION, { feet, empty } } };
	data.previewMeshes = { "res:/body.cmf", "res:/head.cmf" };
	data.otherMetadata = { { "author", "someone" } };
	return data;
}

/** Returns the tracks of the Move animation. */
std::vector<Track>& MoveTracks( MarkerData& data )
{
	return animmarkup::FindAnimation( data, networktest::MOVE_ANIMATION )->tracks;
}

const std::vector<Track>& MoveTracks( const MarkerData& data )
{
	return animmarkup::FindAnimation( data, networktest::MOVE_ANIMATION )->tracks;
}

MarkerData RoundTrip( const MarkerData& data, std::vector<std::string>* warnings = nullptr )
{
	std::vector<uint8_t> file;
	std::string error;
	EXPECT_TRUE( animmarkup::SaveMarkerData( data, file, error ) ) << error;
	MarkerData loaded;
	EXPECT_TRUE( animmarkup::LoadMarkerData( file.data(), file.size(), loaded, error, warnings ) ) << error;
	return loaded;
}

/** Returns the value of a metadata entry of a CAM file, or "(missing)". */
std::string FindMetadata( const std::vector<uint8_t>& file, const char* key )
{
	std::vector<uint64_t> aligned( file.size() / sizeof( uint64_t ) + 1 );
	std::memcpy( aligned.data(), file.data(), file.size() );
	if( !cmf::cam::ValidateFile( aligned.data(), file.size() ) )
	{
		return "(invalid)";
	}
	if( const auto* metadata = cmf::cam::GetMetadata( aligned.data() ) )
	{
		for( const auto& entry : metadata->entries )
		{
			if( cmf::ToStdStringView( entry.key ) == key )
			{
				return cmf::ToStdString( entry.value );
			}
		}
	}
	return "(missing)";
}

TEST( MarkerData, RoundTripThroughCamFiles )
{
	const auto data = MakeMarkers();
	std::vector<std::string> warnings;
	EXPECT_EQ( RoundTrip( data, &warnings ), data );
	EXPECT_TRUE( warnings.empty() );
}

TEST( MarkerData, PreviewMeshesAreAJsonArrayInTheMetadata )
{
	std::vector<uint8_t> file;
	std::string error;
	ASSERT_TRUE( animmarkup::SaveMarkerData( MakeMarkers(), file, error ) ) << error;
	EXPECT_EQ( FindMetadata( file, animmarkup::PREVIEW_MESHES_KEY ), R"(["res:/body.cmf","res:/head.cmf"])" );
}

TEST( MarkerData, FilesWithoutPreviewMeshesHaveNoMetadata )
{
	auto data = MakeMarkers();
	data.previewMeshes.clear();
	data.otherMetadata.clear();
	std::vector<uint8_t> file;
	std::string error;
	ASSERT_TRUE( animmarkup::SaveMarkerData( data, file, error ) ) << error;
	std::vector<uint64_t> aligned( file.size() / sizeof( uint64_t ) + 1 );
	std::memcpy( aligned.data(), file.data(), file.size() );
	EXPECT_EQ( cmf::cam::GetMetadata( aligned.data() ), nullptr );
}

TEST( MarkerData, InvalidPreviewMeshesAreKept )
{
	auto data = MakeMarkers();
	data.previewMeshes.clear();
	data.otherMetadata = { { animmarkup::PREVIEW_MESHES_KEY, "body.cmf;head.cmf" } };
	std::vector<std::string> warnings;
	const auto loaded = RoundTrip( data, &warnings );
	EXPECT_EQ( warnings.size(), 1u );
	EXPECT_TRUE( loaded.previewMeshes.empty() );
	ASSERT_TRUE( loaded.invalidPreviewMeshes.has_value() );
	EXPECT_EQ( *loaded.invalidPreviewMeshes, "body.cmf;head.cmf" );
	EXPECT_TRUE( loaded.otherMetadata.empty() );

	// Saved back unchanged
	const auto again = RoundTrip( loaded );
	EXPECT_EQ( again.invalidPreviewMeshes, loaded.invalidPreviewMeshes );
}

TEST( MarkerData, FilesAreSortedByTime )
{
	auto data = MakeMarkers();
	auto& feet = MoveTracks( data )[0];
	feet.markers = { { LATE_TIME, "b", "", 0.f }, { STEP_TIME, "a", "", 0.f }, { STEP_TIME, "a2", "", 0.f } };
	feet.ranges = { { LATE_TIME, LATE_TIME, "late", "", 0.f }, { 0.f, 1.f, "early", "", 0.f } };
	const auto loaded = RoundTrip( data );
	const auto& markers = MoveTracks( loaded )[0].markers;
	ASSERT_EQ( markers.size(), 3u );
	EXPECT_EQ( markers[0].name, "a" );
	EXPECT_EQ( markers[1].name, "a2" ) << "markers at the same time keep their order";
	EXPECT_EQ( markers[2].name, "b" );
	EXPECT_EQ( MoveTracks( loaded )[0].ranges[0].name, "early" );
}

TEST( MarkerData, IncompleteMarkersCantBeSaved )
{
	const auto expectError = []( const MarkerData& data ) {
		std::vector<uint8_t> file;
		std::string error;
		EXPECT_FALSE( animmarkup::SaveMarkerData( data, file, error ) );
		EXPECT_FALSE( error.empty() );
		EXPECT_TRUE( file.empty() );
	};
	auto data = MakeMarkers();
	data.cmfPath.clear();
	expectError( data );
	data = MakeMarkers();
	data.animations[0].animationName = networktest::MOVE_ANIMATION;
	expectError( data );
	data = MakeMarkers();
	data.animations[0].animationName.clear();
	expectError( data );
}

TEST( MarkerData, FilesWithoutAnimationsAreSaved )
{
	MarkerData data;
	data.cmfPath = CHARACTER_REFERENCE;
	EXPECT_EQ( RoundTrip( data ), data );
}

TEST( MarkerData, AnimationsAreFoundByName )
{
	auto data = MakeMarkers();
	EXPECT_EQ( animmarkup::FindAnimation( data, networktest::LIFT_ANIMATION ), data.animations.data() );
	EXPECT_EQ( animmarkup::FindAnimation( std::as_const( data ), networktest::MOVE_ANIMATION ), &data.animations[1] );
	EXPECT_EQ( animmarkup::FindAnimation( data, "Unknown" ), nullptr );
}

TEST( MarkerData, InvalidFilesAreErrors )
{
	const std::vector<uint8_t> file( 64, 0 );
	MarkerData data;
	std::string error;
	EXPECT_FALSE( animmarkup::LoadMarkerData( file.data(), file.size(), data, error ) );
	EXPECT_FALSE( error.empty() );
}

TEST( MarkerData, FilesAreWrittenAndRead )
{
	const TemporaryDirectory directory;
	const auto path = directory.GetPath() / "walk.cam";
	const auto data = MakeMarkers();
	std::string error;
	ASSERT_TRUE( animmarkup::SaveMarkerFile( path, data, error ) ) << error;
	MarkerData loaded;
	ASSERT_TRUE( animmarkup::LoadMarkerFile( path, loaded, error ) ) << error;
	EXPECT_EQ( loaded, data );
	EXPECT_FALSE( animmarkup::LoadMarkerFile( directory.GetPath() / "missing.cam", loaded, error ) );
}

TEST( MarkerData, NamesAreCollectedForSuggestions )
{
	auto data = MakeMarkers();
	MoveTracks( data )[1].markers.push_back( { 0.f, "Clap", "hands", 0.f } );
	// Names of all animations are suggested
	EXPECT_EQ( animmarkup::CollectMarkerNames( data ), ( std::vector<std::string>{ "Clap", "Footstep", "Grunt" } ) );
	EXPECT_EQ( animmarkup::CollectRangeNames( data ), ( std::vector<std::string>{ "Planted" } ) );
	EXPECT_EQ( animmarkup::CollectStringArguments( data ), ( std::vector<std::string>{ "hands", "left", "right" } ) );
}

TEST( MarkerData, TrackNamesAreMadeUnique )
{
	auto data = MakeMarkers();
	auto& tracks = MoveTracks( data );
	EXPECT_EQ( animmarkup::MakeUniqueTrackName( tracks, "Track" ), "Track" );
	EXPECT_EQ( animmarkup::MakeUniqueTrackName( tracks, "Feet" ), "Feet 2" );
	EXPECT_EQ( animmarkup::MakeUniqueTrackName( tracks, "Sounds" ), "Sounds" ) << "only the tracks of the animation count";
	tracks.push_back( { "Feet 2", {}, {} } );
	EXPECT_EQ( animmarkup::MakeUniqueTrackName( tracks, "Feet" ), "Feet 3" );
}

TEST( MarkerData, OverlappingRangesGetDifferentRows )
{
	const std::vector<Range> ranges = {
		{ 2.f, 3.f, "c", "", 0.f },
		{ 0.f, 1.f, "a", "", 0.f },
		{ 0.5f, 2.f, "b", "", 0.f },
		{ 1.f, 1.f, "touching", "", 0.f },
		{ 3.5f, 4.f, "d", "", 0.f },
	};
	uint32_t rowCount = 0;
	const auto rows = animmarkup::AssignRangeRows( ranges, rowCount );
	EXPECT_EQ( rows, ( std::vector<uint32_t>{ 0, 0, 1, 2, 0 } ) );
	EXPECT_EQ( rowCount, 3u );

	EXPECT_TRUE( animmarkup::AssignRangeRows( {}, rowCount ).empty() );
	EXPECT_EQ( rowCount, 1u ) << "a lane always has a row";
}

TEST( MarkerData, TimesSnapToTargetsThenToTheGrid )
{
	EXPECT_FLOAT_EQ( animmarkup::SnapTime( 0.43f, SNAP_GRID, {}, SNAP_THRESHOLD ), 0.4f );
	EXPECT_FLOAT_EQ( animmarkup::SnapTime( 0.43f, SNAP_GRID, { 0.47f }, SNAP_THRESHOLD ), 0.47f );
	EXPECT_FLOAT_EQ( animmarkup::SnapTime( 0.43f, SNAP_GRID, { 0.6f, 0.45f, 0.42f }, SNAP_THRESHOLD ), 0.42f ) << "the closest target wins";
	EXPECT_FLOAT_EQ( animmarkup::SnapTime( 0.43f, 0.f, {}, SNAP_THRESHOLD ), 0.43f );
	EXPECT_FLOAT_EQ( animmarkup::SnapTime( -0.3f, SNAP_GRID, {}, SNAP_THRESHOLD ), 0.f );
}

}
}
