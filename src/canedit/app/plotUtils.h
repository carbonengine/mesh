// Copyright © 2026 CCP ehf.

#pragma once

#include <imgui.h>

#include <string>

/** Drawing helpers shared by the plots of the Blend1D and Blend2D views. */
namespace canedit::plot
{

/** Returns a color with another alpha. */
[[nodiscard]] ImU32 WithAlpha( ImU32 color, int alpha );

/** Returns a distance between grid lines of 1, 2 or 5 times a power of ten that is at least minimum. */
[[nodiscard]] float GetGridStep( float minimum );

/** Formats a value with a printf format for a single double. */
[[nodiscard]] std::string FormatValue( const char* format, float value );

/** Draws text centered horizontally at a position. */
void AddCenteredText( ImDrawList& drawList, ImVec2 position, ImU32 color, const std::string& text );

/** Draws a dashed line; dash is the length of the dashes and of the gaps between them. */
void AddDashedLine( ImDrawList& drawList, ImVec2 from, ImVec2 to, ImU32 color, float thickness, float dash );

/** Draws text, possibly of several lines, on a background box next to an anchor point: to the right of it, or to the
* left where it doesn't fit before right. The box top is gap below the anchor. */
void AddLabelBox( ImDrawList& drawList, ImVec2 anchor, float gap, float left, float right, ImU32 textColor, ImU32 backgroundColor, const std::string& text );

}
