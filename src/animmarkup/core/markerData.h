// Copyright © 2026 CCP ehf.

#pragma once

#include <cmf/cam.h>
#include <cmf/cmf.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace animmarkup
{

/** Metadata key of the preview meshes: a JSON array of asset references. */
constexpr const char* PREVIEW_MESHES_KEY = "previewMeshes";
/** Extension of CAM files. */
constexpr const char* FILE_EXTENSION = ".cam";

/** A named event at a point in time of the animation. */
struct Marker
{
	/** Seconds from the start of the animation. Never negative. */
	float time = 0.f;
	std::string name;
	std::string stringArgument;
	float numericArgument = 0.f;

	bool operator==( const Marker& other ) const;
	bool operator!=( const Marker& other ) const;
};

/** A named time interval of the animation, including both ends. */
struct Range
{
	float beginTime = 0.f;
	/** Not less than beginTime. */
	float endTime = 0.f;
	std::string name;
	std::string stringArgument;
	float numericArgument = 0.f;

	bool operator==( const Range& other ) const;
	bool operator!=( const Range& other ) const;
};

/** A key of a curve: its value at a time of the animation. */
struct CurveKey
{
	/** Seconds from the start of the animation. Never negative. */
	float time = 0.f;
	float value = 0.f;

	bool operator==( const CurveKey& other ) const;
	bool operator!=( const CurveKey& other ) const;
};

/** A named scalar curve of the animation. Animation networks treat it as a scalar curve of type Other. */
struct Curve
{
	/** Not empty, and unique among the curves of all tracks of the animation. */
	std::string name;
	/** Step or Linear. */
	cmf::Interpolation interpolation = cmf::Interpolation::Linear;
	/** Keys sorted by time, with different times. The editing session keeps them so outside of edits. A curve without
	* keys is left out of the file. */
	std::vector<CurveKey> keys;

	bool operator==( const Curve& other ) const;
	bool operator!=( const Curve& other ) const;
};

/** A named group of markers, ranges and curves. */
struct Track
{
	std::string name;
	/** Markers in authored order; files store them sorted by time. */
	std::vector<Marker> markers;
	/** Ranges in authored order; files store them sorted by begin time. */
	std::vector<Range> ranges;
	/** Curves in authored order; files store them sorted by name. */
	std::vector<Curve> curves;

	bool operator==( const Track& other ) const;
	bool operator!=( const Track& other ) const;
};

/** How an animation fades in or out when an animation network plays it as a runtime animation. */
struct BlendSettings
{
	/** Seconds; 0 doesn't blend. Never negative. */
	float time = 0.f;
	cmf::cam::BlendCurve curve = cmf::cam::BlendCurve::Linear;

	bool operator==( const BlendSettings& other ) const;
	bool operator!=( const BlendSettings& other ) const;
};

/** The markers and blend settings of one animation of the CMF file. */
struct AnimationEntry
{
	/** Name of the animation in the CMF file. Not empty, and unique in the file. */
	std::string animationName;
	std::vector<Track> tracks;
	BlendSettings blendIn;
	BlendSettings blendOut;

	bool operator==( const AnimationEntry& other ) const;
	bool operator!=( const AnimationEntry& other ) const;
};

/** The contents of a CAM file in an editable form. */
struct MarkerData
{
	/** Asset reference of the CMF file with the animations. Required to save. */
	std::string cmfPath;
	/** The markers of each animation, sorted by animation name. */
	std::vector<AnimationEntry> animations;

	/** Asset references of the meshes shown in the preview, stored in the metadata. */
	std::vector<std::string> previewMeshes;
	/** The text of a preview meshes metadata entry that is not a JSON array of strings. It is saved back unchanged
	* until the preview meshes are set. */
	std::optional<std::string> invalidPreviewMeshes;
	/** Metadata entries other than the preview meshes, in file order. They are saved back unchanged. */
	std::vector<std::pair<std::string, std::string>> otherMetadata;

	bool operator==( const MarkerData& other ) const;
	bool operator!=( const MarkerData& other ) const;
};

/** Returns the entry of an animation, or nullptr. */
[[nodiscard]] const AnimationEntry* FindAnimation( const MarkerData& data, const std::string& animationName );
[[nodiscard]] AnimationEntry* FindAnimation( MarkerData& data, const std::string& animationName );

/** Converts markers to the contents of a CAM file. Returns false with an error if they can't be saved, for example
* because the CMF path is empty. */
bool SaveMarkerData( const MarkerData& data, std::vector<uint8_t>& file, std::string& error );
/** Reads the contents of a CAM file. Returns false with an error if the file is not valid. Problems that don't prevent
* editing, such as invalid preview meshes, are added to warnings. */
bool LoadMarkerData( const void* file, size_t size, MarkerData& data, std::string& error, std::vector<std::string>* warnings = nullptr );

/** Writes markers to a CAM file. */
bool SaveMarkerFile( const std::filesystem::path& path, const MarkerData& data, std::string& error );
/** Reads markers from a CAM file. */
bool LoadMarkerFile( const std::filesystem::path& path, MarkerData& data, std::string& error, std::vector<std::string>* warnings = nullptr );

/** Returns the distinct marker names of all animations, sorted, for suggestions. */
[[nodiscard]] std::vector<std::string> CollectMarkerNames( const MarkerData& data );
/** Returns the distinct range names of all animations, sorted, for suggestions. */
[[nodiscard]] std::vector<std::string> CollectRangeNames( const MarkerData& data );
/** Returns the distinct non-empty string arguments of the markers and ranges of all animations, sorted, for
* suggestions. */
[[nodiscard]] std::vector<std::string> CollectStringArguments( const MarkerData& data );

/** Returns a track name that none of the tracks has yet: base, or base followed by a number. */
[[nodiscard]] std::string MakeUniqueTrackName( const std::vector<Track>& tracks, const std::string& base );
/** Returns a curve name that none of the curves of the tracks has yet: base, or base followed by a number. */
[[nodiscard]] std::string MakeUniqueCurveName( const std::vector<Track>& tracks, const std::string& base );
/** Returns true if a curve of the tracks has the name. */
[[nodiscard]] bool HasCurve( const std::vector<Track>& tracks, const std::string& name );
/** Returns the distinct curve names of all animations, sorted, for suggestions. */
[[nodiscard]] std::vector<std::string> CollectCurveNames( const MarkerData& data );

/** Returns the value of a curve at a time, like the animation network samples it: the value of the first key before
* it, the value of the last key after it, and between keys the value of the earlier key (Step) or the linear
* interpolation of the two (Linear). The keys don't have to be sorted. A curve without keys is 0. */
[[nodiscard]] float EvaluateCurve( const Curve& curve, float time );
/** Returns the smallest and largest value of the keys of a curve, made at least 1 apart around their middle so that a
* constant curve has a range; 0 to 1 without keys. */
[[nodiscard]] std::pair<float, float> GetCurveValueBounds( const Curve& curve );

/** Assigns the ranges of a track to rows, so that ranges that overlap are in different rows: each range takes the
* first row that is free at its begin time. Returns the row of every range and sets rowCount. */
[[nodiscard]] std::vector<uint32_t> AssignRangeRows( const std::vector<Range>& ranges, uint32_t& rowCount );

/** Snaps a time while it is dragged: to the closest target, such as the playhead or another marker, within
* threshold seconds; otherwise to the closest multiple of gridStep. A gridStep of 0 or less doesn't snap to a grid.
* The result is never negative. */
[[nodiscard]] float SnapTime( float time, float gridStep, const std::vector<float>& targets, float threshold );

}
