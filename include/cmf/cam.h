// Copyright © 2026 CCP ehf.

#pragma once

#include "cmf.h"
#include "span.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

/** @file
* Data structures of the CAM (Carbon Animation Markers) binary file format.
*
* A CAM file holds markers, marker ranges and scalar curves of animations stored in a CMF file. It consists of a Header, a
* Markers section holding a MarkerFile structure and an optional Metadata section holding a cmf::Metadata structure.
* Like CMF and CAN, all structures are stored as-is, with Span members encoded as self-relative offsets (see
* PointersToOffsets), so the data can be used directly from the loaded file buffer.
*/

namespace cmf::cam
{

/** File signature: the bytes "camf". */
constexpr uint32_t FILE_SIGNATURE = 0x666d6163;

namespace v1
{

constexpr uint32_t FILE_VERSION = 1;

// NOLINTBEGIN(cppcoreguidelines-missing-std-forward): EnumerateMembers follows the CMF reflection pattern used by cmf::EnumerateMembers

/** @brief A named event at a point in time of an animation. */
struct Marker
{
	/** Time from the start of the animation, in seconds. Never negative. */
	float time = 0.f;
	/** Numeric argument; it has no meaning to the library. */
	float numericArgument = 0.f;
	String name;
	/** String argument; it has no meaning to the library. */
	String stringArgument;

	static constexpr std::string_view TypeName = "Marker";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, time, "time" );
		visitor( *this, numericArgument, "numericArgument" );
		visitor( *this, name, "name" );
		visitor( *this, stringArgument, "stringArgument" );
	}
};

/** @brief A named time interval of an animation. The interval includes both ends. */
struct MarkerRange
{
	/** Start of the range from the start of the animation, in seconds. Never negative. */
	float beginTime = 0.f;
	/** End of the range from the start of the animation, in seconds. Not less than beginTime. */
	float endTime = 0.f;
	/** Numeric argument; it has no meaning to the library. */
	float numericArgument = 0.f;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint32_t reserved = 0;
	String name;
	/** String argument; it has no meaning to the library. */
	String stringArgument;

	static constexpr std::string_view TypeName = "MarkerRange";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, beginTime, "beginTime" );
		visitor( *this, endTime, "endTime" );
		visitor( *this, numericArgument, "numericArgument" );
		visitor( *this, name, "name" );
		visitor( *this, stringArgument, "stringArgument" );
	}
};

/** @brief A named scalar curve of an animation.
*
* Animation networks treat it like a scalar curve channel of the animation with AnimationChannelTargetType::Other and
* the same name; it replaces such a channel of the animation if there is one. */
struct Curve
{
	/** Name of the curve. Never empty, and unique among the curves of all tracks of the animation. */
	String name;
	/** The keys of the curve: valueDimension is 1, interpolation is Step or Linear, knotCount is at least 1, knots
	* are finite, not negative and strictly increasing, and values are finite. Before the first knot and after the
	* last, the curve keeps the value of that knot. */
	AnimationCurve curve;

	static constexpr std::string_view TypeName = "Curve";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, name, "name" );
		visitor( *this, curve, "curve" );
	}
};

/** @brief A named group of markers, ranges and curves. Tracks only organize them; their names are passed along with
* marker events. */
struct Track
{
	String name;
	/** Markers sorted by time. */
	Span<Marker> markers;
	/** Ranges sorted by beginTime. */
	Span<MarkerRange> ranges;
	/** Curves sorted by name. */
	Span<Curve> curves;

	static constexpr std::string_view TypeName = "Track";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, name, "name" );
		visitor( *this, markers, "markers" );
		visitor( *this, ranges, "ranges" );
		visitor( *this, curves, "curves" );
	}
};

/** @brief How the weight of an animation changes over a blend time while it fades in or out. */
enum class BlendCurve : uint8_t
{
	/** The weight changes at a constant rate. */
	Linear,
	/** The weight starts and ends its change slowly, following smoothstep (3t² - 2t³) over the blend time. */
	EaseInOut,
};

/** @brief How an animation fades in or out: over how long and along which curve. */
struct BlendSettings
{
	/** Blend time in seconds. Finite and not negative; 0 means no blend. */
	float time = 0.f;
	BlendCurve curve = BlendCurve::Linear;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint8_t reserved0 = 0;
	uint8_t reserved1 = 0;
	uint8_t reserved2 = 0;

	static constexpr std::string_view TypeName = "BlendSettings";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, time, "time" );
		visitor( *this, curve, "curve" );
	}
};

/** @brief The markers and blend settings of one animation of the CMF file. */
struct AnimationMarkers
{
	/** Name of the animation in the CMF file. Never empty, and unique in the file. */
	String animationName;
	Span<Track> tracks;
	/** How the animation fades in when it is played as a runtime animation of an animation network, unless the call
	* that plays it says otherwise (see AnimationNetworkInstance::RuntimeAnimationSettings::blendIn). */
	BlendSettings blendIn;
	/** How the animation fades out when it is played as a runtime animation of an animation network, unless the call
	* that plays it says otherwise (see AnimationNetworkInstance::RuntimeAnimationSettings::blendOut). */
	BlendSettings blendOut;

	static constexpr std::string_view TypeName = "AnimationMarkers";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, animationName, "animationName" );
		visitor( *this, tracks, "tracks" );
		visitor( *this, blendIn, "blendIn" );
		visitor( *this, blendOut, "blendOut" );
	}
};

/** @brief Root structure of the Markers section: the CMF file the animations belong to and the markers of each
* animation. */
struct MarkerFile
{
	/** Path of the CMF file containing the animations, resolved by the asset loader. Never empty. */
	String cmfPath;
	/** Markers and blend settings of the animations, sorted by animation name. Animations of the CMF file without
	* markers, ranges, curves or blend settings have no entry. */
	Span<AnimationMarkers> animations;

	static constexpr std::string_view TypeName = "MarkerFile";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, cmfPath, "cmfPath" );
		visitor( *this, animations, "animations" );
	}
};

static_assert( sizeof( Marker ) == offsetof( Marker, stringArgument ) + sizeof( String ) && offsetof( Marker, name ) == offsetof( Marker, numericArgument ) + sizeof( float ), "Marker must not have implicit padding" );
static_assert( sizeof( MarkerRange ) == offsetof( MarkerRange, stringArgument ) + sizeof( String ) && offsetof( MarkerRange, name ) == offsetof( MarkerRange, reserved ) + sizeof( uint32_t ), "MarkerRange must not have implicit padding" );
static_assert( sizeof( Curve ) == offsetof( Curve, curve ) + sizeof( AnimationCurve ) && offsetof( Curve, curve ) == sizeof( String ), "Curve must not have implicit padding" );
static_assert( sizeof( BlendSettings ) == offsetof( BlendSettings, reserved2 ) + sizeof( uint8_t ) && offsetof( BlendSettings, curve ) == sizeof( float ), "BlendSettings must not have implicit padding" );
static_assert( sizeof( AnimationMarkers ) == offsetof( AnimationMarkers, blendOut ) + sizeof( BlendSettings ) && offsetof( AnimationMarkers, blendIn ) == offsetof( AnimationMarkers, tracks ) + sizeof( Span<Track> ), "AnimationMarkers must not have implicit padding" );

enum class SectionType : uint8_t
{
	/** Contains MarkerFile. Always the first section of a CAM file. */
	Markers,
	/** Contains cmf::Metadata with key-value pairs that describe the file. Optional; if present, it is the last
	* section of the file. */
	Metadata,
};

struct Section
{
	/** Offset of the section from the start of the file, aligned to 8 bytes. */
	uint32_t offset = 0;
	/** Size of the section in bytes. */
	uint32_t size = 0;
	SectionType type = SectionType::Markers;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint8_t reserved0 = 0;
	uint8_t reserved1 = 0;
	uint8_t reserved2 = 0;

	static constexpr std::string_view TypeName = "Section";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, offset, "offset" );
		visitor( *this, size, "size" );
		visitor( *this, type, "type" );
	}
};

struct Header
{
	uint32_t signature = FILE_SIGNATURE;
	uint32_t version = FILE_VERSION;
	/** Size of the header including the section table. */
	uint32_t headerSize = 0;
	/** CRC32 of the file following this field. */
	uint32_t crc32 = 0;
	Span<Section> sections;

	static constexpr std::string_view TypeName = "Header";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, signature, "signature" );
		visitor( *this, version, "version" );
		visitor( *this, headerSize, "headerSize" );
		visitor( *this, crc32, "crc32" );
		visitor( *this, sections, "sections" );
	}
};

// NOLINTEND(cppcoreguidelines-missing-std-forward)

}

using namespace v1;

}
