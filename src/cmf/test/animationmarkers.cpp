// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"

#include "cmf/animation.h"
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
* metadata for the file. The animations are out of order, the markers, ranges and curves of the first track of Walk
* are out of order, and two of its markers share a time. */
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
		cmf::Modify( feet.curves, allocator ) = std::vector<cmf::cam::Curve>{ MakeCurve( "Stride", { 0.f, 0.5f, 1.f }, { 0.f, 2.f, 1.f } ), MakeCurve( "Contact", { 0.2f }, { 1.f }, cmf::Interpolation::Step ) };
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

	cmf::cam::Curve MakeCurve( const char* name, const std::vector<float>& knots, const std::vector<float>& values, cmf::Interpolation interpolation = cmf::Interpolation::Linear )
	{
		cmf::cam::Curve curve;
		curve.name = allocator.AllocateString( name );
		curve.curve.valueDimension = 1;
		curve.curve.interpolation = interpolation;
		curve.curve.knotCount = static_cast<uint32_t>( knots.size() );
		curve.curve.knots = allocator.AllocateSpan<uint8_t>( knots.size() * sizeof( float ) );
		std::memcpy( curve.curve.knots.data(), knots.data(), knots.size() * sizeof( float ) );
		curve.curve.values = allocator.AllocateSpan<uint8_t>( values.size() * sizeof( float ) );
		std::memcpy( curve.curve.values.data(), values.data(), values.size() * sizeof( float ) );
		return curve;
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

	// Curves sorted by name
	ASSERT_EQ( feet.curves.size(), 2u );
	const auto& contact = feet.curves[0];
	EXPECT_EQ( cmf::ToStdStringView( contact.name ), "Contact" );
	EXPECT_EQ( contact.curve.interpolation, cmf::Interpolation::Step );
	EXPECT_EQ( contact.curve.knotCount, 1u );
	EXPECT_FLOAT_EQ( cmf::SampleScalarCurve( contact.curve, 0.f ), 1.f );
	const auto& stride = feet.curves[1];
	EXPECT_EQ( cmf::ToStdStringView( stride.name ), "Stride" );
	EXPECT_EQ( stride.curve.interpolation, cmf::Interpolation::Linear );
	EXPECT_EQ( stride.curve.valueDimension, 1u );
	EXPECT_EQ( stride.curve.knotCount, 3u );
	EXPECT_FLOAT_EQ( cmf::SampleScalarCurve( stride.curve, 0.25f ), 1.f );
	EXPECT_FLOAT_EQ( cmf::SampleScalarCurve( stride.curve, 0.75f ), 1.5f );
	EXPECT_FLOAT_EQ( cmf::SampleScalarCurve( stride.curve, 2.f ), 1.f );

	EXPECT_EQ( cmf::ToStdStringView( walk.tracks[1].name ), "Empty" );
	EXPECT_TRUE( walk.tracks[1].markers.empty() );
	EXPECT_TRUE( walk.tracks[1].ranges.empty() );
	EXPECT_TRUE( walk.tracks[1].curves.empty() );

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

TEST( AnimationMarkers, FindCurve )
{
	TestMarkers test;
	cmf::Modify( test.Walk().tracks[1].curves, test.allocator ).push_back( test.MakeCurve( "Lean", { 0.f }, { 0.5f } ) );
	const auto file = test.Save();
	ASSERT_TRUE( cmf::cam::ValidateFile( file.data(), file.size() ) );
	const auto& walk = cmf::cam::GetMarkerFile( file.data() ).animations[1];
	EXPECT_EQ( cmf::cam::FindCurve( walk, "Contact" ), walk.tracks[0].curves.data() );
	EXPECT_EQ( cmf::cam::FindCurve( walk, "Stride" ), &walk.tracks[0].curves[1] );
	EXPECT_EQ( cmf::cam::FindCurve( walk, "Lean" ), walk.tracks[1].curves.data() );
	EXPECT_EQ( cmf::cam::FindCurve( walk, "Strid" ), nullptr );
	EXPECT_EQ( cmf::cam::FindCurve( walk, "" ), nullptr );
	EXPECT_EQ( cmf::cam::FindCurve( cmf::cam::GetMarkerFile( file.data() ).animations[0], "Stride" ), nullptr );
}

TEST( AnimationMarkers, CurvesMayUseOtherElementTypes )
{
	TestMarkers test;
	auto curve = test.MakeCurve( "Half", { 0.f, 1.f }, {} );
	curve.curve.valueType = cmf::ElementType::UInt8Norm;
	curve.curve.values = test.allocator.AllocateSpan<uint8_t>( 2 );
	curve.curve.values[0] = 0;
	curve.curve.values[1] = 255;
	cmf::Modify( test.Walk().tracks[1].curves, test.allocator ).push_back( curve );
	const auto file = test.Save();
	ASSERT_TRUE( cmf::cam::ValidateFile( file.data(), file.size() ) );
	const auto* saved = cmf::cam::FindCurve( cmf::cam::GetMarkerFile( file.data() ).animations[1], "Half" );
	ASSERT_NE( saved, nullptr );
	EXPECT_FLOAT_EQ( cmf::SampleScalarCurve( saved->curve, 0.5f ), 0.5f );
}

TEST( AnimationMarkers, SaveDoesNotModifyTheMarkers )
{
	const TestMarkers test;
	static_cast<void>( test.Save() );
	EXPECT_EQ( cmf::ToStdStringView( test.markers.animations[0].animationName ), ANIMATION_NAME );
	EXPECT_EQ( cmf::ToStdStringView( test.Walk().tracks[0].markers[0].name ), "RightFoot" );
	EXPECT_EQ( cmf::ToStdStringView( test.Walk().tracks[0].ranges[0].name ), "Airborne" );
	EXPECT_EQ( cmf::ToStdStringView( test.Walk().tracks[0].curves[0].name ), "Stride" );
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

TEST( AnimationMarkers, BlendSettingsRoundTrip )
{
	TestMarkers test;
	test.Walk().blendIn = { 0.25f, cmf::cam::BlendCurve::EaseInOut };
	test.Walk().blendOut = { 0.5f, cmf::cam::BlendCurve::Linear };
	// An animation may have blend settings without markers
	cmf::cam::AnimationMarkers run;
	run.animationName = test.allocator.AllocateString( "Run" );
	run.blendOut = { 1.f, cmf::cam::BlendCurve::EaseInOut };
	cmf::Modify( test.markers.animations, test.allocator ).push_back( run );
	const auto file = test.Save();
	ASSERT_TRUE( cmf::cam::ValidateFile( file.data(), file.size() ) );
	const auto& markers = cmf::cam::GetMarkerFile( file.data() );
	const auto* walk = cmf::cam::FindAnimationMarkers( markers, ANIMATION_NAME );
	ASSERT_NE( walk, nullptr );
	EXPECT_FLOAT_EQ( walk->blendIn.time, 0.25f );
	EXPECT_EQ( walk->blendIn.curve, cmf::cam::BlendCurve::EaseInOut );
	EXPECT_FLOAT_EQ( walk->blendOut.time, 0.5f );
	EXPECT_EQ( walk->blendOut.curve, cmf::cam::BlendCurve::Linear );
	const auto* saved = cmf::cam::FindAnimationMarkers( markers, "Run" );
	ASSERT_NE( saved, nullptr );
	EXPECT_TRUE( saved->tracks.empty() );
	EXPECT_FLOAT_EQ( saved->blendIn.time, 0.f );
	EXPECT_EQ( saved->blendIn.curve, cmf::cam::BlendCurve::Linear );
	EXPECT_FLOAT_EQ( saved->blendOut.time, 1.f );
	EXPECT_EQ( saved->blendOut.curve, cmf::cam::BlendCurve::EaseInOut );
	// Animations without blend settings have none
	const auto* idle = cmf::cam::FindAnimationMarkers( markers, OTHER_ANIMATION_NAME );
	ASSERT_NE( idle, nullptr );
	EXPECT_FLOAT_EQ( idle->blendIn.time, 0.f );
	EXPECT_FLOAT_EQ( idle->blendOut.time, 0.f );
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
	ExpectSaveError( []( TestMarkers& t ) { t.Walk().tracks[0].curves[0].name = {}; }, "curve name is empty" );
	ExpectSaveError( []( TestMarkers& t ) { cmf::Modify( t.Walk().tracks[1].curves, t.allocator ).push_back( t.MakeCurve( "Stride", { 0.f }, { 0.f } ) ); }, "more than one curve named 'Stride'" );
	ExpectSaveError( []( TestMarkers& t ) { cmf::Modify( t.Walk().tracks[1].curves, t.allocator ).push_back( t.MakeCurve( "None", {}, {} ) ); }, "Track 1 curve 0" );
	ExpectSaveError( []( TestMarkers& t ) { cmf::Modify( t.Walk().tracks[1].curves, t.allocator ).push_back( t.MakeCurve( "Negative", { -0.5f, 1.f }, { 0.f, 1.f } ) ); }, "must not be negative" );
	ExpectSaveError( []( TestMarkers& t ) { cmf::Modify( t.Walk().tracks[1].curves, t.allocator ).push_back( t.MakeCurve( "Same", { 0.5f, 0.5f }, { 0.f, 1.f } ) ); }, "strictly increasing" );
	ExpectSaveError( []( TestMarkers& t ) { cmf::Modify( t.Walk().tracks[1].curves, t.allocator ).push_back( t.MakeCurve( "Down", { 0.5f, 0.2f }, { 0.f, 1.f } ) ); }, "Track 1 curve 0" );
	ExpectSaveError( []( TestMarkers& t ) { cmf::Modify( t.Walk().tracks[1].curves, t.allocator ).push_back( t.MakeCurve( "Nan", { 0.f }, { nan } ) ); }, "Track 1 curve 0" );
	ExpectSaveError( []( TestMarkers& t ) { cmf::Modify( t.Walk().tracks[1].curves, t.allocator ).push_back( t.MakeCurve( "Short", { 0.f, 1.f }, { 0.f } ) ); }, "Track 1 curve 0" );
	ExpectSaveError(
		[]( TestMarkers& t ) {
			auto curve = t.MakeCurve( "Vector", { 0.f }, { 0.f, 1.f } );
			curve.curve.valueDimension = 2;
			cmf::Modify( t.Walk().tracks[1].curves, t.allocator ).push_back( curve );
		},
		"one value per key" );
	// NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): the test writes an invalid interpolation on purpose
	ExpectSaveError( []( TestMarkers& t ) { t.Walk().tracks[0].curves[0].curve.interpolation = static_cast<cmf::Interpolation>( 7 ); }, "interpolation" );
	ExpectSaveError( []( TestMarkers& t ) { t.Walk().blendIn.time = -0.5f; }, "Blend in" );
	ExpectSaveError( []( TestMarkers& t ) { t.Walk().blendOut.time = nan; }, "Blend out" );
	ExpectSaveError( []( TestMarkers& t ) { t.Walk().blendOut.time = infinity; }, "blend time" );
	// NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): the test writes an invalid blend curve on purpose
	ExpectSaveError( []( TestMarkers& t ) { t.Walk().blendIn.curve = static_cast<cmf::cam::BlendCurve>( 2 ); }, "unknown blend curve 2" );
	ExpectSaveError( []( TestMarkers& t ) { t.Walk().blendOut.reserved1 = 1; }, "reserved" );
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
	// Contact becomes Zontact, which sorts after Stride
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetWalk( file ).tracks[0].curves[0].name[0] = 'Z'; }, "sorted by name" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetWalk( file ).tracks[0].curves[1].curve.knotCount = 4; }, "Track 0 curve 1" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetWalk( file ).tracks[0].curves[1].curve.valueDimension = 3; }, "one value per key" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetWalk( file ).tracks[0].curves.byteSize += sizeof( cmf::cam::Curve ) * 100; }, "Invalid marker data" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetWalk( file ).blendIn.time = -1.f; }, "Animation 'Walk': Blend in" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetWalk( file ).blendOut.time = std::nanf( "" ); }, "Animation 'Walk': Blend out" );
	// NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): the test writes an invalid blend curve on purpose
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetWalk( file ).blendOut.curve = static_cast<cmf::cam::BlendCurve>( 9 ); }, "unknown blend curve 9" );
	ExpectInvalid( []( std::vector<uint8_t>& file ) { GetWalk( file ).blendIn.reserved2 = 3; }, "reserved" );
}

// NOLINTEND(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)

}
