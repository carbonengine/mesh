// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"

#include "cmf/animationmarkers.h"
#include "cmf/memallocator.h"

#include <cmath>
#include <cstddef>
#include <cstring>
#include <functional>
#include <limits>
#include <string>
#include <vector>

namespace
{

// NOLINTBEGIN(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers): marker times and arguments are arbitrary test values

constexpr const char* CMF_PATH = "res:/characters/hero.cmf";
constexpr const char* ANIMATION_NAME = "Walk";
constexpr const char* OTHER_ANIMATION_NAME = "Idle";

/** Markers of a Walk animation with two tracks and of an Idle animation with one, built with a MemoryAllocator, and
* metadata for the file. The animations are out of order, the markers and ranges of the first track of Walk are out of
* order, and two of its markers share a time. */
struct TestMarkers
{
	cmf::MemoryAllocator allocator;
	cmf::cam::MarkerFile markers;
	cmf::Metadata metadata;

	TestMarkers()
	{
		markers.cmfPath = allocator.AllocateString( CMF_PATH );

		cmf::cam::AnimationMarkers walk;
		walk.animationName = allocator.AllocateString( ANIMATION_NAME );
		cmf::cam::Track feet;
		feet.name = allocator.AllocateString( "Feet" );
		cmf::Modify( feet.markers, allocator ) = std::vector<cmf::cam::Marker>{ MakeMarker( "RightFoot", 1.4f, "heavy", 0.5f ), MakeMarker( "LeftFoot", 0.4f, "", 0.f ), MakeMarker( "Dust", 0.4f, "small", 2.f ) };
		cmf::Modify( feet.ranges, allocator ) = std::vector<cmf::cam::MarkerRange>{ MakeRange( "Airborne", 1.6f, 1.8f, "", 0.f ), MakeRange( "Grounded", 0.6f, 1.2f, "stone", 0.1f ) };
		cmf::Modify( walk.tracks, allocator ).push_back( feet );
		cmf::cam::Track empty;
		empty.name = allocator.AllocateString( "Empty" );
		cmf::Modify( walk.tracks, allocator ).push_back( empty );
		cmf::Modify( markers.animations, allocator ).push_back( walk );

		cmf::cam::AnimationMarkers idle;
		idle.animationName = allocator.AllocateString( OTHER_ANIMATION_NAME );
		cmf::cam::Track sounds;
		sounds.name = allocator.AllocateString( "Sounds" );
		cmf::Modify( sounds.markers, allocator ).push_back( MakeMarker( "Breath", 0.2f, "", 0.f ) );
		cmf::Modify( idle.tracks, allocator ).push_back( sounds );
		cmf::Modify( markers.animations, allocator ).push_back( idle );

		AddMetadata( "author", "test" );
	}

	TestMarkers( const TestMarkers& ) = delete;
	TestMarkers( TestMarkers&& ) = delete;
	TestMarkers& operator=( const TestMarkers& ) = delete;
	TestMarkers& operator=( TestMarkers&& ) = delete;
	~TestMarkers() = default;

	/** Returns the markers of the Walk animation, the first one before saving. */
	cmf::cam::AnimationMarkers& Walk()
	{
		return markers.animations[0];
	}

	[[nodiscard]] const cmf::cam::AnimationMarkers& Walk() const
	{
		return markers.animations[0];
	}

	void AddMetadata( const char* key, const char* value )
	{
		cmf::MetadataEntry entry;
		entry.key = allocator.AllocateString( key );
		entry.value = allocator.AllocateString( value );
		cmf::Modify( metadata.entries, allocator ).push_back( entry );
	}

	cmf::cam::Marker MakeMarker( const char* name, float time, const char* stringArgument, float numericArgument )
	{
		cmf::cam::Marker marker;
		marker.name = allocator.AllocateString( name );
		marker.time = time;
		marker.stringArgument = allocator.AllocateString( stringArgument );
		marker.numericArgument = numericArgument;
		return marker;
	}

	cmf::cam::MarkerRange MakeRange( const char* name, float beginTime, float endTime, const char* stringArgument, float numericArgument )
	{
		cmf::cam::MarkerRange range;
		range.name = allocator.AllocateString( name );
		range.beginTime = beginTime;
		range.endTime = endTime;
		range.stringArgument = allocator.AllocateString( stringArgument );
		range.numericArgument = numericArgument;
		return range;
	}

	/** Returns the markers saved as a CAM file with the metadata. */
	[[nodiscard]] std::vector<uint8_t> Save() const
	{
		std::vector<uint8_t> file;
		const auto result = cmf::SaveAnimationMarkers( markers, file, &metadata );
		EXPECT_TRUE( result ) << result.error;
		return file;
	}
};

cmf::cam::Header& GetHeader( std::vector<uint8_t>& file )
{
	return *reinterpret_cast<cmf::cam::Header*>( file.data() ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): test access to the file header
}

cmf::cam::MarkerFile& GetMarkerFile( std::vector<uint8_t>& file )
{
	return *reinterpret_cast<cmf::cam::MarkerFile*>( file.data() + GetHeader( file ).sections[0].offset ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): test access to the markers section
}

// Returns the markers of the Walk animation in a saved file, where it is the second animation
cmf::cam::AnimationMarkers& GetWalk( std::vector<uint8_t>& file )
{
	return GetMarkerFile( file ).animations[1];
}

void UpdateCrc( std::vector<uint8_t>& file )
{
	constexpr size_t crcEnd = offsetof( cmf::cam::Header, crc32 ) + sizeof( cmf::cam::Header::crc32 );
	GetHeader( file ).crc32 = cmf::ComputeCrc32( file.data() + crcEnd, file.size() - crcEnd );
}

// Modifies a saved file, fixes its CRC and expects validation to fail with an error containing the given text
void ExpectInvalid( const std::function<void( std::vector<uint8_t>& )>& modify, const std::string& error )
{
	const TestMarkers test;
	auto file = test.Save();
	ASSERT_TRUE( cmf::cam::ValidateFile( file.data(), file.size() ) );
	modify( file );
	UpdateCrc( file );
	const auto result = cmf::cam::ValidateFile( file.data(), file.size() );
	EXPECT_FALSE( result );
	EXPECT_NE( result.error.find( error ), std::string::npos ) << result.error;
}

// Expects SaveAnimationMarkers to fail with an error containing the given text and to leave the file unchanged
void ExpectSaveError( const std::function<void( TestMarkers& )>& modify, const std::string& error )
{
	TestMarkers test;
	modify( test );
	std::vector<uint8_t> file = { 1, 2, 3 };
	const auto result = cmf::SaveAnimationMarkers( test.markers, file, &test.metadata );
	EXPECT_FALSE( result );
	EXPECT_NE( result.error.find( error ), std::string::npos ) << result.error;
	EXPECT_EQ( file, ( std::vector<uint8_t>{ 1, 2, 3 } ) );
}

TEST( AnimationMarkers, SavedFileIsValid )
{
	const TestMarkers test;
	const auto file = test.Save();
	const auto result = cmf::cam::ValidateFile( file.data(), file.size() );
	EXPECT_TRUE( result ) << result.error;
}

TEST( AnimationMarkers, RoundTrip )
{
	const TestMarkers test;
	const auto file = test.Save();
	ASSERT_TRUE( cmf::cam::ValidateFile( file.data(), file.size() ) );
	const auto& markers = cmf::cam::GetMarkerFile( file.data() );
	EXPECT_EQ( cmf::ToStdStringView( markers.cmfPath ), CMF_PATH );
	// Sorted by name
	ASSERT_EQ( markers.animations.size(), 2u );
	const auto& idle = markers.animations[0];
	EXPECT_EQ( cmf::ToStdStringView( idle.animationName ), OTHER_ANIMATION_NAME );
	ASSERT_EQ( idle.tracks.size(), 1u );
	EXPECT_EQ( cmf::ToStdStringView( idle.tracks[0].name ), "Sounds" );
	ASSERT_EQ( idle.tracks[0].markers.size(), 1u );
	EXPECT_EQ( cmf::ToStdStringView( idle.tracks[0].markers[0].name ), "Breath" );

	const auto& walk = markers.animations[1];
	EXPECT_EQ( cmf::ToStdStringView( walk.animationName ), ANIMATION_NAME );
	ASSERT_EQ( walk.tracks.size(), 2u );
	const auto& feet = walk.tracks[0];
	EXPECT_EQ( cmf::ToStdStringView( feet.name ), "Feet" );
	ASSERT_EQ( feet.markers.size(), 3u );
	// Sorted by time; equal times keep their order
	EXPECT_EQ( cmf::ToStdStringView( feet.markers[0].name ), "LeftFoot" );
	EXPECT_EQ( cmf::ToStdStringView( feet.markers[1].name ), "Dust" );
	EXPECT_EQ( cmf::ToStdStringView( feet.markers[2].name ), "RightFoot" );
	EXPECT_FLOAT_EQ( feet.markers[1].time, 0.4f );
	EXPECT_EQ( cmf::ToStdStringView( feet.markers[1].stringArgument ), "small" );
	EXPECT_FLOAT_EQ( feet.markers[1].numericArgument, 2.f );
	EXPECT_FLOAT_EQ( feet.markers[2].time, 1.4f );
	EXPECT_EQ( cmf::ToStdStringView( feet.markers[2].stringArgument ), "heavy" );
	EXPECT_FLOAT_EQ( feet.markers[2].numericArgument, 0.5f );

	ASSERT_EQ( feet.ranges.size(), 2u );
	EXPECT_EQ( cmf::ToStdStringView( feet.ranges[0].name ), "Grounded" );
	EXPECT_FLOAT_EQ( feet.ranges[0].beginTime, 0.6f );
	EXPECT_FLOAT_EQ( feet.ranges[0].endTime, 1.2f );
	EXPECT_EQ( cmf::ToStdStringView( feet.ranges[0].stringArgument ), "stone" );
	EXPECT_FLOAT_EQ( feet.ranges[0].numericArgument, 0.1f );
	EXPECT_EQ( cmf::ToStdStringView( feet.ranges[1].name ), "Airborne" );

	EXPECT_EQ( cmf::ToStdStringView( walk.tracks[1].name ), "Empty" );
	EXPECT_TRUE( walk.tracks[1].markers.empty() );
	EXPECT_TRUE( walk.tracks[1].ranges.empty() );

	const auto* metadata = cmf::cam::GetMetadata( file.data() );
	ASSERT_NE( metadata, nullptr );
	ASSERT_EQ( metadata->entries.size(), 1u );
	EXPECT_EQ( cmf::ToStdStringView( metadata->entries[0].key ), "author" );
	EXPECT_EQ( cmf::ToStdStringView( metadata->entries[0].value ), "test" );
}

TEST( AnimationMarkers, FindAnimationMarkers )
{
	const TestMarkers test;
	const auto file = test.Save();
	ASSERT_TRUE( cmf::cam::ValidateFile( file.data(), file.size() ) );
	const auto& markers = cmf::cam::GetMarkerFile( file.data() );
	EXPECT_EQ( cmf::cam::FindAnimationMarkers( markers, ANIMATION_NAME ), &markers.animations[1] );
	EXPECT_EQ( cmf::cam::FindAnimationMarkers( markers, OTHER_ANIMATION_NAME ), markers.animations.data() );
	EXPECT_EQ( cmf::cam::FindAnimationMarkers( markers, "Run" ), nullptr );
	EXPECT_EQ( cmf::cam::FindAnimationMarkers( markers, "" ), nullptr );
	EXPECT_EQ( cmf::cam::FindAnimationMarkers( markers, "Wal" ), nullptr );
}

TEST( AnimationMarkers, SaveDoesNotModifyTheMarkers )
{
	const TestMarkers test;
	static_cast<void>( test.Save() );
	EXPECT_EQ( cmf::ToStdStringView( test.markers.animations[0].animationName ), ANIMATION_NAME );
	EXPECT_EQ( cmf::ToStdStringView( test.Walk().tracks[0].markers[0].name ), "RightFoot" );
	EXPECT_EQ( cmf::ToStdStringView( test.Walk().tracks[0].ranges[0].name ), "Airborne" );
}

TEST( AnimationMarkers, FileWithoutAnimationsOrMetadata )
{
	cmf::MemoryAllocator allocator;
	cmf::cam::MarkerFile markers;
	markers.cmfPath = allocator.AllocateString( CMF_PATH );
	std::vector<uint8_t> file;
	const auto result = cmf::SaveAnimationMarkers( markers, file );
	ASSERT_TRUE( result ) << result.error;
	ASSERT_TRUE( cmf::cam::ValidateFile( file.data(), file.size() ) );
	EXPECT_TRUE( cmf::cam::GetMarkerFile( file.data() ).animations.empty() );
	EXPECT_EQ( cmf::cam::FindAnimationMarkers( cmf::cam::GetMarkerFile( file.data() ), ANIMATION_NAME ), nullptr );
	EXPECT_EQ( cmf::cam::GetMetadata( file.data() ), nullptr );
}

TEST( AnimationMarkers, ZeroLengthRangeIsValid )
{
	TestMarkers test;
	cmf::Modify( test.Walk().tracks[1].ranges, test.allocator ).push_back( test.MakeRange( "Instant", 0.5f, 0.5f, "", 0.f ) );
	const auto file = test.Save();
	EXPECT_TRUE( cmf::cam::ValidateFile( file.data(), file.size() ) );
}

TEST( AnimationMarkers, SaveRejectsInvalidMarkers )
{
	constexpr float nan = std::numeric_limits<float>::quiet_NaN();
	constexpr float infinity = std::numeric_limits<float>::infinity();
	ExpectSaveError( []( TestMarkers& t ) { t.markers.cmfPath = {}; }, "CMF path" );
	ExpectSaveError( []( TestMarkers& t ) { t.Walk().animationName = {}; }, "animation name" );
	ExpectSaveError( []( TestMarkers& t ) { t.markers.animations[1].animationName = t.Walk().animationName; }, "more than once" );
	ExpectSaveError( []( TestMarkers& t ) { t.Walk().tracks[0].markers[1].time = -0.1f; }, "Track 0 marker 1" );
	ExpectSaveError( []( TestMarkers& t ) { t.Walk().tracks[0].markers[0].time = nan; }, "Track 0 marker 0" );
	ExpectSaveError( []( TestMarkers& t ) { t.Walk().tracks[0].ranges[0].endTime = infinity; }, "Track 0 range 0" );
	ExpectSaveError( []( TestMarkers& t ) { t.Walk().tracks[0].ranges[1].beginTime = -1.f; }, "Track 0 range 1" );
	ExpectSaveError( []( TestMarkers& t ) { t.Walk().tracks[0].ranges[1].endTime = 0.5f; }, "ends before it begins" );
	ExpectSaveError( []( TestMarkers& t ) { t.AddMetadata( "", "value" ); }, "metadata" );
	ExpectSaveError( []( TestMarkers& t ) { t.AddMetadata( "author", "other" ); }, "metadata" );
}

TEST( AnimationMarkers, ValidateRejectsBrokenContainers )
{
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetHeader( file ).signature = 0; }, "signature" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetHeader( file ).version = 2; }, "version 2" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetHeader( file ).sections[0].type = cmf::cam::SectionType::Metadata; }, "first section" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetHeader( file ).sections[1].type = cmf::cam::SectionType::Markers; }, "section type" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetHeader( file ).sections[0].offset += 1; }, "section bounds" );

	const TestMarkers test;
	auto file = test.Save();
	EXPECT_FALSE( cmf::cam::ValidateFile( file.data(), sizeof( cmf::cam::Header ) - 1 ) );
	file[file.size() - 1] ^= 1;
	const auto result = cmf::cam::ValidateFile( file.data(), file.size() );
	EXPECT_FALSE( result );
	EXPECT_NE( result.error.find( "CRC" ), std::string::npos ) << result.error;
}

TEST( AnimationMarkers, ValidateRejectsInvalidContents )
{
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetMarkerFile( file ).cmfPath.byteSize = 0; }, "CMF path" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetWalk( file ).animationName.byteSize = 0; }, "animation name" );
	// Walk becomes Aalk, which sorts before Idle
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetWalk( file ).animationName[0] = 'A'; }, "sorted by name" );
	// Idle becomes Walk
	ExpectInvalid( []( std::vector<uint8_t>& file ) { std::memcpy( GetMarkerFile( file ).animations[0].animationName.data(), ANIMATION_NAME, std::strlen( ANIMATION_NAME ) ); }, "more than once" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetMarkerFile( file ).animations.byteSize += sizeof( cmf::cam::AnimationMarkers ) * 100; }, "Invalid marker data" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetWalk( file ).tracks.byteSize += sizeof( cmf::cam::Track ) * 100; }, "Invalid marker data" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetWalk( file ).tracks[0].markers[0].time = -1.f; }, "Track 0 marker 0" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetWalk( file ).tracks[0].markers[1].time = std::nanf( "" ); }, "Track 0 marker 1" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetWalk( file ).tracks[0].markers[2].time = 0.1f; }, "sorted by time" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetWalk( file ).tracks[0].ranges[0].endTime = 0.5f; }, "ends before it begins" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetWalk( file ).tracks[0].ranges[1].beginTime = -1.f; }, "Track 0 range 1" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetWalk( file ).tracks[0].ranges[1].beginTime = 0.1f; }, "sorted by begin time" );
}

// NOLINTEND(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)

}
