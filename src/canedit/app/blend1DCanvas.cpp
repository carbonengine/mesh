// Copyright © 2026 CCP ehf.

#include "blend1DCanvas.h"

#include "nodeInfo.h"
#include "preview.h"

#include <cmf/animationnetwork.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <string>

// ImGui uses C-style variadic functions for formatted text
// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)

namespace canedit
{
namespace
{

// Layout, relative to the font size
/** Space left and right of the axis. */
constexpr float SIDE_MARGIN = 2.f;
/** Space above the weight graph for the animation names. */
constexpr float TOP_MARGIN = 2.4f;
/** Space below the axis for the markers and the value labels. */
constexpr float BOTTOM_MARGIN = 2.6f;
/** Half width of a marker. */
constexpr float MARKER_SIZE = 0.45f;
/** Height of a marker relative to its half width. */
constexpr float MARKER_HEIGHT = 1.6f;
/** Distance of the value labels below the axis. */
constexpr float LABEL_OFFSET = 1.3f;
/** Minimum distance between grid lines. */
constexpr float GRID_SPACING = 6.f;
/** Distance within which a marker or the peak of its weight curve is picked, in marker sizes. */
constexpr float PICK_RANGE = 1.5f;

/** Part of the range of the animations added on both sides of the shown range. */
constexpr float RANGE_PADDING = 0.05f;
constexpr int MAX_GRID_LINES = 200;
constexpr float HALF = 0.5f;
constexpr float TWO = 2.f;
constexpr float FIVE = 5.f;
constexpr float TEN = 10.f;
constexpr float PERCENT = 100.f;
constexpr float CURVE_THICKNESS = 2.f;
constexpr float SELECTED_CURVE_THICKNESS = 3.5f;
constexpr float PREVIEW_THICKNESS = 2.f;
constexpr float PREVIEW_DOT_RADIUS = 4.5f;
/** Length of the dashes of the target line, relative to the font size. */
constexpr float DASH_LENGTH = 0.4f;
/** Distance between the smoothed value and the target, relative to the shown range, below which the target is not
* shown. */
constexpr float TARGET_EPSILON = 0.001f;
constexpr float ONE_AND_A_HALF = 1.5f;
/** Alpha of the filled area under the weight curves. */
constexpr int FILL_ALPHA = 40;
constexpr int SELECTED_FILL_ALPHA = 80;

constexpr ImU32 BACKGROUND_COLOR = IM_COL32( 30, 30, 34, 255 );
constexpr ImU32 OUTSIDE_RANGE_COLOR = IM_COL32( 18, 18, 20, 255 );
constexpr ImU32 GRID_COLOR = IM_COL32( 255, 255, 255, 22 );
constexpr ImU32 AXIS_COLOR = IM_COL32( 200, 200, 200, 255 );
constexpr ImU32 BOUND_COLOR = IM_COL32( 200, 200, 200, 90 );
constexpr ImU32 TEXT_COLOR = IM_COL32( 220, 220, 220, 255 );
constexpr ImU32 DIM_TEXT_COLOR = IM_COL32( 150, 150, 150, 255 );
constexpr ImU32 ERROR_COLOR = IM_COL32( 255, 110, 90, 255 );
constexpr ImU32 PREVIEW_COLOR = IM_COL32( 255, 255, 255, 230 );
constexpr ImU32 LABEL_BACKGROUND_COLOR = IM_COL32( 20, 20, 24, 220 );
constexpr ImU32 TARGET_COLOR = IM_COL32( 255, 220, 120, 200 );
constexpr ImU32 SELECTED_OUTLINE_COLOR = IM_COL32( 255, 255, 255, 255 );

ImU32 WithAlpha( ImU32 color, int alpha )
{
	return ( color & ~IM_COL32_A_MASK ) | ( static_cast<ImU32>( alpha ) << IM_COL32_A_SHIFT );
}

/** Returns a distance between grid lines of 1, 2 or 5 times a power of ten that is at least minimum. */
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

/** Returns the indices of the animations sorted by position. */
std::vector<size_t> SortByPosition( const cmf::AnimationBlend1DSettings& settings )
{
	std::vector<size_t> order( settings.entries.size() );
	std::iota( order.begin(), order.end(), size_t{ 0 } );
	std::stable_sort( order.begin(), order.end(), [&settings]( size_t a, size_t b ) { return settings.entries[a].x < settings.entries[b].x; } );
	return order;
}

std::vector<float> GetPositions( const cmf::AnimationBlend1DSettings& settings )
{
	std::vector<float> positions;
	positions.reserve( settings.entries.size() );
	for( const auto& entry : settings.entries )
	{
		positions.push_back( entry.x );
	}
	return positions;
}

/** Draws text centered horizontally at a position. */
void AddCenteredText( ImDrawList& drawList, ImVec2 position, ImU32 color, const std::string& text )
{
	const auto size = ImGui::CalcTextSize( text.c_str() );
	drawList.AddText( { position.x - size.x * HALF, position.y }, color, text.c_str() );
}

std::string FormatValue( const char* format, float value )
{
	std::array<char, 64> buffer{}; // NOLINT(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers): enough for any formatted float
	std::snprintf( buffer.data(), buffer.size(), format, static_cast<double>( value ) );
	return buffer.data();
}

}

float Blend1DCanvas::Axis::ToScreen( float x ) const
{
	return left + ( x - from ) / ( to - from ) * ( right - left );
}

float Blend1DCanvas::Axis::ToValue( float screenX ) const
{
	return from + ( screenX - left ) / ( right - left ) * ( to - from );
}

Blend1DCanvas::Blend1DCanvas( AppContext& context ) :
	m_context( &context )
{
}

void Blend1DCanvas::Draw( float height )
{
	auto& session = *m_context->session;
	const auto node = session.GetBlend1D();
	if( !node.IsSet() )
	{
		return;
	}
	const auto settings = *session.GetGraph().GetSettings<cmf::AnimationBlend1DSettings>( node );

	const auto origin = ImGui::GetCursorScreenPos();
	auto size = ImGui::GetContentRegionAvail();
	if( height > 0.f )
	{
		size.y = std::min( size.y, height );
	}
	size.x = std::max( size.x, 1.f );
	size.y = std::max( size.y, 1.f );
	// The axis keeps its range while a marker is dragged, so that the marker stays under the mouse
	if( !m_draggedMarker )
	{
		UpdateLayout( settings, origin, size );
	}
	m_origin = origin;
	m_size = size;

	ImGui::InvisibleButton( "blend1DCanvas", size, ImGuiButtonFlags_MouseButtonLeft );
	const bool hovered = ImGui::IsItemHovered();
	HandleInput( hovered, settings );
	// Edits may have changed the node, or left it
	const auto currentNode = session.GetBlend1D();
	if( !currentNode.IsSet() )
	{
		return;
	}
	const auto& current = *session.GetGraph().GetSettings<cmf::AnimationBlend1DSettings>( currentNode );

	auto& drawList = *ImGui::GetWindowDrawList();
	drawList.PushClipRect( origin, { origin.x + size.x, origin.y + size.y }, true );
	DrawRanges( drawList, current );
	DrawGrid( drawList );
	DrawWeights( drawList, current );
	if( const auto input = GetPreviewInput() )
	{
		DrawPreviewInput( drawList, current, *input );
	}
	DrawMarkers( drawList, current );
	const char* message = nullptr;
	if( !session.CanEdit() )
	{
		message = "The skeleton is missing: set a skeleton in the network properties to edit the network.";
	}
	else if( current.entries.empty() )
	{
		message = "Add animations with the button below.";
	}
	if( message != nullptr )
	{
		drawList.AddText( { origin.x + ImGui::GetStyle().WindowPadding.x, m_plotTop }, session.CanEdit() ? DIM_TEXT_COLOR : ERROR_COLOR, message );
	}
	drawList.PopClipRect();

	if( hovered && !m_draggedMarker )
	{
		DrawTooltip( current );
	}
	HandleShortcuts();
}

void Blend1DCanvas::UpdateLayout( const cmf::AnimationBlend1DSettings& settings, ImVec2 origin, ImVec2 size )
{
	// The shown range covers the x range of the node and all animations
	float from = std::isfinite( settings.minX ) ? settings.minX : 0.f;
	float to = std::isfinite( settings.maxX ) ? settings.maxX : from + 1.f;
	if( !( from < to ) )
	{
		to = from + 1.f;
	}
	for( const auto& entry : settings.entries )
	{
		if( std::isfinite( entry.x ) )
		{
			from = std::min( from, entry.x );
			to = std::max( to, entry.x );
		}
	}
	const float padding = ( to - from ) * RANGE_PADDING;
	m_axis.from = from - padding;
	m_axis.to = to + padding;

	const float fontSize = ImGui::GetFontSize();
	m_axis.left = origin.x + fontSize * SIDE_MARGIN;
	m_axis.right = std::max( origin.x + size.x - fontSize * SIDE_MARGIN, m_axis.left + 1.f );
	m_plotTop = origin.y + fontSize * TOP_MARGIN;
	m_axisY = std::max( origin.y + size.y - fontSize * BOTTOM_MARGIN, m_plotTop + 1.f );
	m_plotBottom = m_axisY;
}

std::optional<uint32_t> Blend1DCanvas::FindMarker( ImVec2 position, const cmf::AnimationBlend1DSettings& settings ) const
{
	const float size = ImGui::GetFontSize() * MARKER_SIZE;
	const float range = size * PICK_RANGE;
	std::optional<uint32_t> found;
	float bestDistance = range;
	for( uint32_t i = 0; i < settings.entries.size(); ++i )
	{
		const float x = m_axis.ToScreen( settings.entries[i].x );
		const float distance = std::abs( position.x - x );
		// The marker on the axis, or the peak of the weight curve
		const bool onMarker = position.y >= m_axisY - size && position.y <= m_axisY + size * MARKER_HEIGHT + size;
		const bool onPeak = std::abs( position.y - m_plotTop ) <= range;
		if( ( onMarker || onPeak ) && distance <= bestDistance )
		{
			bestDistance = distance;
			found = i;
		}
	}
	return found;
}

void Blend1DCanvas::HandleInput( bool hovered, const cmf::AnimationBlend1DSettings& settings )
{
	auto& session = *m_context->session;
	const auto& io = ImGui::GetIO();
	m_hoveredMarker = hovered && !m_draggedMarker ? FindMarker( io.MousePos, settings ) : std::nullopt;
	if( hovered && ImGui::IsMouseClicked( ImGuiMouseButton_Left ) )
	{
		session.SelectBlend1DEntry( m_hoveredMarker );
		if( m_hoveredMarker && session.CanEdit() )
		{
			m_draggedMarker = m_hoveredMarker;
			m_dragOffset = io.MousePos.x - m_axis.ToScreen( settings.entries[*m_hoveredMarker].x );
			session.BeginEdit();
		}
	}
	if( !m_draggedMarker )
	{
		return;
	}
	if( !ImGui::IsMouseDown( ImGuiMouseButton_Left ) )
	{
		session.EndEdit();
		m_draggedMarker.reset();
		return;
	}
	if( ImGui::IsMouseDragging( ImGuiMouseButton_Left ) )
	{
		float x = m_axis.ToValue( io.MousePos.x - m_dragOffset );
		if( io.KeyCtrl )
		{
			x = std::round( x );
		}
		if( !session.SetBlend1DEntryPosition( *m_draggedMarker, x ) )
		{
			// The animation is gone, for example after an undo
			session.EndEdit();
			m_draggedMarker.reset();
		}
	}
}

void Blend1DCanvas::HandleShortcuts()
{
	if( !ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows ) || ImGui::GetIO().WantTextInput || ImGui::IsAnyItemActive() )
	{
		return;
	}
	auto& session = *m_context->session;
	if( ImGui::IsKeyPressed( ImGuiKey_Delete ) )
	{
		session.DeleteSelection();
	}
	if( ImGui::IsKeyPressed( ImGuiKey_Backspace, false ) )
	{
		session.LeaveSubgraph();
	}
}

std::optional<Blend1DCanvas::PreviewInput> Blend1DCanvas::GetPreviewInput() const
{
	const auto& session = *m_context->session;
	const auto& document = *m_context->document;
	const auto location = document.LocateExported( session.GetGraph(), session.GetBlend1D() );
	PreviewInput input;
	if( !location || m_context->preview == nullptr || !m_context->preview->GetBlend1DInput( document.GetNetwork(), *location, input.value, input.target ) )
	{
		return std::nullopt;
	}
	return input;
}

void Blend1DCanvas::DrawRanges( ImDrawList& drawList, const cmf::AnimationBlend1DSettings& settings ) const
{
	const float fontSize = ImGui::GetFontSize();
	drawList.AddRectFilled( { m_axis.left, m_plotTop }, { m_axis.right, m_plotBottom }, BACKGROUND_COLOR );
	if( !( settings.minX < settings.maxX ) )
	{
		return;
	}
	// The x range of the node; outside it the speed may be extrapolated
	const float minScreen = std::clamp( m_axis.ToScreen( settings.minX ), m_axis.left, m_axis.right );
	const float maxScreen = std::clamp( m_axis.ToScreen( settings.maxX ), m_axis.left, m_axis.right );
	drawList.AddRectFilled( { m_axis.left, m_plotTop }, { minScreen, m_plotBottom }, OUTSIDE_RANGE_COLOR );
	drawList.AddRectFilled( { maxScreen, m_plotTop }, { m_axis.right, m_plotBottom }, OUTSIDE_RANGE_COLOR );
	for( const float bound : { minScreen, maxScreen } )
	{
		drawList.AddLine( { bound, m_plotTop }, { bound, m_plotBottom }, BOUND_COLOR );
	}
	if( settings.extrapolateSpeed )
	{
		const auto* label = "speed";
		const float width = ImGui::CalcTextSize( label ).x;
		const float y = m_plotBottom - fontSize * LABEL_OFFSET;
		if( minScreen - m_axis.left > width )
		{
			AddCenteredText( drawList, { ( m_axis.left + minScreen ) * HALF, y }, DIM_TEXT_COLOR, label );
		}
		if( m_axis.right - maxScreen > width )
		{
			AddCenteredText( drawList, { ( maxScreen + m_axis.right ) * HALF, y }, DIM_TEXT_COLOR, label );
		}
	}
}

void Blend1DCanvas::DrawGrid( ImDrawList& drawList ) const
{
	const float fontSize = ImGui::GetFontSize();
	// Weights 0.5 and 1
	for( const float weight : { HALF, 1.f } )
	{
		const float y = m_plotBottom - ( m_plotBottom - m_plotTop ) * weight;
		drawList.AddLine( { m_axis.left, y }, { m_axis.right, y }, GRID_COLOR );
	}
	const float pixels = m_axis.right - m_axis.left;
	const float step = GetGridStep( ( m_axis.to - m_axis.from ) * fontSize * GRID_SPACING / pixels );
	const float first = std::ceil( m_axis.from / step ) * step;
	for( int line = 0; line < MAX_GRID_LINES; ++line )
	{
		// Computed from the line number, so that rounding errors don't add up
		const float value = first + static_cast<float>( line ) * step;
		if( value > m_axis.to )
		{
			break;
		}
		const float x = m_axis.ToScreen( value );
		drawList.AddLine( { x, m_plotTop }, { x, m_plotBottom }, GRID_COLOR );
		// Avoid "-0" from rounding errors
		const float shown = std::abs( value ) < step * HALF ? 0.f : value;
		AddCenteredText( drawList, { x, m_axisY + fontSize * LABEL_OFFSET }, DIM_TEXT_COLOR, FormatValue( "%g", shown ) );
	}
	drawList.AddLine( { m_axis.left, m_axisY }, { m_axis.right, m_axisY }, AXIS_COLOR );
}

void Blend1DCanvas::DrawWeights( ImDrawList& drawList, const cmf::AnimationBlend1DSettings& settings ) const
{
	const auto order = SortByPosition( settings );
	const auto toY = [this]( float weight ) { return m_plotBottom - ( m_plotBottom - m_plotTop ) * weight; };
	const auto selected = m_context->session->GetSelectedBlend1DEntry();
	for( size_t k = 0; k < order.size(); ++k )
	{
		const auto index = order[k];
		const float x = m_axis.ToScreen( settings.entries[index].x );
		// The weight falls to 0 at the neighbors; at the ends of the axis the animation keeps its full weight
		const bool first = k == 0;
		const bool last = k + 1 == order.size();
		const float startX = first ? m_axis.left : m_axis.ToScreen( settings.entries[order[k - 1]].x );
		const float endX = last ? m_axis.right : m_axis.ToScreen( settings.entries[order[k + 1]].x );
		const std::array<ImVec2, 3> curve = { { { startX, toY( first ? 1.f : 0.f ) }, { x, toY( 1.f ) }, { endX, toY( last ? 1.f : 0.f ) } } };
		const std::array<ImVec2, 5> area = { { { startX, m_plotBottom }, curve[0], curve[1], curve[2], { endX, m_plotBottom } } };
		const bool isSelected = selected && *selected == index;
		const auto color = GetBlend1DEntryColor( index );
		drawList.AddConvexPolyFilled( area.data(), static_cast<int>( area.size() ), WithAlpha( color, isSelected ? SELECTED_FILL_ALPHA : FILL_ALPHA ) );
		drawList.AddPolyline( curve.data(), static_cast<int>( curve.size() ), color, ImDrawFlags_None, isSelected ? SELECTED_CURVE_THICKNESS : CURVE_THICKNESS );
	}
}

void Blend1DCanvas::DrawMarkers( ImDrawList& drawList, const cmf::AnimationBlend1DSettings& settings ) const
{
	const float fontSize = ImGui::GetFontSize();
	const float size = fontSize * MARKER_SIZE;
	const auto selected = m_context->session->GetSelectedBlend1DEntry();
	for( size_t i = 0; i < settings.entries.size(); ++i )
	{
		const auto& entry = settings.entries[i];
		const float x = m_axis.ToScreen( entry.x );
		const bool isSelected = selected && *selected == i;
		const bool isHovered = ( m_hoveredMarker && *m_hoveredMarker == i ) || ( m_draggedMarker && *m_draggedMarker == i );
		const auto color = GetBlend1DEntryColor( i );
		const ImVec2 top = { x, m_axisY };
		const ImVec2 left = { x - size, m_axisY + size * MARKER_HEIGHT };
		const ImVec2 right = { x + size, m_axisY + size * MARKER_HEIGHT };
		drawList.AddTriangleFilled( top, left, right, color );
		if( isSelected || isHovered )
		{
			drawList.AddTriangle( top, left, right, SELECTED_OUTLINE_COLOR, isSelected ? TWO : 1.f );
		}
		AddCenteredText( drawList, { x, m_plotTop - fontSize * LABEL_OFFSET }, isSelected ? SELECTED_OUTLINE_COLOR : TEXT_COLOR, GetBlend1DEntryTitle( entry ) );
	}
}

// Draws the input value the smoothed value moves towards as a dashed line with a mark on top
void Blend1DCanvas::DrawPreviewTarget( ImDrawList& drawList, float target ) const
{
	const float screenX = std::clamp( m_axis.ToScreen( target ), m_axis.left, m_axis.right );
	const float dash = ImGui::GetFontSize() * DASH_LENGTH;
	const auto dashCount = static_cast<int>( std::ceil( ( m_plotBottom - m_plotTop ) / ( dash * TWO ) ) );
	for( int i = 0; i < dashCount; ++i )
	{
		const float y = m_plotTop + static_cast<float>( i ) * dash * TWO;
		drawList.AddLine( { screenX, y }, { screenX, std::min( y + dash, m_plotBottom ) }, TARGET_COLOR, PREVIEW_THICKNESS );
	}
	const float mark = PREVIEW_DOT_RADIUS * ONE_AND_A_HALF;
	drawList.AddTriangleFilled( { screenX - mark, m_plotTop - mark }, { screenX + mark, m_plotTop - mark }, { screenX, m_plotTop }, TARGET_COLOR );
}

void Blend1DCanvas::DrawPreviewInput( ImDrawList& drawList, const cmf::AnimationBlend1DSettings& settings, const PreviewInput& input ) const
{
	const float fontSize = ImGui::GetFontSize();
	const float x = input.value;
	// The target is only shown while smoothing hasn't caught up with it
	const bool smoothing = std::abs( input.target - x ) > ( m_axis.to - m_axis.from ) * TARGET_EPSILON;
	if( smoothing )
	{
		DrawPreviewTarget( drawList, input.target );
	}
	const float screenX = std::clamp( m_axis.ToScreen( x ), m_axis.left, m_axis.right );
	drawList.AddLine( { screenX, m_plotTop }, { screenX, m_plotBottom }, PREVIEW_COLOR, PREVIEW_THICKNESS );
	// The weight of every contributing animation where the line crosses its curve
	const auto weights = cmf::GetBlend1DWeights( GetPositions( settings ), x );
	for( size_t i = 0; i < weights.size(); ++i )
	{
		if( weights[i] > 0.f )
		{
			const float y = m_plotBottom - ( m_plotBottom - m_plotTop ) * weights[i];
			drawList.AddCircleFilled( { screenX, y }, PREVIEW_DOT_RADIUS, GetBlend1DEntryColor( i ) );
			drawList.AddCircle( { screenX, y }, PREVIEW_DOT_RADIUS, PREVIEW_COLOR );
			drawList.AddText( { screenX + PREVIEW_DOT_RADIUS * TWO, y - fontSize * HALF }, TEXT_COLOR, FormatValue( "%.0f%%", weights[i] * PERCENT ).c_str() );
		}
	}
	auto label = FormatValue( "x = %.2f", x );
	if( settings.extrapolateSpeed )
	{
		const float scale = cmf::GetBlend1DSpeedScale( x, settings.minX, settings.maxX );
		if( scale != 1.f )
		{
			label += FormatValue( ", speed x%.2f", scale );
		}
	}
	if( smoothing )
	{
		label += FormatValue( "\ntarget = %.2f", input.target );
	}
	// The label goes inside the graph at the top, next to the line, so that it doesn't cover the axis values; it moves to
	// the left of the line where it doesn't fit on the right
	const auto& style = ImGui::GetStyle();
	const auto textSize = ImGui::CalcTextSize( label.c_str() );
	const ImVec2 boxSize = { textSize.x + style.FramePadding.x * TWO, textSize.y + style.FramePadding.y * TWO };
	const float gap = PREVIEW_DOT_RADIUS * TWO;
	float boxLeft = screenX + gap;
	if( boxLeft + boxSize.x > m_axis.right )
	{
		boxLeft = std::max( screenX - gap - boxSize.x, m_axis.left );
	}
	const ImVec2 boxMin = { boxLeft, m_plotTop + gap };
	const ImVec2 boxMax = { boxMin.x + boxSize.x, boxMin.y + boxSize.y };
	drawList.AddRectFilled( boxMin, boxMax, LABEL_BACKGROUND_COLOR, style.FrameRounding );
	drawList.AddText( { boxMin.x + style.FramePadding.x, boxMin.y + style.FramePadding.y }, PREVIEW_COLOR, label.c_str() );
}

void Blend1DCanvas::DrawTooltip( const cmf::AnimationBlend1DSettings& settings ) const
{
	if( !m_hoveredMarker || *m_hoveredMarker >= settings.entries.size() )
	{
		return;
	}
	const auto& entry = settings.entries[*m_hoveredMarker];
	ImGui::BeginTooltip();
	ImGui::TextUnformatted( GetBlend1DEntryTitle( entry ).c_str() );
	ImGui::TextDisabled( "%s", entry.assetPath.empty() ? "<no file>" : entry.assetPath.c_str() );
	ImGui::Text( "x = %g", static_cast<double>( entry.x ) );
	ImGui::TextDisabled( "Drag to move, hold Ctrl to snap to whole numbers" );
	ImGui::EndTooltip();
}

}

// NOLINTEND(cppcoreguidelines-pro-type-vararg)
