// Copyright © 2026 CCP ehf.

#pragma once

#include <imgui.h>

#include <vector>

namespace canedit
{

/** Brightness of the stripes over active edges and transitions (View > Highlight Active Paths) relative to the color of
* the line, whose hue they keep. */
constexpr float STRIPE_BRIGHTNESS = 0.3f;
/** Opacity of the stripes of an active edge with a weight close to 0; it grows to 1 at weight 1. */
constexpr float MIN_STRIPE_OPACITY = 0.4f;
/** Opacity of the stripes, which don't move, of an edge whose pose is computed without contributing to the output. */
constexpr float EVALUATED_STRIPE_OPACITY = 0.2f;
/** Thickness of active edges and transitions in graph units, like the normal thickness of the canvases. */
constexpr float ACTIVE_THICKNESS = 3.5f;

/** Returns a color with the hue and saturation of color, its brightness (HSV value) multiplied by brightness and the
* given opacity. */
[[nodiscard]] ImU32 ScaleBrightness( ImU32 color, float brightness, float opacity );

/** Returns points along a cubic bezier curve, for DrawMovingStripes. */
[[nodiscard]] std::vector<ImVec2> SampleBezier( ImVec2 p0, ImVec2 p1, ImVec2 p2, ImVec2 p3, int segments );

/** Draws stripes moving along a polyline from its first point to its last at a fixed speed in screen pixels.
* @param drawList Draw list receiving the stripes.
* @param points Points of the polyline in screen coordinates.
* @param extent Share of the length of the polyline, from its start, that has stripes.
* @param color Color of the stripes.
* @param thickness Thickness of the stripes in pixels.
* @param time Current time in seconds, which moves the stripes.
*/
void DrawMovingStripes( ImDrawList& drawList, const std::vector<ImVec2>& points, float extent, ImU32 color, float thickness, double time );

}
