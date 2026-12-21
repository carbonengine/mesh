// Copyright © 2026 CCP ehf.

#include "timeline.h"

#include "plotUtils.h"

#include <imgui_stdlib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <numeric>

// ImGui uses C-style variadic functions for formatted text
// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)

namespace animmarkup
{
namespace
{

constexpr float MIN_PIXELS_PER_SECOND = 5.f;
constexpr float MAX_PIXELS_PER_SECOND = 20000.f;
/** Zoom factor of one wheel step. */
constexpr float ZOOM_STEP = 1.2f;
/** Pixels panned by one wheel step. */
constexpr float PAN_STEP = 60.f;
/** Smallest distance between grid lines, which times snap to, and between labelled lines, in pixels. */
constexpr float MIN_GRID_SPACING = 10.f;
constexpr float MIN_LABEL_SPACING = 80.f;
/** Distance in pixels within which dragged times snap to other items and the playhead. */
constexpr float SNAP_DISTANCE = 6.f;
/** Distance in pixels within which a range end is grabbed instead of the range. */
constexpr float RANGE_EDGE_DISTANCE = 4.f;
/** Half width of the area that grabs a marker, in pixels. */
constexpr float MARKER_GRAB_WIDTH = 5.f;
/** Half size of the area that grabs a key, in pixels. */
constexpr float KEY_GRAB_SIZE = 6.f;
/** Narrowest drawn range, in pixels. */
constexpr float MIN_RANGE_WIDTH = 3.f;
/** Margin around the animation when the view is fitted, as a part of the view. */
constexpr float FIT_MARGIN = 0.03f;
/** Length of the flash of a marker passed by playback, in seconds. */
constexpr double FLASH_DURATION = 0.4;
/** Times closer than this are the same when looking for the previous or next marker. */
constexpr float TIME_EPSILON = 1e-4f;
/** Length of ranges added at the playhead, in grid steps. */
constexpr float NEW_RANGE_GRID_STEPS = 5.f;
/** Sizes relative to the font size. */
constexpr float RULER_HEIGHT = 1.8f;
constexpr float MARKER_STRIP_HEIGHT = 1.6f;
constexpr float RANGE_ROW_HEIGHT = 1.3f;
constexpr float LANE_PADDING = 0.25f;
constexpr float HANDLE_WIDTH = 1.2f;
constexpr float MARKER_HEAD_SIZE = 0.35f;
constexpr float CURVE_LANE_HEIGHT = 4.f;
/** Space above and below the values of a curve lane. */
constexpr float CURVE_PADDING = 0.4f;
constexpr float KEY_RADIUS = 0.25f;
/** Indent of the names of curves under the name of their track. */
constexpr float CURVE_INDENT = 1.2f;
constexpr float SPEED_FIELD_WIDTH = 6.f;
constexpr float MIN_HEADER_WIDTH = 80.f;
constexpr float MAX_HEADER_WIDTH = 600.f;
constexpr float SPLITTER_WIDTH = 6.f;
constexpr float HALF = 0.5f;
constexpr float TWO = 2.f;
constexpr int MAX_GRID_LINES = 2000;
constexpr int MAX_DECIMALS = 4;
constexpr float DECIMAL_BASE = 10.f;
constexpr size_t TEXT_SIZE = 32;

constexpr ImU32 MARKER_COLOR = IM_COL32( 250, 190, 80, 255 );
constexpr ImU32 RANGE_COLOR = IM_COL32( 110, 200, 110, 255 );
constexpr ImU32 PAST_END_COLOR = IM_COL32( 235, 95, 85, 255 );
constexpr ImU32 SELECTED_COLOR = IM_COL32( 255, 255, 255, 255 );
constexpr ImU32 PLAYHEAD_COLOR = IM_COL32( 255, 255, 255, 230 );
constexpr ImU32 LANE_COLOR = IM_COL32( 40, 40, 44, 255 );
constexpr ImU32 LANE_ALTERNATE_COLOR = IM_COL32( 46, 46, 50, 255 );
constexpr ImU32 SELECTED_LANE_COLOR = IM_COL32( 52, 58, 72, 255 );
constexpr ImU32 RULER_COLOR = IM_COL32( 30, 30, 33, 255 );
constexpr ImU32 PAST_END_SHADE = IM_COL32( 0, 0, 0, 90 );
constexpr ImU32 GRID_COLOR = IM_COL32( 255, 255, 255, 22 );
constexpr ImU32 LABEL_GRID_COLOR = IM_COL32( 255, 255, 255, 50 );
constexpr ImU32 TEXT_COLOR = IM_COL32( 220, 220, 220, 255 );
constexpr ImU32 DIM_TEXT_COLOR = IM_COL32( 150, 150, 150, 255 );
constexpr ImU32 BOX_COLOR = IM_COL32( 120, 160, 255, 50 );
constexpr ImU32 BOX_BORDER_COLOR = IM_COL32( 120, 160, 255, 200 );
constexpr ImU32 INSERT_COLOR = IM_COL32( 120, 160, 255, 255 );
constexpr ImU32 CURVE_COLOR = IM_COL32( 110, 180, 250, 255 );
constexpr ImU32 CURVE_LANE_COLOR = IM_COL32( 34, 35, 40, 255 );
constexpr ImU32 SELECTED_CURVE_LANE_COLOR = IM_COL32( 46, 52, 68, 255 );
constexpr ImU32 WARNING_COLOR = IM_COL32( 255, 190, 90, 255 );
constexpr ImU32 ZERO_LINE_COLOR = IM_COL32( 255, 255, 255, 45 );
constexpr int RANGE_ALPHA = 120;
constexpr int SELECTED_RANGE_ALPHA = 200;
constexpr int MARKER_LINE_ALPHA = 90;
constexpr float OPAQUE_ALPHA = 255.f;

/** Returns the background of a lane and its header. */
ImU32 GetLaneColor( uint32_t track, bool selected )
{
	if( selected )
	{
		return SELECTED_LANE_COLOR;
	}
	return track % 2 == 0 ? LANE_COLOR : LANE_ALTERNATE_COLOR;
}

/** Formats a time with as many decimals as the step between labels needs. */
std::string FormatTime( float time, float step )
{
	// As many decimals as multiples of the step need, for example 2 for steps of 0.25
	int decimals = 0;
	float scaled = step;
	while( decimals < MAX_DECIMALS && std::abs( scaled - std::round( scaled ) ) > scaled * TIME_EPSILON )
	{
		scaled *= DECIMAL_BASE;
		++decimals;
	}
	std::array<char, TEXT_SIZE> text = {};
	std::snprintf( text.data(), text.size(), "%.*f", decimals, static_cast<double>( std::abs( time ) < step * TIME_EPSILON ? 0.f : time ) );
	return text.data();
}

bool Overlaps( const ImVec2& minA, const ImVec2& maxA, const ImVec2& minB, const ImVec2& maxB )
{
	return minA.x <= maxB.x && minB.x <= maxA.x && minA.y <= maxB.y && minB.y <= maxA.y;
}

/** Appends the times of the markers and ranges, and with keys of the keys, of a track that are not dragged. */
void AddTimes( const Track& track, uint32_t trackIndex, const std::vector<ItemRef>& dragged, std::vector<float>& times, bool keys )
{
	const auto isDragged = [&dragged]( const ItemRef& item ) { return std::find( dragged.begin(), dragged.end(), item ) != dragged.end(); };
	for( uint32_t i = 0; i < track.markers.size(); ++i )
	{
		if( !isDragged( { trackIndex, ItemKind::Marker, i } ) )
		{
			times.push_back( track.markers[i].time );
		}
	}
	for( uint32_t i = 0; i < track.ranges.size(); ++i )
	{
		if( !isDragged( { trackIndex, ItemKind::Range, i } ) )
		{
			times.push_back( track.ranges[i].beginTime );
			times.push_back( track.ranges[i].endTime );
		}
	}
	for( uint32_t c = 0; keys && c < track.curves.size(); ++c )
	{
		for( uint32_t i = 0; i < track.curves[c].keys.size(); ++i )
		{
			if( !isDragged( { trackIndex, ItemKind::Key, i, c } ) )
			{
				times.push_back( track.curves[c].keys[i].time );
			}
		}
	}
}

/** Returns the background of the lane of a curve and its header. */
ImU32 GetCurveLaneColor( bool selected )
{
	return selected ? SELECTED_CURVE_LANE_COLOR : CURVE_LANE_COLOR;
}
}

Timeline::Timeline( AppContext& context ) :
	m_context( &context )
{
}

float Timeline::TimeToX( float time ) const
{
	return m_laneLeft + ( time - m_viewStart ) * m_pixelsPerSecond;
}

float Timeline::XToTime( float x ) const
{
	return m_viewStart + ( x - m_laneLeft ) / m_pixelsPerSecond;
}

float Timeline::GetGridStep() const
{
	return editorcommon::plot::GetGridStep( MIN_GRID_SPACING / m_pixelsPerSecond );
}

float Timeline::GetEndTime() const
{
	if( m_context->animation->GetAnimation() != nullptr )
	{
		return m_context->animation->GetDuration();
	}
	float end = 0.f;
	for( const auto& track : m_context->session->GetTracks() )
	{
		for( const auto& marker : track.markers )
		{
			end = std::max( end, marker.time );
		}
		for( const auto& range : track.ranges )
		{
			end = std::max( end, range.endTime );
		}
		for( const auto& curve : track.curves )
		{
			for( const auto& key : curve.keys )
			{
				end = std::max( end, key.time );
			}
		}
	}
	return end;
}

std::optional<float> Timeline::FindNeighbor( bool next ) const
{
	std::vector<float> times;
	const auto& tracks = m_context->session->GetTracks();
	for( uint32_t t = 0; t < tracks.size(); ++t )
	{
		AddTimes( tracks[t], t, {}, times, false );
	}
	const auto time = m_context->playback->time;
	std::optional<float> best;
	for( const auto candidate : times )
	{
		if( next && candidate > time + TIME_EPSILON && ( !best || candidate < *best ) )
		{
			best = candidate;
		}
		if( !next && candidate < time - TIME_EPSILON && ( !best || candidate > *best ) )
		{
			best = candidate;
		}
	}
	return best;
}

bool Timeline::IsInteracting() const
{
	return m_drag != Drag::None;
}

void Timeline::Fit()
{
	auto end = GetEndTime();
	if( !( end > 0.f ) )
	{
		end = 1.f;
	}
	m_pixelsPerSecond = std::clamp( m_laneWidth * ( 1.f - TWO * FIT_MARGIN ) / end, MIN_PIXELS_PER_SECOND, MAX_PIXELS_PER_SECOND );
	m_viewStart = -m_laneWidth * FIT_MARGIN / m_pixelsPerSecond;
}

void Timeline::OnPlayed( float from, float to, bool wrapped )
{
	if( from == to && !wrapped )
	{
		return;
	}
	const auto now = ImGui::GetTime();
	const auto& tracks = m_context->session->GetTracks();
	for( uint32_t t = 0; t < tracks.size(); ++t )
	{
		for( uint32_t i = 0; i < tracks[t].markers.size(); ++i )
		{
			const auto time = tracks[t].markers[i].time;
			const bool passed = wrapped ? ( time > from || time <= to ) : ( time > from && time <= to );
			if( passed )
			{
				m_flashes[{ t, ItemKind::Marker, i }] = now;
			}
		}
	}
}

float Timeline::Snap( float time, const std::vector<ItemRef>& dragged ) const
{
	if( ImGui::GetIO().KeyShift )
	{
		return std::max( time, 0.f );
	}
	std::vector<float> targets = { m_context->playback->time, 0.f };
	if( m_context->animation->GetAnimation() != nullptr )
	{
		targets.push_back( m_context->animation->GetDuration() );
	}
	const auto& tracks = m_context->session->GetTracks();
	for( uint32_t t = 0; t < tracks.size(); ++t )
	{
		AddTimes( tracks[t], t, dragged, targets, true );
	}
	return SnapTime( time, GetGridStep(), targets, SNAP_DISTANCE / m_pixelsPerSecond );
}

void Timeline::Draw()
{
	DrawPlaybackBar();

	const auto& style = ImGui::GetStyle();
	const auto headerWidth = std::clamp( m_context->settings->trackHeaderWidth, MIN_HEADER_WIDTH, MAX_HEADER_WIDTH ) * m_context->uiScale;
	const auto left = ImGui::GetCursorScreenPos().x;
	const auto width = ImGui::GetContentRegionAvail().x;
	// The lanes always have a scrollbar, so that they line up with the scrubber
	const auto laneRight = left + width - style.ScrollbarSize;
	m_laneLeft = left + headerWidth;
	m_laneWidth = std::max( laneRight - m_laneLeft, 1.f );

	// Fit the view to new animations
	const auto duration = m_context->animation->GetAnimation() != nullptr ? m_context->animation->GetDuration() : 0.f;
	if( m_fitPending || duration != m_fittedDuration )
	{
		Fit();
		m_fitPending = false;
		m_fittedDuration = duration;
	}

	// Forget finished flashes
	const auto now = ImGui::GetTime();
	for( auto it = m_flashes.begin(); it != m_flashes.end(); )
	{
		it = now - it->second > FLASH_DURATION ? m_flashes.erase( it ) : std::next( it );
	}

	DrawRuler( m_laneLeft, laneRight );
	DrawLanes( headerWidth, laneRight );
}

void Timeline::DrawPlaybackBar()
{
	auto& playback = *m_context->playback;
	auto& session = *m_context->session;
	const auto end = GetEndTime();
	const auto tooltip = []( const char* text ) {
		if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
		{
			ImGui::SetTooltip( "%s", text );
		}
	};
	if( ImGui::Button( "|<" ) )
	{
		playback.time = 0.f;
	}
	tooltip( "Go to the start (Home)" );
	ImGui::SameLine();
	if( ImGui::Button( "<" ) )
	{
		if( const auto time = FindNeighbor( false ) )
		{
			playback.time = *time;
		}
	}
	tooltip( "Go to the previous marker or range end ([)" );
	ImGui::SameLine();
	ImGui::BeginDisabled( !( end > 0.f ) );
	if( ImGui::Button( playback.playing ? "Pause" : "Play" ) )
	{
		playback.playing = !playback.playing;
		if( playback.playing && playback.time >= end )
		{
			playback.time = 0.f;
		}
	}
	ImGui::EndDisabled();
	tooltip( "Play or pause (Space)" );
	ImGui::SameLine();
	if( ImGui::Button( ">" ) )
	{
		if( const auto time = FindNeighbor( true ) )
		{
			playback.time = *time;
		}
	}
	tooltip( "Go to the next marker or range end (])" );
	ImGui::SameLine();
	if( ImGui::Button( ">|" ) )
	{
		playback.time = end;
	}
	tooltip( "Go to the end (End)" );
	ImGui::SameLine();
	ImGui::Checkbox( "Loop", &playback.loop );
	ImGui::SameLine();
	ImGui::SetNextItemWidth( ImGui::GetFontSize() * SPEED_FIELD_WIDTH );
	ImGui::SliderFloat( "Speed", &playback.speed, Playback::MIN_SPEED, Playback::MAX_SPEED, "%.2fx", ImGuiSliderFlags_AlwaysClamp );
	ImGui::SameLine();
	ImGui::AlignTextToFramePadding();
	ImGui::Text( "%.3f s / %.3f s", static_cast<double>( playback.time ), static_cast<double>( end ) );

	// Edit buttons on the right
	const auto& style = ImGui::GetStyle();
	const auto buttonWidth = [&style]( const char* label ) { return ImGui::CalcTextSize( label ).x + style.FramePadding.x * TWO; };
	const auto rightWidth = buttonWidth( "Add Marker" ) + buttonWidth( "Add Range" ) + buttonWidth( "Fit" ) + style.ItemSpacing.x * TWO;
	ImGui::SameLine();
	ImGui::SetCursorPosX( ImGui::GetCursorPosX() + std::max( ImGui::GetContentRegionAvail().x - rightWidth, 0.f ) );
	const auto track = [&session]() {
		const auto& selection = session.GetSelection();
		if( session.GetTracks().empty() )
		{
			return session.AddTrack();
		}
		return std::min( selection.track.value_or( 0 ), static_cast<uint32_t>( session.GetTracks().size() - 1 ) );
	};
	ImGui::BeginDisabled( session.GetAnimation() == nullptr );
	if( ImGui::Button( "Add Marker" ) )
	{
		const ScopedEdit edit( session );
		session.AddMarker( track(), playback.time );
	}
	tooltip( "Add a marker at the playhead to the selected track (M). Double-click a lane to add one there." );
	ImGui::SameLine();
	if( ImGui::Button( "Add Range" ) )
	{
		const ScopedEdit edit( session );
		session.AddRange( track(), playback.time, playback.time + GetGridStep() * NEW_RANGE_GRID_STEPS );
	}
	tooltip( "Add a range at the playhead to the selected track. Ctrl+drag in a lane to add one there." );
	ImGui::EndDisabled();
	ImGui::SameLine();
	if( ImGui::Button( "Fit" ) )
	{
		Fit();
	}
	tooltip( "Show the whole animation" );
}

void Timeline::HandleZoomAndPan( float left, float right, bool ruler )
{
	const auto& io = ImGui::GetIO();
	if( io.KeyCtrl && io.MouseWheel != 0.f )
	{
		// Zoom around the time under the mouse
		const auto mouseX = std::clamp( io.MousePos.x, left, right );
		const auto time = XToTime( mouseX );
		m_pixelsPerSecond = std::clamp( m_pixelsPerSecond * std::pow( ZOOM_STEP, io.MouseWheel ), MIN_PIXELS_PER_SECOND, MAX_PIXELS_PER_SECOND );
		m_viewStart = time - ( mouseX - m_laneLeft ) / m_pixelsPerSecond;
		return;
	}
	auto pan = io.MouseWheelH;
	if( ruler || io.KeyShift )
	{
		pan += io.MouseWheel;
	}
	if( pan != 0.f )
	{
		m_viewStart -= pan * PAN_STEP / m_pixelsPerSecond;
	}
}

void Timeline::DrawGrid( ImDrawList& drawList, float top, float bottom, float left, float right, bool labels ) const
{
	const auto gridStep = GetGridStep();
	// Every few lines has a label, at least MIN_LABEL_SPACING pixels apart
	int64_t labelEvery = 1;
	for( const int64_t factor : { 2, 5, 10, 20, 50, 100, 200, 500, 1000 } )
	{
		if( static_cast<float>( labelEvery ) * gridStep * m_pixelsPerSecond >= MIN_LABEL_SPACING )
		{
			break;
		}
		labelEvery = factor;
	}
	const auto labelStep = static_cast<float>( labelEvery ) * gridStep;
	const auto first = static_cast<int64_t>( std::ceil( XToTime( left ) / gridStep ) );
	const auto to = XToTime( right );
	for( int64_t line = 0; line < MAX_GRID_LINES; ++line )
	{
		const auto index = first + line;
		// Computed from the line index, so that rounding errors don't add up
		const auto time = static_cast<float>( index ) * gridStep;
		if( time > to )
		{
			break;
		}
		const auto x = std::round( TimeToX( time ) );
		const bool labelled = index % labelEvery == 0;
		if( labels )
		{
			const auto height = labelled ? bottom - top : ( bottom - top ) * HALF * HALF;
			drawList.AddLine( { x, bottom - height }, { x, bottom }, labelled ? LABEL_GRID_COLOR : GRID_COLOR );
			if( labelled )
			{
				drawList.AddText( { x + ImGui::GetStyle().ItemInnerSpacing.x * HALF, top }, DIM_TEXT_COLOR, FormatTime( time, labelStep ).c_str() );
			}
		}
		else
		{
			drawList.AddLine( { x, top }, { x, bottom }, labelled ? LABEL_GRID_COLOR : GRID_COLOR );
		}
	}
}

void Timeline::DrawPlayhead( ImDrawList& drawList, float top, float bottom, float left, float right ) const
{
	const auto x = std::round( TimeToX( m_context->playback->time ) );
	if( x < left || x > right )
	{
		return;
	}
	drawList.AddLine( { x, top }, { x, bottom }, PLAYHEAD_COLOR, TWO );
}

void Timeline::DrawRuler( float laneLeft, float laneRight )
{
	auto& playback = *m_context->playback;
	const auto fontSize = ImGui::GetFontSize();
	const auto height = fontSize * RULER_HEIGHT;
	const auto origin = ImGui::GetCursorScreenPos();
	auto& drawList = *ImGui::GetWindowDrawList();

	// Header column: the splitter that changes its width
	drawList.AddRectFilled( origin, { laneLeft, origin.y + height }, RULER_COLOR );
	// The header names the animation whose tracks are shown
	const auto& animation = m_context->session->GetAnimationName();
	const auto header = animation.empty() ? std::string( "Tracks" ) : "Tracks of " + animation;
	drawList.PushClipRect( origin, { laneLeft, origin.y + height }, true );
	drawList.AddText( { origin.x + ImGui::GetStyle().FramePadding.x, origin.y + ( height - fontSize ) * HALF }, DIM_TEXT_COLOR, header.c_str() );
	drawList.PopClipRect();
	const auto splitter = SPLITTER_WIDTH * m_context->uiScale;
	ImGui::SetCursorScreenPos( { laneLeft - splitter, origin.y } );
	ImGui::InvisibleButton( "##headerSplitter", { splitter, height } );
	if( ImGui::IsItemHovered() || ImGui::IsItemActive() )
	{
		ImGui::SetMouseCursor( ImGuiMouseCursor_ResizeEW );
	}
	if( ImGui::IsItemActive() )
	{
		auto& width = m_context->settings->trackHeaderWidth;
		width = std::clamp( width + ImGui::GetIO().MouseDelta.x / m_context->uiScale, MIN_HEADER_WIDTH, MAX_HEADER_WIDTH );
	}

	// The scrubber
	ImGui::SetCursorScreenPos( { laneLeft, origin.y } );
	ImGui::InvisibleButton( "##scrubber", { laneRight - laneLeft, height } );
	if( ImGui::IsItemHovered() )
	{
		HandleZoomAndPan( laneLeft, laneRight, true );
	}
	if( ImGui::IsItemActivated() )
	{
		m_drag = Drag::Scrub;
		m_wasPlaying = playback.playing;
		playback.playing = false;
	}
	if( m_drag == Drag::Scrub )
	{
		if( ImGui::IsItemActive() )
		{
			const auto end = GetEndTime();
			playback.time = std::clamp( XToTime( ImGui::GetIO().MousePos.x ), 0.f, end > 0.f ? end : std::max( XToTime( laneRight ), 0.f ) );
		}
		else
		{
			m_drag = Drag::None;
			playback.playing = m_wasPlaying;
		}
	}
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) && m_drag == Drag::None )
	{
		ImGui::SetTooltip( "Click or drag to move the playhead. Ctrl+wheel zooms, the wheel pans." );
	}

	const ImVec2 min = { laneLeft, origin.y };
	const ImVec2 max = { laneRight, origin.y + height };
	drawList.PushClipRect( min, max, true );
	drawList.AddRectFilled( min, max, RULER_COLOR );
	if( m_context->animation->GetAnimation() != nullptr )
	{
		const auto endX = TimeToX( m_context->animation->GetDuration() );
		drawList.AddRectFilled( { std::max( endX, laneLeft ), min.y }, max, PAST_END_SHADE );
	}
	const auto startX = TimeToX( 0.f );
	if( startX > laneLeft )
	{
		drawList.AddRectFilled( min, { startX, max.y }, PAST_END_SHADE );
	}
	DrawGrid( drawList, min.y, max.y, laneLeft, laneRight, true );
	// Playhead with a handle
	const auto x = std::round( TimeToX( playback.time ) );
	const auto head = fontSize * HALF;
	drawList.AddTriangleFilled( { x - head, max.y - head }, { x + head, max.y - head }, { x, max.y }, PLAYHEAD_COLOR );
	drawList.AddLine( { x, min.y }, { x, max.y }, PLAYHEAD_COLOR, TWO );
	drawList.PopClipRect();

	ImGui::SetCursorScreenPos( { origin.x, max.y } );
}

void Timeline::DrawLanes( float headerWidth, float laneRight )
{
	auto& session = *m_context->session;
	const auto& io = ImGui::GetIO();
	const auto& tracks = session.GetTracks();
	const auto fontSize = ImGui::GetFontSize();
	const auto markerStrip = fontSize * MARKER_STRIP_HEIGHT;
	const auto rowHeight = fontSize * RANGE_ROW_HEIGHT;
	const auto padding = fontSize * LANE_PADDING;

	// The wheel zooms or pans instead of scrolling with Ctrl or Shift
	ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysVerticalScrollbar;
	if( io.KeyCtrl || io.KeyShift )
	{
		flags |= ImGuiWindowFlags_NoScrollWithMouse;
	}
	ImGui::PushStyleVar( ImGuiStyleVar_ItemSpacing, { 0.f, 0.f } );
	ImGui::BeginChild( "##lanes", { 0.f, 0.f }, ImGuiChildFlags_None, flags );
	ImGui::PopStyleVar();
	const auto origin = ImGui::GetCursorScreenPos();
	const auto visibleBottom = ImGui::GetWindowPos().y + ImGui::GetWindowSize().y;

	// Layout
	m_lanes.clear();
	m_items.clear();
	auto y = origin.y;
	for( uint32_t t = 0; t < tracks.size(); ++t )
	{
		const auto& track = tracks[t];
		LaneLayout lane;
		uint32_t rowCount = 0;
		lane.rangeRows = AssignRangeRows( track.ranges, rowCount );
		lane.top = y;
		lane.markersBottom = y + markerStrip + static_cast<float>( rowCount ) * rowHeight + padding;
		lane.bottom = lane.markersBottom;
		for( uint32_t i = 0; i < track.ranges.size(); ++i )
		{
			const auto& range = track.ranges[i];
			const auto top = lane.top + markerStrip + static_cast<float>( lane.rangeRows[i] ) * rowHeight;
			const auto x0 = TimeToX( range.beginTime );
			const auto x1 = std::max( TimeToX( range.endTime ), x0 + MIN_RANGE_WIDTH );
			m_items.push_back( { { t, ItemKind::Range, i }, { x0, top + 1.f }, { x1, top + rowHeight - 1.f } } );
		}
		for( uint32_t i = 0; i < track.markers.size(); ++i )
		{
			const auto x = TimeToX( track.markers[i].time );
			m_items.push_back( { { t, ItemKind::Marker, i }, { x - MARKER_GRAB_WIDTH, lane.top }, { x + MARKER_GRAB_WIDTH, lane.top + markerStrip } } );
		}
		for( uint32_t c = 0; IsExpanded( t ) && c < track.curves.size(); ++c )
		{
			const auto& curve = track.curves[c];
			CurveLaneLayout curveLane;
			curveLane.top = lane.bottom;
			curveLane.bottom = curveLane.top + fontSize * CURVE_LANE_HEIGHT;
			curveLane.values = GetCurveValueRange( *m_context, curve );
			for( uint32_t k = 0; k < curve.keys.size(); ++k )
			{
				const ImVec2 point = { TimeToX( curve.keys[k].time ), std::clamp( ValueToY( curveLane, curve.keys[k].value ), curveLane.top, curveLane.bottom ) };
				m_items.push_back( { { t, ItemKind::Key, k, c }, { point.x - KEY_GRAB_SIZE, point.y - KEY_GRAB_SIZE }, { point.x + KEY_GRAB_SIZE, point.y + KEY_GRAB_SIZE } } );
			}
			lane.bottom = curveLane.bottom;
			lane.curves.push_back( curveLane );
		}
		y = lane.bottom;
		m_lanes.push_back( std::move( lane ) );
	}
	const auto lanesBottom = y;

	// Headers
	for( uint32_t t = 0; t < tracks.size(); ++t )
	{
		DrawTrackHeader( t, { origin.x, m_lanes[t].top }, { origin.x + headerWidth, m_lanes[t].markersBottom } );
		for( uint32_t c = 0; c < m_lanes[t].curves.size(); ++c )
		{
			const auto& curveLane = m_lanes[t].curves[c];
			DrawCurveHeader( t, c, { origin.x, curveLane.top }, { origin.x + headerWidth, curveLane.bottom } );
		}
	}
	if( m_drag == Drag::ReorderTrack && !ImGui::IsMouseDown( ImGuiMouseButton_Left ) )
	{
		const auto target = HitLane( io.MousePos.y ).value_or( io.MousePos.y < origin.y ? 0 : static_cast<uint32_t>( tracks.size() - 1 ) );
		session.MoveTrack( m_dragTrack, target );
		m_drag = Drag::None;
	}

	// Lanes: input over the whole area, including below the lanes
	const ImVec2 inputMin = { m_laneLeft, origin.y };
	const ImVec2 inputMax = { laneRight, std::max( lanesBottom, visibleBottom ) };
	HandleLaneInput( inputMin, inputMax );

	auto& drawList = *ImGui::GetWindowDrawList();
	for( uint32_t t = 0; t < tracks.size(); ++t )
	{
		DrawLane( drawList, t, m_lanes[t], m_laneLeft, laneRight );
	}

	// Overlays
	drawList.PushClipRect( { m_laneLeft, ImGui::GetWindowPos().y }, { laneRight, visibleBottom }, true );
	DrawPlayhead( drawList, origin.y, std::max( lanesBottom, visibleBottom ), m_laneLeft, laneRight );
	if( m_drag == Drag::BoxSelect && m_dragMoved )
	{
		const ImVec2 boxMin = { std::min( m_dragStart.x, io.MousePos.x ), std::min( m_dragStart.y, io.MousePos.y ) };
		const ImVec2 boxMax = { std::max( m_dragStart.x, io.MousePos.x ), std::max( m_dragStart.y, io.MousePos.y ) };
		drawList.AddRectFilled( boxMin, boxMax, BOX_COLOR );
		drawList.AddRect( boxMin, boxMax, BOX_BORDER_COLOR );
	}
	if( m_drag == Drag::CreateRange && m_dragMoved && m_dragTrack < m_lanes.size() )
	{
		const auto end = Snap( XToTime( io.MousePos.x ), {} );
		const auto x0 = TimeToX( std::min( m_dragAnchor, end ) );
		const auto x1 = TimeToX( std::max( m_dragAnchor, end ) );
		const auto& lane = m_lanes[m_dragTrack];
		drawList.AddRectFilled( { x0, lane.top + markerStrip }, { std::max( x1, x0 + MIN_RANGE_WIDTH ), lane.markersBottom - padding }, editorcommon::plot::WithAlpha( RANGE_COLOR, RANGE_ALPHA ) );
		ImGui::SetTooltip( "%.3f s - %.3f s", static_cast<double>( std::min( m_dragAnchor, end ) ), static_cast<double>( std::max( m_dragAnchor, end ) ) );
	}
	drawList.PopClipRect();
	if( m_drag == Drag::ReorderTrack && !m_lanes.empty() )
	{
		const auto target = HitLane( io.MousePos.y ).value_or( io.MousePos.y < origin.y ? 0 : static_cast<uint32_t>( m_lanes.size() - 1 ) );
		const auto lineY = target > m_dragTrack ? m_lanes[target].bottom : m_lanes[target].top;
		drawList.AddLine( { origin.x, lineY }, { laneRight, lineY }, INSERT_COLOR, TWO );
	}

	// The button to add tracks below the lanes
	ImGui::SetCursorScreenPos( { origin.x + padding, lanesBottom + padding } );
	const bool hasAnimation = session.GetAnimation() != nullptr;
	ImGui::BeginDisabled( !hasAnimation );
	if( ImGui::SmallButton( "+ Add Track" ) )
	{
		session.AddTrack();
	}
	ImGui::EndDisabled();
	if( tracks.empty() )
	{
		ImGui::SetCursorScreenPos( { m_laneLeft + padding, lanesBottom + padding } );
		ImGui::TextDisabled( hasAnimation ? "Add a track to add markers to it." : "Add an animation in the File panel to add markers to it." );
	}
	ImGui::EndChild();
}

void Timeline::DrawTrackHeader( uint32_t track, const ImVec2& min, const ImVec2& max )
{
	auto& session = *m_context->session;
	const auto& style = ImGui::GetStyle();
	auto& drawList = *ImGui::GetWindowDrawList();
	drawList.AddRectFilled( min, max, GetLaneColor( track, session.GetSelection().track == track ) );
	drawList.AddLine( { min.x, max.y - 1.f }, { max.x, max.y - 1.f }, RULER_COLOR );
	ImGui::PushID( static_cast<int>( track ) );

	const auto fontSize = ImGui::GetFontSize();
	const auto handleWidth = fontSize * HANDLE_WIDTH;
	const auto centerY = min.y + fontSize * MARKER_STRIP_HEIGHT * HALF;
	DrawTrackHandle( track, min, { min.x + handleWidth, max.y }, centerY );

	// The button that shows or hides the curves, the name, and the add curve and delete buttons on the right
	auto nameLeft = min.x + handleWidth;
	if( !session.GetTracks()[track].curves.empty() )
	{
		const bool expanded = IsExpanded( track );
		ImGui::SetCursorScreenPos( { nameLeft, centerY - ImGui::GetFrameHeight() * HALF } );
		if( ImGui::ArrowButton( "##expand", expanded ? ImGuiDir_Down : ImGuiDir_Right ) )
		{
			SetExpanded( track, !expanded );
		}
		if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
		{
			ImGui::SetTooltip( expanded ? "Hide the curves of the track" : "Show the curves of the track" );
		}
		nameLeft += ImGui::GetFrameHeight() + style.ItemInnerSpacing.x;
	}
	const auto buttonWidth = [&style]( const char* label ) { return ImGui::CalcTextSize( label ).x + style.FramePadding.x * TWO; };
	const auto buttonsWidth = buttonWidth( "+~" ) + buttonWidth( "x" ) + style.ItemSpacing.x * HALF;
	const ImVec2 nameMin = { nameLeft, min.y };
	const ImVec2 nameMax = { std::max( max.x - buttonsWidth - style.ItemSpacing.x, nameMin.x + 1.f ), max.y };
	DrawTrackName( track, nameMin, nameMax, centerY );
	ImGui::SetCursorScreenPos( { max.x - buttonsWidth - style.ItemSpacing.x * HALF, centerY - ImGui::GetFrameHeight() * HALF } );
	if( ImGui::SmallButton( "+~" ) )
	{
		SetExpanded( track, true );
		session.AddCurve( track );
	}
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "Add a curve to the track" );
	}
	ImGui::SameLine( 0.f, style.ItemSpacing.x * HALF );
	if( ImGui::SmallButton( "x" ) )
	{
		session.RemoveTrack( track );
	}
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "Delete the track with its markers and curves" );
	}
	ImGui::PopID();
}

void Timeline::DrawTrackHandle( uint32_t track, const ImVec2& min, const ImVec2& max, float centerY )
{
	auto& drawList = *ImGui::GetWindowDrawList();
	ImGui::SetCursorScreenPos( min );
	ImGui::InvisibleButton( "##handle", { max.x - min.x, max.y - min.y } );
	if( ImGui::IsItemHovered() || ImGui::IsItemActive() )
	{
		ImGui::SetMouseCursor( ImGuiMouseCursor_ResizeNS );
	}
	if( ImGui::IsItemActivated() )
	{
		m_drag = Drag::ReorderTrack;
		m_dragTrack = track;
		m_context->session->SelectTrack( track );
	}
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) && m_drag == Drag::None )
	{
		ImGui::SetTooltip( "Drag to reorder the tracks" );
	}
	const auto centerX = ( min.x + max.x ) * HALF;
	const auto halfWidth = ImGui::GetFontSize() * HALF * HALF;
	for( int line = -1; line <= 1; ++line )
	{
		const auto lineY = centerY + static_cast<float>( line ) * halfWidth;
		drawList.AddLine( { centerX - halfWidth, lineY }, { centerX + halfWidth, lineY }, DIM_TEXT_COLOR );
	}
}

void Timeline::DrawTrackName( uint32_t track, const ImVec2& min, const ImVec2& max, float centerY )
{
	auto& session = *m_context->session;
	const auto& tracks = session.GetTracks();
	if( m_renamedTrack == track )
	{
		ImGui::SetCursorScreenPos( { min.x, centerY - ImGui::GetFrameHeight() * HALF } );
		ImGui::SetNextItemWidth( max.x - min.x );
		if( m_focusRename )
		{
			ImGui::SetKeyboardFocusHere();
			m_focusRename = false;
		}
		const bool entered = ImGui::InputText( "##rename", &m_renameText, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll );
		if( entered || ImGui::IsItemDeactivated() )
		{
			if( !ImGui::IsKeyPressed( ImGuiKey_Escape ) )
			{
				session.RenameTrack( track, m_renameText );
			}
			m_renamedTrack.reset();
		}
		return;
	}
	ImGui::SetCursorScreenPos( min );
	ImGui::InvisibleButton( "##name", { max.x - min.x, max.y - min.y } );
	if( ImGui::IsItemClicked() )
	{
		session.SelectTrack( track );
	}
	if( ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked( ImGuiMouseButton_Left ) )
	{
		m_renamedTrack = track;
		m_renameText = tracks[track].name;
		m_focusRename = true;
	}
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "%s\n%zu markers, %zu ranges, %zu curves\nDouble-click to rename", tracks[track].name.c_str(), tracks[track].markers.size(), tracks[track].ranges.size(), tracks[track].curves.size() );
	}
	auto& drawList = *ImGui::GetWindowDrawList();
	drawList.PushClipRect( min, max, true );
	drawList.AddText( { min.x, centerY - ImGui::GetFontSize() * HALF }, TEXT_COLOR, tracks[track].name.c_str() );
	drawList.PopClipRect();
}

void Timeline::DrawCurveRename( uint32_t track, uint32_t curve, const ImVec2& min, const ImVec2& max, float nameY )
{
	auto& session = *m_context->session;
	ImGui::SetCursorScreenPos( { min.x, nameY - ImGui::GetFrameHeight() * HALF } );
	ImGui::SetNextItemWidth( max.x - min.x );
	if( m_focusRename )
	{
		ImGui::SetKeyboardFocusHere();
		m_focusRename = false;
	}
	const bool entered = ImGui::InputText( "##rename", &m_renameText, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll );
	if( !entered && !ImGui::IsItemDeactivated() )
	{
		return;
	}
	if( !ImGui::IsKeyPressed( ImGuiKey_Escape ) && !session.RenameCurve( track, curve, m_renameText ) )
	{
		m_context->SetStatus( m_renameText.empty() ? "Curves need a name" : "The animation has a curve '" + m_renameText + "' already", true );
	}
	m_renamedCurve.reset();
}

void Timeline::DrawCurveName( uint32_t track, uint32_t curve, const ImVec2& min, const ImVec2& max, float nameY )
{
	auto& session = *m_context->session;
	const auto& data = *session.GetCurve( track, curve );
	const auto fontSize = ImGui::GetFontSize();
	ImGui::SetCursorScreenPos( min );
	ImGui::InvisibleButton( "##curveName", { max.x - min.x, max.y - min.y } );
	if( ImGui::IsItemClicked() )
	{
		session.SelectCurve( track, curve );
	}
	if( ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked( ImGuiMouseButton_Left ) )
	{
		m_renamedCurve = std::make_pair( track, curve );
		m_renameText = data.name;
		m_focusRename = true;
	}
	const auto& overridden = m_context->animation->GetOtherCurveNames();
	const bool overrides = std::binary_search( overridden.begin(), overridden.end(), data.name );
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "Curve %s\n%zu keys, %s\n%sDouble-click to rename, double-click the lane to add a key", data.name.c_str(), data.keys.size(), data.interpolation == cmf::Interpolation::Step ? "step" : "linear", overrides ? "Replaces the curve of the CMF animation with this name\n" : "" );
	}
	auto& drawList = *ImGui::GetWindowDrawList();
	drawList.PushClipRect( min, max, true );
	auto textX = min.x;
	if( overrides )
	{
		drawList.AddText( { textX, nameY - fontSize * HALF }, WARNING_COLOR, "(!)" );
		textX += ImGui::CalcTextSize( "(!) " ).x;
	}
	drawList.AddText( { textX, nameY - fontSize * HALF }, TEXT_COLOR, data.name.c_str() );
	std::array<char, TEXT_SIZE> value = {};
	std::snprintf( value.data(), value.size(), "%.3f", static_cast<double>( EvaluateCurve( data, m_context->playback->time ) ) );
	drawList.AddText( { min.x, nameY + fontSize * HALF + ImGui::GetStyle().ItemInnerSpacing.y }, DIM_TEXT_COLOR, value.data() );
	drawList.PopClipRect();
}

const Timeline::ItemLayout* Timeline::HitItem( const ImVec2& point, std::optional<bool>& rangeEnd ) const
{
	rangeEnd.reset();
	const ItemLayout* best = nullptr;
	float bestDistance = 0.f;
	for( const auto& layout : m_items )
	{
		const bool isRange = layout.item.kind == ItemKind::Range;
		const auto grab = isRange ? RANGE_EDGE_DISTANCE : 0.f;
		if( point.x < layout.min.x - grab || point.x > layout.max.x + grab || point.y < layout.min.y || point.y > layout.max.y )
		{
			continue;
		}
		if( !isRange )
		{
			// The closest marker wins; markers are drawn over ranges
			const auto distance = std::abs( point.x - ( layout.min.x + layout.max.x ) * HALF );
			if( best == nullptr || best->item.kind == ItemKind::Range || distance < bestDistance )
			{
				best = &layout;
				bestDistance = distance;
				rangeEnd.reset();
			}
			continue;
		}
		if( best != nullptr && best->item.kind == ItemKind::Marker )
		{
			continue;
		}
		best = &layout;
		if( std::abs( point.x - layout.max.x ) <= RANGE_EDGE_DISTANCE )
		{
			rangeEnd = true;
		}
		else if( std::abs( point.x - layout.min.x ) <= RANGE_EDGE_DISTANCE )
		{
			rangeEnd = false;
		}
		else
		{
			rangeEnd.reset();
		}
	}
	return best;
}

std::optional<uint32_t> Timeline::HitLane( float y ) const
{
	for( uint32_t t = 0; t < m_lanes.size(); ++t )
	{
		if( y >= m_lanes[t].top && y < m_lanes[t].bottom )
		{
			return t;
		}
	}
	return std::nullopt;
}

std::optional<std::pair<uint32_t, uint32_t>> Timeline::HitCurveLane( float y ) const
{
	const auto track = HitLane( y );
	if( !track )
	{
		return std::nullopt;
	}
	const auto& curves = m_lanes[*track].curves;
	for( uint32_t c = 0; c < curves.size(); ++c )
	{
		if( y >= curves[c].top && y < curves[c].bottom )
		{
			return std::make_pair( *track, c );
		}
	}
	return std::nullopt;
}

float Timeline::ValueToY( const CurveLaneLayout& layout, float value )
{
	const auto padding = ImGui::GetFontSize() * CURVE_PADDING;
	const auto height = std::max( layout.bottom - layout.top - padding * TWO, 1.f );
	const auto span = layout.values.max - layout.values.min;
	const auto t = span > 0.f ? ( value - layout.values.min ) / span : HALF;
	return layout.bottom - padding - t * height;
}

float Timeline::YToValue( const CurveLaneLayout& layout, float y )
{
	const auto padding = ImGui::GetFontSize() * CURVE_PADDING;
	const auto height = std::max( layout.bottom - layout.top - padding * TWO, 1.f );
	return layout.values.min + ( layout.bottom - padding - y ) / height * ( layout.values.max - layout.values.min );
}

bool Timeline::IsExpanded( uint32_t track ) const
{
	const auto& tracks = m_context->session->GetTracks();
	return track < tracks.size() && m_collapsed.count( { m_context->session->GetAnimationName(), tracks[track].name } ) == 0;
}

void Timeline::SetExpanded( uint32_t track, bool expanded )
{
	const auto& tracks = m_context->session->GetTracks();
	if( track >= tracks.size() )
	{
		return;
	}
	auto key = std::make_pair( m_context->session->GetAnimationName(), tracks[track].name );
	if( expanded )
	{
		m_collapsed.erase( key );
	}
	else
	{
		m_collapsed.insert( std::move( key ) );
	}
}

void Timeline::HandleLaneInput( const ImVec2& min, const ImVec2& max )
{
	const auto& io = ImGui::GetIO();
	ImGui::SetCursorScreenPos( min );
	ImGui::InvisibleButton( "##laneInput", { std::max( max.x - min.x, 1.f ), std::max( max.y - min.y, 1.f ) }, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle );
	const bool hovered = ImGui::IsItemHovered();
	const auto mouse = io.MousePos;
	if( hovered )
	{
		HandleZoomAndPan( min.x, max.x, false );
	}

	std::optional<bool> rangeEnd;
	const auto* hit = hovered ? HitItem( mouse, rangeEnd ) : nullptr;
	if( hovered && m_drag == Drag::None && hit != nullptr )
	{
		if( rangeEnd )
		{
			ImGui::SetMouseCursor( ImGuiMouseCursor_ResizeEW );
		}
		else
		{
			ImGui::SetMouseCursor( ImGuiMouseCursor_Hand );
			ShowItemTooltip( hit->item );
		}
	}

	if( hovered && ImGui::IsMouseClicked( ImGuiMouseButton_Middle ) )
	{
		m_drag = Drag::Pan;
	}
	if( hovered && ImGui::IsMouseDoubleClicked( ImGuiMouseButton_Left ) )
	{
		OnLaneDoubleClick( hit, mouse );
	}
	else if( hovered && ImGui::IsMouseClicked( ImGuiMouseButton_Left ) )
	{
		StartLaneDrag( hit, rangeEnd, mouse );
	}

	if( m_drag == Drag::Scrub || m_drag == Drag::ReorderTrack || m_drag == Drag::None )
	{
		return;
	}
	if( ImGui::IsMouseDown( ImGuiMouseButton_Left ) || ( m_drag == Drag::Pan && ImGui::IsMouseDown( ImGuiMouseButton_Middle ) ) )
	{
		UpdateLaneDrag( mouse );
	}
	else
	{
		EndLaneDrag( mouse );
		m_drag = Drag::None;
	}
}

void Timeline::OnLaneDoubleClick( const ItemLayout* hit, const ImVec2& mouse )
{
	auto& session = *m_context->session;
	if( hit != nullptr )
	{
		// Double-clicking an item moves the playhead to it
		m_context->playback->time = session.GetItemTime( hit->item );
	}
	else if( const auto curveLane = HitCurveLane( mouse.y ) )
	{
		const auto [track, curve] = *curveLane;
		session.AddKey( track, curve, Snap( XToTime( mouse.x ), {} ), YToValue( m_lanes[track].curves[curve], mouse.y ) );
	}
	else if( const auto lane = HitLane( mouse.y ) )
	{
		session.AddMarker( *lane, Snap( XToTime( mouse.x ), {} ) );
	}
	m_drag = Drag::None;
}

void Timeline::StartLaneDrag( const ItemLayout* hit, const std::optional<bool>& rangeEnd, const ImVec2& mouse )
{
	auto& session = *m_context->session;
	m_dragStart = mouse;
	m_dragMoved = false;
	const bool add = ImGui::GetIO().KeyCtrl;
	if( hit != nullptr && rangeEnd )
	{
		session.Select( hit->item, false );
		m_drag = Drag::RangeEdge;
		m_dragItem = hit->item;
		m_dragEnd = *rangeEnd;
		session.BeginEdit();
		return;
	}
	if( hit != nullptr && add )
	{
		session.Select( hit->item, true );
		return;
	}
	if( hit != nullptr )
	{
		if( !session.IsSelected( hit->item ) )
		{
			session.Select( hit->item, false );
		}
		m_drag = Drag::MoveItems;
		m_dragItem = hit->item;
		m_dragAnchor = session.GetItemTime( hit->item );
		m_dragValuePerPixel = 0.f;
		if( hit->item.kind == ItemKind::Key && hit->item.track < m_lanes.size() && hit->item.curve < m_lanes[hit->item.track].curves.size() )
		{
			const auto& curveLane = m_lanes[hit->item.track].curves[hit->item.curve];
			m_dragValuePerPixel = YToValue( curveLane, 0.f ) - YToValue( curveLane, 1.f );
		}
		session.BeginEdit();
		return;
	}
	const auto lane = HitLane( mouse.y );
	if( lane && add && !HitCurveLane( mouse.y ) )
	{
		m_drag = Drag::CreateRange;
		m_dragTrack = *lane;
		m_dragAnchor = Snap( XToTime( mouse.x ), {} );
		return;
	}
	m_drag = Drag::BoxSelect;
	m_boxBase = add ? session.GetSelection().items : std::vector<ItemRef>();
}

void Timeline::UpdateLaneDrag( const ImVec2& mouse )
{
	auto& session = *m_context->session;
	const auto& io = ImGui::GetIO();
	m_dragMoved = m_dragMoved || std::abs( mouse.x - m_dragStart.x ) > io.MouseDragThreshold || std::abs( mouse.y - m_dragStart.y ) > io.MouseDragThreshold;
	switch( m_drag )
	{
	case Drag::MoveItems:
		if( m_dragMoved )
		{
			auto dx = mouse.x - m_dragStart.x;
			auto dy = mouse.y - m_dragStart.y;
			const bool key = m_dragItem.kind == ItemKind::Key;
			// Shift moves keys along one axis
			if( key && io.KeyShift && std::abs( dx ) >= std::abs( dy ) )
			{
				dy = 0.f;
			}
			else if( key && io.KeyShift )
			{
				dx = 0.f;
			}
			const auto target = m_dragAnchor + dx / m_pixelsPerSecond;
			session.MoveSelection( Snap( target, session.GetSelection().items ) - m_dragAnchor, key ? -dy * m_dragValuePerPixel : 0.f );
			if( const auto* dragged = session.GetKey( m_dragItem ) )
			{
				ImGui::SetTooltip( "%.3f s, %.3f", static_cast<double>( dragged->time ), static_cast<double>( dragged->value ) );
			}
			else
			{
				ImGui::SetTooltip( "%.3f s", static_cast<double>( session.GetItemTime( m_dragItem ) ) );
			}
		}
		break;
	case Drag::RangeEdge:
		session.SetRangeTime( m_dragItem, m_dragEnd, Snap( XToTime( mouse.x ), { m_dragItem } ) );
		if( const auto* range = session.GetRange( m_dragItem ) )
		{
			ImGui::SetTooltip( "%.3f s - %.3f s", static_cast<double>( range->beginTime ), static_cast<double>( range->endTime ) );
		}
		break;
	case Drag::BoxSelect:
		if( m_dragMoved )
		{
			UpdateBoxSelection( mouse );
		}
		break;
	case Drag::Pan:
		m_viewStart -= io.MouseDelta.x / m_pixelsPerSecond;
		ImGui::SetScrollY( ImGui::GetScrollY() - io.MouseDelta.y );
		break;
	default:
		break;
	}
}

void Timeline::UpdateBoxSelection( const ImVec2& mouse )
{
	auto& session = *m_context->session;
	const ImVec2 boxMin = { std::min( m_dragStart.x, mouse.x ), std::min( m_dragStart.y, mouse.y ) };
	const ImVec2 boxMax = { std::max( m_dragStart.x, mouse.x ), std::max( m_dragStart.y, mouse.y ) };
	auto items = m_boxBase;
	for( const auto& layout : m_items )
	{
		if( Overlaps( boxMin, boxMax, layout.min, layout.max ) )
		{
			items.push_back( layout.item );
		}
	}
	const auto track = session.GetSelection().track;
	session.SetSelection( std::move( items ) );
	if( session.GetSelection().items.empty() && track )
	{
		session.SelectTrack( *track );
	}
}

void Timeline::EndLaneDrag( const ImVec2& mouse )
{
	auto& session = *m_context->session;
	switch( m_drag )
	{
	case Drag::MoveItems:
		session.EndEdit();
		if( !m_dragMoved )
		{
			// A click on one of several selected items selects only it
			session.Select( m_dragItem, false );
		}
		break;
	case Drag::RangeEdge:
		session.EndEdit();
		break;
	case Drag::BoxSelect:
		if( !m_dragMoved )
		{
			// A click on an empty part of a lane selects its track or curve
			if( const auto curveLane = HitCurveLane( m_dragStart.y ) )
			{
				session.SelectCurve( curveLane->first, curveLane->second );
			}
			else if( const auto lane = HitLane( m_dragStart.y ) )
			{
				session.SelectTrack( *lane );
			}
			else
			{
				session.ClearSelection();
			}
		}
		break;
	case Drag::CreateRange:
		if( m_dragMoved )
		{
			const auto end = Snap( XToTime( mouse.x ), {} );
			if( end != m_dragAnchor )
			{
				session.AddRange( m_dragTrack, m_dragAnchor, end );
			}
		}
		break;
	default:
		break;
	}
}

void Timeline::DrawLane( ImDrawList& drawList, uint32_t track, const LaneLayout& lane, float left, float right )
{
	const auto& session = *m_context->session;
	const auto& animation = *m_context->animation;
	const ImVec2 min = { left, lane.top };
	const ImVec2 max = { right, lane.markersBottom };

	drawList.PushClipRect( min, max, true );
	drawList.AddRectFilled( min, max, GetLaneColor( track, session.GetSelection().track == track && !session.GetSelection().curve ) );
	if( animation.GetAnimation() != nullptr )
	{
		drawList.AddRectFilled( { std::max( TimeToX( animation.GetDuration() ), left ), min.y }, max, PAST_END_SHADE );
	}
	const auto startX = TimeToX( 0.f );
	if( startX > left )
	{
		drawList.AddRectFilled( min, { startX, max.y }, PAST_END_SHADE );
	}
	DrawGrid( drawList, min.y, max.y, left, right, false );
	drawList.AddLine( { min.x, max.y - 1.f }, { max.x, max.y - 1.f }, RULER_COLOR );
	DrawRanges( drawList, track );
	DrawMarkers( drawList, track, lane, right );
	drawList.PopClipRect();
	for( uint32_t c = 0; c < lane.curves.size(); ++c )
	{
		DrawCurveLane( drawList, track, c, lane.curves[c], left, right );
	}
}

void Timeline::DrawCurveLane( ImDrawList& drawList, uint32_t track, uint32_t curve, const CurveLaneLayout& layout, float left, float right ) const
{
	const auto& session = *m_context->session;
	const auto& animation = *m_context->animation;
	const auto* data = session.GetCurve( track, curve );
	if( data == nullptr )
	{
		return;
	}
	const auto& selection = session.GetSelection();
	const ImVec2 min = { left, layout.top };
	const ImVec2 max = { right, layout.bottom };
	drawList.PushClipRect( min, max, true );
	drawList.AddRectFilled( min, max, GetCurveLaneColor( selection.track == track && selection.curve == curve ) );
	if( animation.GetAnimation() != nullptr )
	{
		drawList.AddRectFilled( { std::max( TimeToX( animation.GetDuration() ), left ), min.y }, max, PAST_END_SHADE );
	}
	const auto startX = TimeToX( 0.f );
	if( startX > left )
	{
		drawList.AddRectFilled( min, { startX, max.y }, PAST_END_SHADE );
	}
	DrawGrid( drawList, min.y, max.y, left, right, false );
	drawList.AddLine( { min.x, max.y - 1.f }, { max.x, max.y - 1.f }, RULER_COLOR );
	if( layout.values.min < 0.f && layout.values.max > 0.f )
	{
		const auto zeroY = std::round( ValueToY( layout, 0.f ) );
		drawList.AddLine( { min.x, zeroY }, { max.x, zeroY }, ZERO_LINE_COLOR );
	}
	// The values of the lane at its top and bottom
	const auto& style = ImGui::GetStyle();
	std::array<char, TEXT_SIZE> text = {};
	std::snprintf( text.data(), text.size(), "%g", static_cast<double>( layout.values.max ) );
	drawList.AddText( { left + style.ItemInnerSpacing.x, min.y }, DIM_TEXT_COLOR, text.data() );
	std::snprintf( text.data(), text.size(), "%g", static_cast<double>( layout.values.min ) );
	drawList.AddText( { left + style.ItemInnerSpacing.x, max.y - ImGui::GetFontSize() }, DIM_TEXT_COLOR, text.data() );

	// The curve, from the left edge to the right edge, with the keys in time order
	auto keys = data->keys;
	std::stable_sort( keys.begin(), keys.end(), []( const CurveKey& a, const CurveKey& b ) { return a.time < b.time; } );
	if( !keys.empty() )
	{
		std::vector<ImVec2> points;
		points.emplace_back( left, ValueToY( layout, keys.front().value ) );
		for( size_t k = 0; k < keys.size(); ++k )
		{
			const ImVec2 point = { TimeToX( keys[k].time ), ValueToY( layout, keys[k].value ) };
			if( k > 0 && data->interpolation == cmf::Interpolation::Step )
			{
				points.emplace_back( point.x, points.back().y );
			}
			points.push_back( point );
		}
		points.emplace_back( right, points.back().y );
		drawList.AddPolyline( points.data(), static_cast<int>( points.size() ), CURVE_COLOR, ImDrawFlags_None, TWO );
	}
	const auto radius = ImGui::GetFontSize() * KEY_RADIUS;
	for( uint32_t k = 0; k < data->keys.size(); ++k )
	{
		const auto& key = data->keys[k];
		const ImVec2 center = { std::round( TimeToX( key.time ) ), std::clamp( ValueToY( layout, key.value ), min.y, max.y ) };
		const auto color = IsPastEnd( key.time ) ? PAST_END_COLOR : CURVE_COLOR;
		drawList.AddCircleFilled( center, radius, color );
		if( session.IsSelected( { track, ItemKind::Key, k, curve } ) )
		{
			drawList.AddCircle( center, radius + 1.f, SELECTED_COLOR, 0, TWO );
		}
	}
	drawList.PopClipRect();
}

void Timeline::DrawCurveHeader( uint32_t track, uint32_t curve, const ImVec2& min, const ImVec2& max )
{
	auto& session = *m_context->session;
	const auto* data = session.GetCurve( track, curve );
	if( data == nullptr )
	{
		return;
	}
	const auto& style = ImGui::GetStyle();
	const auto& selection = session.GetSelection();
	auto& drawList = *ImGui::GetWindowDrawList();
	drawList.AddRectFilled( min, max, GetCurveLaneColor( selection.track == track && selection.curve == curve ) );
	drawList.AddLine( { min.x, max.y - 1.f }, { max.x, max.y - 1.f }, RULER_COLOR );
	ImGui::PushID( static_cast<int>( track ) );
	ImGui::PushID( static_cast<int>( curve ) + 1 );
	const auto fontSize = ImGui::GetFontSize();
	const auto nameY = min.y + fontSize * MARKER_STRIP_HEIGHT * HALF;
	const ImVec2 nameMin = { min.x + fontSize * ( HANDLE_WIDTH + CURVE_INDENT ), min.y };
	const auto deleteWidth = ImGui::CalcTextSize( "x" ).x + style.FramePadding.x * TWO;
	const ImVec2 nameMax = { std::max( max.x - deleteWidth - style.ItemSpacing.x, nameMin.x + 1.f ), max.y };

	if( m_renamedCurve == std::make_pair( track, curve ) )
	{
		DrawCurveRename( track, curve, nameMin, nameMax, nameY );
	}
	else
	{
		DrawCurveName( track, curve, nameMin, nameMax, nameY );
	}
	ImGui::SetCursorScreenPos( { max.x - deleteWidth - style.ItemSpacing.x * HALF, nameY - ImGui::GetFrameHeight() * HALF } );
	if( ImGui::SmallButton( "x" ) )
	{
		session.RemoveCurve( track, curve );
	}
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "Delete the curve with its keys" );
	}
	ImGui::PopID();
	ImGui::PopID();
}

bool Timeline::IsPastEnd( float time ) const
{
	const auto& animation = *m_context->animation;
	return animation.GetAnimation() != nullptr && time > animation.GetDuration();
}

void Timeline::DrawRanges( ImDrawList& drawList, uint32_t track ) const
{
	const auto& session = *m_context->session;
	const auto& ranges = session.GetTracks()[track].ranges;
	const auto fontSize = ImGui::GetFontSize();
	const auto rounding = fontSize * HALF * HALF;
	// Names go inside the ranges, clipped to them
	for( const auto& layout : m_items )
	{
		if( layout.item.track != track || layout.item.kind != ItemKind::Range )
		{
			continue;
		}
		const auto& range = ranges[layout.item.index];
		const bool selected = session.IsSelected( layout.item );
		const auto color = IsPastEnd( range.endTime ) ? PAST_END_COLOR : RANGE_COLOR;
		drawList.AddRectFilled( layout.min, layout.max, editorcommon::plot::WithAlpha( color, selected ? SELECTED_RANGE_ALPHA : RANGE_ALPHA ), rounding );
		drawList.AddRect( layout.min, layout.max, selected ? SELECTED_COLOR : color, rounding, 0, selected ? TWO : 1.f );
		drawList.PushClipRect( layout.min, layout.max, true );
		drawList.AddText( { layout.min.x + rounding, layout.min.y + ( layout.max.y - layout.min.y - fontSize ) * HALF }, TEXT_COLOR, range.name.c_str() );
		drawList.PopClipRect();
	}
}

void Timeline::DrawMarkers( ImDrawList& drawList, uint32_t track, const LaneLayout& lane, float right ) const
{
	const auto& session = *m_context->session;
	const auto& markers = session.GetTracks()[track].markers;
	const auto fontSize = ImGui::GetFontSize();
	// Markers in time order, so that a name is drawn only when it fits before the next marker
	std::vector<uint32_t> order( markers.size() );
	std::iota( order.begin(), order.end(), 0u );
	std::stable_sort( order.begin(), order.end(), [&markers]( uint32_t a, uint32_t b ) { return markers[a].time < markers[b].time; } );
	const auto headSize = fontSize * MARKER_HEAD_SIZE;
	const auto headY = lane.top + fontSize * MARKER_STRIP_HEIGHT * HALF;
	for( size_t o = 0; o < order.size(); ++o )
	{
		const auto index = order[o];
		const auto& marker = markers[index];
		const ItemRef item{ track, ItemKind::Marker, index };
		const bool selected = session.IsSelected( item );
		const auto x = std::round( TimeToX( marker.time ) );
		const auto color = IsPastEnd( marker.time ) ? PAST_END_COLOR : MARKER_COLOR;
		drawList.AddLine( { x, headY }, { x, lane.markersBottom }, editorcommon::plot::WithAlpha( color, MARKER_LINE_ALPHA ) );
		DrawFlash( drawList, item, { x, headY }, headSize, color );
		const std::array<ImVec2, 4> diamond = { ImVec2( x, headY - headSize ), ImVec2( x + headSize, headY ), ImVec2( x, headY + headSize ), ImVec2( x - headSize, headY ) };
		drawList.AddConvexPolyFilled( diamond.data(), static_cast<int>( diamond.size() ), color );
		if( selected )
		{
			drawList.AddPolyline( diamond.data(), static_cast<int>( diamond.size() ), SELECTED_COLOR, ImDrawFlags_Closed, TWO );
		}
		const auto textSize = ImGui::CalcTextSize( marker.name.c_str() );
		const auto nextX = o + 1 < order.size() ? TimeToX( markers[order[o + 1]].time ) : right;
		if( nextX - x > textSize.x + headSize * TWO + fontSize * HALF )
		{
			drawList.AddText( { x + headSize + fontSize * HALF * HALF, headY - textSize.y * HALF }, selected ? SELECTED_COLOR : TEXT_COLOR, marker.name.c_str() );
		}
	}
}

void Timeline::DrawFlash( ImDrawList& drawList, const ItemRef& item, const ImVec2& center, float size, ImU32 color ) const
{
	const auto flash = m_flashes.find( item );
	if( flash == m_flashes.end() )
	{
		return;
	}
	// A circle that grows and fades
	const auto age = static_cast<float>( ( ImGui::GetTime() - flash->second ) / FLASH_DURATION );
	if( age < 1.f )
	{
		drawList.AddCircleFilled( center, size * ( 1.f + TWO * age ), editorcommon::plot::WithAlpha( color, static_cast<int>( OPAQUE_ALPHA * ( 1.f - age ) ) ) );
	}
}

void Timeline::ShowItemTooltip( const ItemRef& item ) const
{
	const auto& session = *m_context->session;
	const auto& tracks = session.GetTracks();
	ImGui::BeginTooltip();
	if( const auto* marker = session.GetMarker( item ) )
	{
		ImGui::Text( "Marker %s", marker->name.c_str() );
		ImGui::TextDisabled( "%.3f s, track %s", static_cast<double>( marker->time ), tracks[item.track].name.c_str() );
		if( !marker->stringArgument.empty() || marker->numericArgument != 0.f )
		{
			ImGui::Text( "Arguments: \"%s\", %g", marker->stringArgument.c_str(), static_cast<double>( marker->numericArgument ) );
		}
	}
	else if( const auto* range = session.GetRange( item ) )
	{
		ImGui::Text( "Range %s", range->name.c_str() );
		ImGui::TextDisabled( "%.3f s - %.3f s, track %s", static_cast<double>( range->beginTime ), static_cast<double>( range->endTime ), tracks[item.track].name.c_str() );
		if( !range->stringArgument.empty() || range->numericArgument != 0.f )
		{
			ImGui::Text( "Arguments: \"%s\", %g", range->stringArgument.c_str(), static_cast<double>( range->numericArgument ) );
		}
	}
	else if( const auto* key = session.GetKey( item ) )
	{
		ImGui::Text( "Key of %s", session.GetCurve( item.track, item.curve )->name.c_str() );
		ImGui::TextDisabled( "%.3f s, value %g, track %s", static_cast<double>( key->time ), static_cast<double>( key->value ), tracks[item.track].name.c_str() );
		if( IsPastEnd( key->time ) )
		{
			ImGui::TextDisabled( "After the end of the animation" );
		}
	}
	ImGui::EndTooltip();
}

}

// NOLINTEND(cppcoreguidelines-pro-type-vararg)
