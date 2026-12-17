// Copyright © 2026 CCP ehf.

#pragma once

#include <cmf/animationnetworkinstance.h>
#include <cmf/cam.h>

#include <optional>

namespace canedit
{

/** Draws the markers and ranges of an animation of a CAM file over the length of the animation, one row per track: markers as ticks
* and ranges as bars. With the playback state of the animation in the preview, it draws the playhead and highlights the
* ranges the animation is in. Hovering a marker or range shows its details. Markers and ranges past the end of the
* animation are drawn at the end in a warning color, because networks clamp them there. */
void DrawMarkerTimeline( const cmf::cam::AnimationMarkers& markers, float duration, const std::optional<cmf::AnimationNetworkDebugView::SampleState>& state );
}
