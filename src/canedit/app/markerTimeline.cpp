// Copyright © 2026 CCP ehf.

#include "markerTimeline.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>

// ImGui uses C-style variadic functions for formatted text
// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)

namespace canedit
{
namespace
{

constexpr ImU32 BACKGROUND = IM_COL32( 40, 40, 44, 255 );
constexpr ImU32 ROW_SEPARATOR = IM_COL32( 70, 70, 76, 255 );
constexpr ImU32 MARKER = IM_COL32( 250, 190, 80, 255 );
constexpr ImU32 RANGE = IM_COL32( 80, 140, 220, 140 );
constexpr ImU32 ACTIVE_RANGE = IM_COL32( 110, 180, 255, 230 );
constexpr ImU32 CLAMPED = IM_COL32( 255, 110, 90, 255 );
constexpr ImU32 PLAYHEAD = IM_COL32( 240, 240, 240, 255 );
constexpr ImU32 INACTIVE_PLAYHEAD = IM_COL32( 150, 150, 150, 255 );
constexpr ImU32 TRACK_NAME = IM_COL32( 170, 170, 170, 255 );
/** Distance in pixels within which hovering selects a marker. */
constexpr float HOVER_DISTANCE = 4.f;
/** Vertical inset of range bars in their row, relative to the row height. */
constexpr float RANGE_INSET = 0.25f;
constexpr float MARKER_WIDTH = 2.f;
/** Width of zero length ranges in pixels, so that they can be seen. */
constexpr float MIN_RANGE_WIDTH = 2.f;
constexpr float HALF = 0.5f;
/** Size of the text buffer of a formatted time. */
constexpr size_t TIME_TEXT_SIZE = 32;

/** Maps times of an animation to positions in the drawn area. */
struct TimeAxis
{
	float left = 0.f;
	float width = 1.f;
	float duration = 1.f;

	[[nodiscard]] float ToX( float time ) const
	{
		return left + std::clamp( time / duration, 0.f, 1.f ) * width;
	}
};

void DrawTooltip( const cmf::cam::Track& track, const char* kind, const cmf::String& name, const std::string& times, const cmf::String& stringArgument, float numericArgument )
{
	ImGui::BeginTooltip();
	ImGui::Text( "%s '%.*s' at %s", kind, static_cast<int>( name.size() ), name.data(), times.c_str() );
	ImGui::Text( "Track: %.*s", static_cast<int>( track.name.size() ), track.name.data() );
	ImGui::Text( "String argument: %.*s", static_cast<int>( stringArgument.size() ), stringArgument.data() );
	ImGui::Text( "Numeric argument: %g", static_cast<double>( numericArgument ) );
	ImGui::EndTooltip();
}

std::string FormatTime( float time )
{
	std::array<char, TIME_TEXT_SIZE> text = {};
	std::snprintf( text.data(), text.size(), "%.3f s", static_cast<double>( time ) );
	return text.data();
}

// Draws the ranges and markers of a track in its row and shows the tooltip of the hovered one
void DrawTrack( ImDrawList& drawList, const cmf::cam::Track& track, const TimeAxis& axis, float top, float height, const std::optional<cmf::AnimationNetworkDebugView::SampleState>& state, bool rowHovered )
{
	const auto mouseX = ImGui::GetIO().MousePos.x;
	const bool active = state && state->weight > 0.f;
	bool tooltip = false;
	for( const auto& marker : track.markers )
	{
		const float x = axis.ToX( marker.time );
		const bool clamped = marker.time > axis.duration;
		drawList.AddLine( { x, top }, { x, top + height }, clamped ? CLAMPED : MARKER, MARKER_WIDTH );
		if( rowHovered && !tooltip && std::abs( mouseX - x ) <= HOVER_DISTANCE )
		{
			DrawTooltip( track, "Marker", marker.name, FormatTime( marker.time ) + ( clamped ? " (past the end)" : "" ), marker.stringArgument, marker.numericArgument );
			tooltip = true;
		}
	}
	for( const auto& range : track.ranges )
	{
		const float begin = axis.ToX( range.beginTime );
		const float end = std::max( axis.ToX( range.endTime ), begin + MIN_RANGE_WIDTH );
		const bool inside = active && state->time >= std::min( range.beginTime, axis.duration ) && state->time <= std::min( range.endTime, axis.duration );
		const bool clamped = range.endTime > axis.duration;
		drawList.AddRectFilled( { begin, top + height * RANGE_INSET }, { end, top + height * ( 1.f - RANGE_INSET ) }, inside ? ACTIVE_RANGE : RANGE );
		if( clamped )
		{
			drawList.AddRect( { begin, top + height * RANGE_INSET }, { end, top + height * ( 1.f - RANGE_INSET ) }, CLAMPED );
		}
		if( rowHovered && !tooltip && mouseX >= begin - HOVER_DISTANCE && mouseX <= end + HOVER_DISTANCE )
		{
			DrawTooltip( track, "Range", range.name, FormatTime( range.beginTime ) + " to " + FormatTime( range.endTime ) + ( clamped ? " (past the end)" : "" ), range.stringArgument, range.numericArgument );
			tooltip = true;
		}
	}
}

}

void DrawMarkerTimeline( const cmf::cam::AnimationMarkers& markers, float duration, const std::optional<cmf::AnimationNetworkDebugView::SampleState>& state )
{
	const auto rowHeight = ImGui::GetFrameHeight();
	const auto rowCount = std::max<size_t>( markers.tracks.size(), 1 );
	const auto origin = ImGui::GetCursorScreenPos();
	const auto width = std::max( ImGui::GetContentRegionAvail().x, 1.f );
	const auto height = rowHeight * static_cast<float>( rowCount );
	ImGui::InvisibleButton( "##markerTimeline", { width, height } );
	const bool hovered = ImGui::IsItemHovered();

	// Track names go in a column left of the time axis, so that they don't hide markers at the start
	const auto padding = ImGui::GetStyle().FramePadding.x;
	float labelWidth = 0.f;
	for( const auto& track : markers.tracks )
	{
		labelWidth = std::max( labelWidth, ImGui::CalcTextSize( track.name.data(), track.name.data() + track.name.size() ).x );
	}
	// Padding on both sides of the names
	labelWidth = std::min( labelWidth + padding + padding, width * HALF );

	auto& drawList = *ImGui::GetWindowDrawList();
	drawList.AddRectFilled( { origin.x + labelWidth, origin.y }, { origin.x + width, origin.y + height }, BACKGROUND );
	// Animations without a duration have all markers at the start
	const TimeAxis axis = { origin.x + labelWidth, std::max( width - labelWidth, 1.f ), duration > 0.f ? duration : 1.f };
	const auto mouseY = ImGui::GetIO().MousePos.y;
	for( size_t t = 0; t < markers.tracks.size(); ++t )
	{
		const auto& track = markers.tracks[t];
		const float top = origin.y + rowHeight * static_cast<float>( t );
		if( t > 0 )
		{
			drawList.AddLine( { axis.left, top }, { origin.x + width, top }, ROW_SEPARATOR );
		}
		drawList.AddText( { origin.x, top + ImGui::GetStyle().FramePadding.y }, TRACK_NAME, track.name.data(), track.name.data() + track.name.size() );
		DrawTrack( drawList, track, axis, top, rowHeight, state, hovered && mouseY >= top && mouseY < top + rowHeight );
	}
	if( state )
	{
		const float x = axis.ToX( state->time );
		drawList.AddLine( { x, origin.y }, { x, origin.y + height }, state->weight > 0.f ? PLAYHEAD : INACTIVE_PLAYHEAD, MARKER_WIDTH );
	}
	ImGui::SetCursorScreenPos( { axis.left, ImGui::GetCursorScreenPos().y } );
	ImGui::TextDisabled( "0 s" );
	const auto end = FormatTime( duration );
	ImGui::SameLine( std::max( width - ImGui::CalcTextSize( end.c_str() ).x, 0.f ) );
	ImGui::TextDisabled( "%s", end.c_str() );
}

}

// NOLINTEND(cppcoreguidelines-pro-type-vararg)
