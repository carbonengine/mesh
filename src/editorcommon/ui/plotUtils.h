// Copyright © 2026 CCP ehf.

#pragma once

#include <imgui.h>

#include <cmath>
#include <cstdint>
#include <string>

/** Drawing helpers for plots and time lines: grids, labels and dashed lines. */
namespace editorcommon::plot
{

/** Returns a color with another alpha. */
[[nodiscard]] ImU32 WithAlpha( ImU32 color, int alpha );

/** Returns a distance between grid lines of 1, 2 or 5 times a power of ten that is at least minimum. */
[[nodiscard]] float GetGridStep( float minimum );

/** Grid lines of an axis, at origin + index * step for whole indices. */
struct GridLines
{
	float origin = 0.f;
	/** Distance between the drawn lines. */
	float step = 1.f;
	/** Lines whose index is a multiple of this have a label. */
	int labelEvery = 1;
	/** Distance between the values positions snap to: the cells of a fixed grid, the lines of an automatic one. */
	float snapStep = 1.f;
};

/** @brief Returns the grid of an axis that shows [from, to] over a length in pixels.
*
* cells divides [minimum, maximum] into equal cells. 0, or a range that can't be divided, gives an automatic grid with
* lines 1, 2 or 5 times a power of ten apart, and at least labelSpacing pixels. The lines of a fixed grid are thinned
* to keep them a few pixels apart, and labelled at least labelSpacing pixels apart.
*/
[[nodiscard]] GridLines GetGridLines( float from, float to, float pixels, float minimum, float maximum, uint32_t cells, float labelSpacing );

/** Returns the grid position closest to a value. */
[[nodiscard]] float SnapToGrid( float value, const GridLines& grid );

/** Returns 0 for values of grid lines that are 0 up to rounding errors, so that they aren't shown as "-0" or "1e-08". */
[[nodiscard]] float CleanGridValue( float value, const GridLines& grid );

/** Calls visit( value, labelled ) for the grid lines within [from, to], at most maxLines of them. */
template <typename Visit>
void ForEachGridLine( const GridLines& grid, float from, float to, int maxLines, const Visit& visit )
{
	const float first = std::ceil( ( from - grid.origin ) / grid.step );
	const auto labelEvery = static_cast<float>( grid.labelEvery );
	for( int line = 0; line < maxLines; ++line )
	{
		// Computed from the line index, so that rounding errors don't add up
		const float index = first + static_cast<float>( line );
		const float value = grid.origin + index * grid.step;
		if( !( value <= to ) )
		{
			break;
		}
		visit( value, std::fmod( index, labelEvery ) == 0.f );
	}
}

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
