// Copyright © 2026 CCP ehf.

#pragma once

#include "cam.h"
#include "cmf.h"
#include "utils.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace cmf
{

/** @brief Writes markers in the CAM format.
*
* The markers can be built with MemoryAllocator, like CMF data. Their spans must hold pointers, so markers read in place
* from a file (see cam::GetMarkerFile) can't be saved directly. They don't have to be sorted: the file stores markers
* sorted by time, ranges sorted by begin time and curves sorted by name within each track, and elements with equal
* times keep their order. Animations are stored sorted by name; track order is kept.
* @param markers Markers to write.
* @param file Receives the file contents; unchanged if the markers are invalid.
* @param metadata Optional metadata to store in the file. If null, the file has no Metadata section.
* @return An error if the CMF path or an animation name is empty, two animations have the same name, a time is negative
* or not finite, a range ends before it begins, a curve is invalid (see cam::Curve), a curve name is empty or used by
* two curves of an animation, blend settings are invalid (see cam::BlendSettings), or a metadata key is empty or
* repeated.
*/
[[nodiscard]] CARBON_MESH_EXPORT ValidationResult SaveAnimationMarkers( const cam::MarkerFile& markers, std::vector<uint8_t>& file, const cmf::Metadata* metadata = nullptr );

namespace cam
{
/** @brief Checks that the contents of a CAM file are well formed: header, sections, CRC, span bounds, metadata,
* non-empty CMF path, non-empty animation names sorted without duplicates, valid times, sorted markers and ranges,
* valid curves (see cam::Curve) sorted by name with names unique in each animation, and valid blend settings: finite,
* non-negative times, known curves and zero reserved bytes. The CMF file is not checked.
*
* The data must be aligned to 8 bytes.
*/
[[nodiscard]] CARBON_MESH_EXPORT ValidationResult ValidateFile( const void* data, size_t size );

/** @brief Returns the contents of a CAM file that passed ValidateFile. The contents are read in place, so the file
* data must stay valid while they are used. */
[[nodiscard]] CARBON_MESH_EXPORT const MarkerFile& GetMarkerFile( const void* file );

/** @brief Returns the metadata of a CAM file that passed ValidateFile, or nullptr if the file has none. */
[[nodiscard]] CARBON_MESH_EXPORT const cmf::Metadata* GetMetadata( const void* file );

/** @brief Returns the markers of an animation in a CAM file that passed ValidateFile, or nullptr if the file has no
* markers for the animation. */
[[nodiscard]] CARBON_MESH_EXPORT const AnimationMarkers* FindAnimationMarkers( const MarkerFile& markers, std::string_view animationName );

/** @brief Returns the curve with a name in any track of the markers of an animation of a CAM file that passed
* ValidateFile, or nullptr if there is none. */
[[nodiscard]] CARBON_MESH_EXPORT const Curve* FindCurve( const AnimationMarkers& markers, std::string_view name );
}

}
