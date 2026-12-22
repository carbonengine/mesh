// Copyright © 2026 CCP ehf.

#include "plotUtils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace editorcommon::plot
{
namespace
{

constexpr float HALF = 0.5f;
constexpr float TWO = 2.f;
constexpr float FIVE = 5.f;
constexpr float TEN = 10.f;
/** Smallest distance between the lines of a fixed grid, in pixels. */
constexpr float MIN_LINE_SPACING = 4.f;
/** Values of grid lines closer to 0 than this many snap steps are shown as 0. */
constexpr float ZERO_TOLERANCE = 0.0001f;
}

ImU32 WithAlpha( ImU32 color, int alpha )
{
	return ( color & ~IM_COL32_A_MASK ) | ( static_cast<ImU32>( alpha ) << IM_COL32_A_SHIFT );
}

float GetGridStep( float minimum )
{
	if( !( minimum > 0.f ) || !std::isfinite( minimum ) )
	{
		return 1.f;
	}
	const float power = std::pow( TEN, std::floor( std::log10( minimum ) ) );
	for( const float factor : { 1.f, TWO, FIVE } )
	{
		if( power * factor >= minimum )
		{
			return power * factor;
		}
	}
	return power * TEN;
}

GridLines GetGridLines( float from, float to, float pixels, float minimum, float maximum, uint32_t cells, float labelSpacing )
{
	GridLines grid;
	const float pixelsPerUnit = pixels / ( to - from );
	const float range = maximum - minimum;
	if( cells == 0 || !( range > 0.f ) || !std::isfinite( range ) || !( pixelsPerUnit > 0.f ) || !std::isfinite( pixelsPerUnit ) )
	{
		grid.step = GetGridStep( labelSpacing / pixelsPerUnit );
		grid.snapStep = grid.step;
		return grid;
	}
	grid.origin = minimum;
	grid.snapStep = range / static_cast<float>( cells );
	grid.step = grid.snapStep * std::max( 1.f, std::ceil( MIN_LINE_SPACING / ( grid.snapStep * pixelsPerUnit ) ) );
	grid.labelEvery = static_cast<int>( std::max( 1.f, std::ceil( labelSpacing / ( grid.step * pixelsPerUnit ) ) ) );
	return grid;
}

float SnapToGrid( float value, const GridLines& grid )
{
	return grid.origin + std::round( ( value - grid.origin ) / grid.snapStep ) * grid.snapStep;
}

float CleanGridValue( float value, const GridLines& grid )
{
	return std::abs( value ) < grid.snapStep * ZERO_TOLERANCE ? 0.f : value;
}

std::string FormatValue( const char* format, float value )
{
	std::array<char, 64> buffer{}; // NOLINT(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers): enough for any formatted float
	std::snprintf( buffer.data(), buffer.size(), format, static_cast<double>( value ) ); // NOLINT(cppcoreguidelines-pro-type-vararg): C formatting of a single value
	return buffer.data();
}

void AddCenteredText( ImDrawList& drawList, ImVec2 position, ImU32 color, const std::string& text )
{
	const auto size = ImGui::CalcTextSize( text.c_str() );
	drawList.AddText( { position.x - size.x * HALF, position.y }, color, text.c_str() );
}

void AddDashedLine( ImDrawList& drawList, ImVec2 from, ImVec2 to, ImU32 color, float thickness, float dash )
{
	const float dx = to.x - from.x;
	const float dy = to.y - from.y;
	const float length = std::sqrt( dx * dx + dy * dy );
	if( !( length > 0.f ) || !( dash > 0.f ) )
	{
		return;
	}
	const auto count = static_cast<int>( std::ceil( length / ( dash * TWO ) ) );
	for( int i = 0; i < count; ++i )
	{
		const float start = static_cast<float>( i ) * dash * TWO / length;
		const float end = std::min( start + dash / length, 1.f );
		drawList.AddLine( { from.x + dx * start, from.y + dy * start }, { from.x + dx * end, from.y + dy * end }, color, thickness );
	}
}

void AddLabelBox( ImDrawList& drawList, ImVec2 anchor, float gap, float left, float right, ImU32 textColor, ImU32 backgroundColor, const std::string& text )
{
	const auto& style = ImGui::GetStyle();
	const auto textSize = ImGui::CalcTextSize( text.c_str() );
	const ImVec2 boxSize = { textSize.x + style.FramePadding.x * TWO, textSize.y + style.FramePadding.y * TWO };
	float boxLeft = anchor.x + gap;
	if( boxLeft + boxSize.x > right )
	{
		boxLeft = std::max( anchor.x - gap - boxSize.x, left );
	}
	const ImVec2 boxMin = { boxLeft, anchor.y + gap };
	const ImVec2 boxMax = { boxMin.x + boxSize.x, boxMin.y + boxSize.y };
	drawList.AddRectFilled( boxMin, boxMax, backgroundColor, style.FrameRounding );
	drawList.AddText( { boxMin.x + style.FramePadding.x, boxMin.y + style.FramePadding.y }, textColor, text.c_str() );
}

}
