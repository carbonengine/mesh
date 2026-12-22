// Copyright © 2026 CCP ehf.

#include "blend2DCanvas.h"
#include "blendSpaces.h"

#include "nodeInfo.h"
#include "plotUtils.h"
#include "preview.h"

#include <cmf/animationnetwork.h>

#include <imgui_internal.h>

#include <algorithm>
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
/** Space left of the plot for the y values. */
constexpr float LEFT_MARGIN = 3.f;
/** Space right of the plot. */
constexpr float RIGHT_MARGIN = 1.5f;
/** Space above the plot for the names of the animations at the top. */
constexpr float TOP_MARGIN = 2.f;
/** Space below the plot for the x values. */
constexpr float BOTTOM_MARGIN = 2.f;
/** Radius of the point of an animation. */
constexpr float POINT_RADIUS = 0.45f;
/** Distance within which a point is picked, in point radii. */
constexpr float PICK_RANGE = 1.8f;
/** Minimum distance between labelled grid lines. */
constexpr float GRID_SPACING = 5.f;
/** Distance of the x values below the plot and of the y values left of it. */
constexpr float LABEL_OFFSET = 0.3f;
/** Length of the dashes of the target line. */
constexpr float DASH_LENGTH = 0.4f;

/** Part of the shown range added on each side. */
constexpr float RANGE_PADDING = 0.08f;
/** Distance between the smoothed point and the target, relative to the shown range, below which the target is not
* shown. */
constexpr float TARGET_EPSILON = 0.001f;
constexpr int MAX_GRID_LINES = 2000;
constexpr float HALF = 0.5f;
constexpr float TWO = 2.f;
constexpr float PERCENT = 100.f;
constexpr float EDGE_THICKNESS = 1.5f;
constexpr float CONTRIBUTION_THICKNESS = 1.5f;
constexpr float PREVIEW_THICKNESS = 2.f;
constexpr float PREVIEW_DOT_RADIUS = 5.f;
constexpr float SELECTED_OUTLINE_THICKNESS = 2.5f;
/** Alpha of the shading of the triangles of the selected animation at its point. */
constexpr int INFLUENCE_ALPHA = 110;
constexpr int CONTRIBUTION_ALPHA = 160;

constexpr ImU32 BACKGROUND_COLOR = IM_COL32( 30, 30, 34, 255 );
constexpr ImU32 OUTSIDE_RANGE_COLOR = IM_COL32( 18, 18, 20, 255 );
constexpr ImU32 GRID_COLOR = IM_COL32( 255, 255, 255, 22 );
constexpr ImU32 BOUND_COLOR = IM_COL32( 200, 200, 200, 90 );
constexpr ImU32 EDGE_COLOR = IM_COL32( 200, 200, 200, 70 );
constexpr ImU32 TEXT_COLOR = IM_COL32( 220, 220, 220, 255 );
constexpr ImU32 DIM_TEXT_COLOR = IM_COL32( 150, 150, 150, 255 );
constexpr ImU32 ERROR_COLOR = IM_COL32( 255, 110, 90, 255 );
constexpr ImU32 PREVIEW_COLOR = IM_COL32( 255, 255, 255, 230 );
constexpr ImU32 LABEL_BACKGROUND_COLOR = IM_COL32( 20, 20, 24, 220 );
constexpr ImU32 TARGET_COLOR = IM_COL32( 255, 220, 120, 200 );
constexpr ImU32 SELECTED_OUTLINE_COLOR = IM_COL32( 255, 255, 255, 255 );

bool HasValidRanges( const cmf::AnimationBlend2DSettings& settings )
{
	return std::isfinite( settings.minX ) && std::isfinite( settings.maxX ) && std::isfinite( settings.minY ) && std::isfinite( settings.maxY ) && settings.minX < settings.maxX && settings.minY < settings.maxY;
}

cmf::AnimationBlend2DRange GetRange( const cmf::AnimationBlend2DSettings& settings )
{
	return { settings.minX, settings.maxX, settings.minY, settings.maxY };
}

std::vector<Vector2> GetPositions( const cmf::AnimationBlend2DSettings& settings )
{
	std::vector<Vector2> positions;
	positions.reserve( settings.entries.size() );
	for( const auto& entry : settings.entries )
	{
		positions.emplace_back( entry.x, entry.y );
	}
	return positions;
}

// Draws a triangle whose color is interpolated between its corners
void AddGradientTriangle( ImDrawList& drawList, const std::array<ImVec2, 3>& corners, const std::array<ImU32, 3>& colors )
{
	const ImVec2 uv = ImGui::GetDrawListSharedData()->TexUvWhitePixel;
	drawList.PrimReserve( 3, 3 );
	const auto first = static_cast<ImDrawIdx>( drawList._VtxCurrentIdx );
	for( uint32_t i = 0; i < 3; ++i )
	{
		drawList.PrimWriteIdx( static_cast<ImDrawIdx>( first + i ) );
	}
	for( uint32_t i = 0; i < 3; ++i )
	{
		drawList.PrimWriteVtx( corners.at( i ), uv, colors.at( i ) );
	}
}

}

ImVec2 Blend2DCanvas::View::ToScreen( float x, float y ) const
{
	return { left + ( x - fromX ) / ( toX - fromX ) * ( right - left ), bottom - ( y - fromY ) / ( toY - fromY ) * ( bottom - top ) };
}

ImVec2 Blend2DCanvas::View::ToValue( ImVec2 screen ) const
{
	return { fromX + ( screen.x - left ) / ( right - left ) * ( toX - fromX ), fromY + ( bottom - screen.y ) / ( bottom - top ) * ( toY - fromY ) };
}

Blend2DCanvas::Blend2DCanvas( AppContext& context ) :
	m_context( &context )
{
}

void Blend2DCanvas::Draw( float height )
{
	auto& session = *m_context->session;
	const auto node = session.GetBlendSpace();
	const auto found = node.IsSet() ? GetBlend2DView( session.GetGraph(), node ) : std::nullopt;
	if( !found )
	{
		return;
	}
	const auto& settings = *found;

	const auto origin = ImGui::GetCursorScreenPos();
	auto size = ImGui::GetContentRegionAvail();
	if( height > 0.f )
	{
		size.y = std::min( size.y, height );
	}
	size.x = std::max( size.x, 1.f );
	size.y = std::max( size.y, 1.f );
	// The view keeps its range while a point is dragged, so that the point stays under the mouse
	if( !m_draggedPoint )
	{
		UpdateView( settings, origin, size );
	}
	UpdateGrid( settings, node );

	ImGui::InvisibleButton( "blend2DCanvas", size, ImGuiButtonFlags_MouseButtonLeft );
	const bool hovered = ImGui::IsItemHovered();
	HandleInput( hovered, settings );
	// Edits may have changed the node, or left it
	const auto currentNode = session.GetBlendSpace();
	const auto current = currentNode.IsSet() ? GetBlend2DView( session.GetGraph(), currentNode ) : std::nullopt;
	if( !current )
	{
		return;
	}

	auto& drawList = *ImGui::GetWindowDrawList();
	drawList.PushClipRect( origin, { origin.x + size.x, origin.y + size.y }, true );
	DrawBackground( drawList, *current );
	DrawGrid( drawList, *current );
	if( HasValidRanges( *current ) )
	{
		DrawTriangles( drawList, *current, cmf::GetBlend2DTriangles( GetPositions( *current ), GetRange( *current ) ) );
		if( const auto input = GetPreviewInput() )
		{
			DrawPreviewInput( drawList, *current, *input );
		}
	}
	DrawPoints( drawList, *current );
	const char* message = nullptr;
	if( !session.CanEdit() )
	{
		message = "The skeleton is missing: set a skeleton in the network properties to edit the network.";
	}
	else if( current->entries.empty() )
	{
		message = "Add animations with the button below.";
	}
	if( message != nullptr )
	{
		drawList.AddText( { m_view.left + ImGui::GetStyle().WindowPadding.x, m_view.top }, session.CanEdit() ? DIM_TEXT_COLOR : ERROR_COLOR, message );
	}
	drawList.PopClipRect();

	if( hovered && !m_draggedPoint )
	{
		DrawTooltip( *current );
	}
	HandleShortcuts();
}

void Blend2DCanvas::UpdateView( const cmf::AnimationBlend2DSettings& settings, ImVec2 origin, ImVec2 size )
{
	// The shown area covers the ranges of the node and all animations
	const auto fitRange = []( float minimum, float maximum ) {
		const float from = std::isfinite( minimum ) ? minimum : 0.f;
		float to = std::isfinite( maximum ) ? maximum : from + 1.f;
		if( !( from < to ) )
		{
			to = from + 1.f;
		}
		return std::pair{ from, to };
	};
	auto [fromX, toX] = fitRange( settings.minX, settings.maxX );
	auto [fromY, toY] = fitRange( settings.minY, settings.maxY );
	for( const auto& entry : settings.entries )
	{
		if( std::isfinite( entry.x ) && std::isfinite( entry.y ) )
		{
			fromX = std::min( fromX, entry.x );
			toX = std::max( toX, entry.x );
			fromY = std::min( fromY, entry.y );
			toY = std::max( toY, entry.y );
		}
	}
	const float paddingX = ( toX - fromX ) * RANGE_PADDING;
	const float paddingY = ( toY - fromY ) * RANGE_PADDING;
	m_view.fromX = fromX - paddingX;
	m_view.toX = toX + paddingX;
	m_view.fromY = fromY - paddingY;
	m_view.toY = toY + paddingY;

	const float fontSize = ImGui::GetFontSize();
	m_view.left = origin.x + fontSize * LEFT_MARGIN;
	m_view.right = std::max( origin.x + size.x - fontSize * RIGHT_MARGIN, m_view.left + 1.f );
	m_view.top = origin.y + fontSize * TOP_MARGIN;
	m_view.bottom = std::max( origin.y + size.y - fontSize * BOTTOM_MARGIN, m_view.top + 1.f );
}

std::optional<uint32_t> Blend2DCanvas::FindPoint( ImVec2 position, const cmf::AnimationBlend2DSettings& settings ) const
{
	float bestDistance = ImGui::GetFontSize() * POINT_RADIUS * PICK_RANGE;
	std::optional<uint32_t> found;
	for( uint32_t i = 0; i < settings.entries.size(); ++i )
	{
		const auto point = m_view.ToScreen( settings.entries[i].x, settings.entries[i].y );
		const float distance = std::hypot( position.x - point.x, position.y - point.y );
		if( distance <= bestDistance )
		{
			bestDistance = distance;
			found = i;
		}
	}
	return found;
}

void Blend2DCanvas::HandleInput( bool hovered, const cmf::AnimationBlend2DSettings& settings )
{
	auto& session = *m_context->session;
	const auto& io = ImGui::GetIO();
	m_hoveredPoint = hovered && !m_draggedPoint ? FindPoint( io.MousePos, settings ) : std::nullopt;
	if( hovered && ImGui::IsMouseClicked( ImGuiMouseButton_Left ) )
	{
		session.SelectBlendSpaceEntry( m_hoveredPoint );
		if( m_hoveredPoint && session.CanEdit() )
		{
			m_draggedPoint = m_hoveredPoint;
			m_dragStartMouse = io.MousePos;
			m_dragStartPosition = { settings.entries[*m_hoveredPoint].x, settings.entries[*m_hoveredPoint].y };
			session.BeginEdit();
		}
	}
	if( !m_draggedPoint )
	{
		return;
	}
	if( !ImGui::IsMouseDown( ImGuiMouseButton_Left ) )
	{
		session.EndEdit();
		m_draggedPoint.reset();
		return;
	}
	if( !ImGui::IsMouseDragging( ImGuiMouseButton_Left ) )
	{
		return;
	}
	// With Shift, only along the axis the mouse moved farther on; the other axis keeps its value, also when snapping
	const bool alongX = std::abs( io.MousePos.x - m_dragStartMouse.x ) >= std::abs( io.MousePos.y - m_dragStartMouse.y );
	const bool moveX = !io.KeyShift || alongX;
	const bool moveY = !io.KeyShift || !alongX;
	const auto start = m_view.ToValue( m_dragStartMouse );
	const auto now = m_view.ToValue( io.MousePos );
	float x = moveX ? m_dragStartPosition.x + now.x - start.x : m_dragStartPosition.x;
	float y = moveY ? m_dragStartPosition.y + now.y - start.y : m_dragStartPosition.y;
	if( io.KeyCtrl )
	{
		x = moveX ? editorcommon::plot::SnapToGrid( x, m_gridX ) : x;
		y = moveY ? editorcommon::plot::SnapToGrid( y, m_gridY ) : y;
	}
	if( !session.SetBlendSpaceEntryPosition( *m_draggedPoint, x, y ) )
	{
		// The animation is gone, for example after an undo
		session.EndEdit();
		m_draggedPoint.reset();
	}
}

void Blend2DCanvas::HandleShortcuts()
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

std::optional<Blend2DCanvas::PreviewInput> Blend2DCanvas::GetPreviewInput() const
{
	const auto& session = *m_context->session;
	const auto& document = *m_context->document;
	const auto* preview = m_context->preview;
	const auto location = preview != nullptr ? preview->Locate( document, session.GetGraph(), session.GetBlendSpace() ) : std::nullopt;
	PreviewInput input;
	if( !location || !preview->GetBlend2DInput( document.GetNetwork(), *location, input ) )
	{
		return std::nullopt;
	}
	return input;
}

void Blend2DCanvas::DrawBackground( ImDrawList& drawList, const cmf::AnimationBlend2DSettings& settings ) const
{
	// Outside the ranges the area is darker; there the speed may be extrapolated
	drawList.AddRectFilled( { m_view.left, m_view.top }, { m_view.right, m_view.bottom }, OUTSIDE_RANGE_COLOR );
	if( !HasValidRanges( settings ) )
	{
		return;
	}
	const auto rangeMin = m_view.ToScreen( settings.minX, settings.maxY );
	const auto rangeMax = m_view.ToScreen( settings.maxX, settings.minY );
	drawList.AddRectFilled( rangeMin, rangeMax, BACKGROUND_COLOR );
	drawList.AddRect( rangeMin, rangeMax, BOUND_COLOR );
	if( settings.extrapolateSpeed )
	{
		drawList.AddText( { rangeMax.x + ImGui::GetStyle().ItemSpacing.x, rangeMin.y }, DIM_TEXT_COLOR, "speed" );
	}
}

void Blend2DCanvas::UpdateGrid( const cmf::AnimationBlend2DSettings& settings, cmf::AnimationNodeId node )
{
	const auto cells = m_context->document->GetBlendGrid( m_context->session->GetGraph(), node );
	const float labelSpacing = ImGui::GetFontSize() * GRID_SPACING;
	m_gridX = editorcommon::plot::GetGridLines( m_view.fromX, m_view.toX, m_view.right - m_view.left, settings.minX, settings.maxX, cells.x, labelSpacing );
	m_gridY = editorcommon::plot::GetGridLines( m_view.fromY, m_view.toY, m_view.bottom - m_view.top, settings.minY, settings.maxY, cells.y, labelSpacing );
}

void Blend2DCanvas::DrawGrid( ImDrawList& drawList, const cmf::AnimationBlend2DSettings& settings ) const
{
	const float fontSize = ImGui::GetFontSize();
	editorcommon::plot::ForEachGridLine( m_gridX, m_view.fromX, m_view.toX, MAX_GRID_LINES, [this, &drawList, fontSize]( float value, bool labelled ) {
		const float x = m_view.ToScreen( value, 0.f ).x;
		drawList.AddLine( { x, m_view.top }, { x, m_view.bottom }, GRID_COLOR );
		if( labelled )
		{
			editorcommon::plot::AddCenteredText( drawList, { x, m_view.bottom + fontSize * LABEL_OFFSET }, DIM_TEXT_COLOR, editorcommon::plot::FormatValue( "%g", editorcommon::plot::CleanGridValue( value, m_gridX ) ) );
		}
	} );
	editorcommon::plot::ForEachGridLine( m_gridY, m_view.fromY, m_view.toY, MAX_GRID_LINES, [this, &drawList, fontSize]( float value, bool labelled ) {
		const float y = m_view.ToScreen( 0.f, value ).y;
		drawList.AddLine( { m_view.left, y }, { m_view.right, y }, GRID_COLOR );
		if( labelled )
		{
			const auto text = editorcommon::plot::FormatValue( "%g", editorcommon::plot::CleanGridValue( value, m_gridY ) );
			const auto textSize = ImGui::CalcTextSize( text.c_str() );
			drawList.AddText( { m_view.left - textSize.x - fontSize * LABEL_OFFSET, y - textSize.y * HALF }, DIM_TEXT_COLOR, text.c_str() );
		}
	} );
	// The names of the inputs at the ends of the axes
	const auto& nameX = settings.inputNameX.empty() ? std::string( "x" ) : settings.inputNameX;
	const auto& nameY = settings.inputNameY.empty() ? std::string( "y" ) : settings.inputNameY;
	const auto sizeX = ImGui::CalcTextSize( nameX.c_str() );
	drawList.AddText( { m_view.right - sizeX.x, m_view.bottom - sizeX.y }, DIM_TEXT_COLOR, nameX.c_str() );
	drawList.AddText( { m_view.left + fontSize * LABEL_OFFSET, m_view.top }, DIM_TEXT_COLOR, nameY.c_str() );
}

void Blend2DCanvas::DrawTriangles( ImDrawList& drawList, const cmf::AnimationBlend2DSettings& settings, const std::vector<std::array<uint32_t, 3>>& triangles ) const
{
	const auto selected = m_context->session->GetSelectedBlendSpaceEntry();
	const auto toScreen = [this, &settings]( uint32_t index ) { return m_view.ToScreen( settings.entries[index].x, settings.entries[index].y ); };
	// The weight of the selected animation falls from its point to the opposite edges of its triangles
	if( selected && *selected < settings.entries.size() )
	{
		const auto color = GetBlendEntryColor( *selected );
		for( const auto& triangle : triangles )
		{
			if( std::find( triangle.begin(), triangle.end(), *selected ) == triangle.end() )
			{
				continue;
			}
			std::array<ImU32, 3> colors = {};
			for( uint32_t i = 0; i < 3; ++i )
			{
				colors.at( i ) = editorcommon::plot::WithAlpha( color, triangle.at( i ) == *selected ? INFLUENCE_ALPHA : 0 );
			}
			AddGradientTriangle( drawList, { toScreen( triangle[0] ), toScreen( triangle[1] ), toScreen( triangle[2] ) }, colors );
		}
	}
	for( const auto& triangle : triangles )
	{
		const std::array<ImVec2, 3> corners = { toScreen( triangle[0] ), toScreen( triangle[1] ), toScreen( triangle[2] ) };
		drawList.AddPolyline( corners.data(), static_cast<int>( corners.size() ), EDGE_COLOR, ImDrawFlags_Closed, EDGE_THICKNESS );
	}
	if( triangles.empty() && settings.entries.size() >= 2 )
	{
		// Animations on a line blend along it: connect them in order
		std::vector<uint32_t> order( settings.entries.size() );
		std::iota( order.begin(), order.end(), 0u );
		std::sort( order.begin(), order.end(), [&settings]( uint32_t a, uint32_t b ) {
			const auto& first = settings.entries[a];
			const auto& second = settings.entries[b];
			return first.x != second.x ? first.x < second.x : first.y < second.y;
		} );
		for( size_t i = 1; i < order.size(); ++i )
		{
			drawList.AddLine( toScreen( order[i - 1] ), toScreen( order[i] ), EDGE_COLOR, EDGE_THICKNESS );
		}
	}
}

void Blend2DCanvas::DrawPoints( ImDrawList& drawList, const cmf::AnimationBlend2DSettings& settings ) const
{
	const float fontSize = ImGui::GetFontSize();
	const float radius = fontSize * POINT_RADIUS;
	const auto selected = m_context->session->GetSelectedBlendSpaceEntry();
	for( size_t i = 0; i < settings.entries.size(); ++i )
	{
		const auto& entry = settings.entries[i];
		const auto point = m_view.ToScreen( entry.x, entry.y );
		const bool isSelected = selected && *selected == i;
		const bool isHovered = ( m_hoveredPoint && *m_hoveredPoint == i ) || ( m_draggedPoint && *m_draggedPoint == i );
		drawList.AddCircleFilled( point, radius, GetBlendEntryColor( i ) );
		if( isSelected || isHovered )
		{
			drawList.AddCircle( point, radius, SELECTED_OUTLINE_COLOR, 0, isSelected ? SELECTED_OUTLINE_THICKNESS : 1.f );
		}
		editorcommon::plot::AddCenteredText( drawList, { point.x, point.y - radius - fontSize }, isSelected ? SELECTED_OUTLINE_COLOR : TEXT_COLOR, GetBlendEntryTitle( entry ) );
	}
}

void Blend2DCanvas::DrawPreviewInput( ImDrawList& drawList, const cmf::AnimationBlend2DSettings& settings, const PreviewInput& input ) const
{
	const float fontSize = ImGui::GetFontSize();
	const auto clampToPlot = [this]( ImVec2 point ) { return ImVec2{ std::clamp( point.x, m_view.left, m_view.right ), std::clamp( point.y, m_view.top, m_view.bottom ) }; };
	const auto point = clampToPlot( m_view.ToScreen( input.x, input.y ) );
	// The target is only shown while smoothing hasn't caught up with it
	const float differenceX = ( input.targetX - input.x ) / ( m_view.toX - m_view.fromX );
	const float differenceY = ( input.targetY - input.y ) / ( m_view.toY - m_view.fromY );
	const bool smoothing = std::hypot( differenceX, differenceY ) > TARGET_EPSILON;
	if( smoothing )
	{
		const auto target = clampToPlot( m_view.ToScreen( input.targetX, input.targetY ) );
		editorcommon::plot::AddDashedLine( drawList, point, target, TARGET_COLOR, PREVIEW_THICKNESS, fontSize * DASH_LENGTH );
		drawList.AddCircle( target, PREVIEW_DOT_RADIUS, TARGET_COLOR, 0, PREVIEW_THICKNESS );
	}
	// Lines to the animations that contribute, with their weights
	const auto weights = cmf::GetBlend2DWeights( GetPositions( settings ), input.x, input.y, GetRange( settings ) );
	for( size_t i = 0; i < weights.size(); ++i )
	{
		if( weights[i] > 0.f )
		{
			const auto corner = m_view.ToScreen( settings.entries[i].x, settings.entries[i].y );
			drawList.AddLine( point, corner, editorcommon::plot::WithAlpha( GetBlendEntryColor( i ), CONTRIBUTION_ALPHA ), CONTRIBUTION_THICKNESS );
			const ImVec2 middle = { ( point.x + corner.x ) * HALF, ( point.y + corner.y ) * HALF };
			editorcommon::plot::AddLabelBox( drawList, middle, 0.f, m_view.left, m_view.right, TEXT_COLOR, LABEL_BACKGROUND_COLOR, editorcommon::plot::FormatValue( "%.0f%%", weights[i] * PERCENT ) );
		}
	}
	drawList.AddCircleFilled( point, PREVIEW_DOT_RADIUS, PREVIEW_COLOR );

	auto label = editorcommon::plot::FormatValue( "x = %.2f", input.x ) + editorcommon::plot::FormatValue( ", y = %.2f", input.y );
	if( settings.extrapolateSpeed )
	{
		const float scale = cmf::GetBlend1DSpeedScale( input.x, settings.minX, settings.maxX ) * cmf::GetBlend1DSpeedScale( input.y, settings.minY, settings.maxY );
		if( scale != 1.f )
		{
			label += editorcommon::plot::FormatValue( ", speed x%.2f", scale );
		}
	}
	if( smoothing )
	{
		label += editorcommon::plot::FormatValue( "\ntarget = %.2f", input.targetX ) + editorcommon::plot::FormatValue( ", %.2f", input.targetY );
	}
	editorcommon::plot::AddLabelBox( drawList, { point.x, point.y }, PREVIEW_DOT_RADIUS * TWO, m_view.left, m_view.right, PREVIEW_COLOR, LABEL_BACKGROUND_COLOR, label );
}

void Blend2DCanvas::DrawTooltip( const cmf::AnimationBlend2DSettings& settings ) const
{
	if( !m_hoveredPoint || *m_hoveredPoint >= settings.entries.size() )
	{
		return;
	}
	const auto& entry = settings.entries[*m_hoveredPoint];
	ImGui::BeginTooltip();
	ImGui::TextUnformatted( GetBlendEntryTitle( entry ).c_str() );
	ImGui::TextDisabled( "%s", entry.assetPath.empty() ? "<no file>" : entry.assetPath.c_str() );
	ImGui::Text( "x = %g, y = %g", static_cast<double>( entry.x ), static_cast<double>( entry.y ) );
	ImGui::TextDisabled( "Drag to move; hold Ctrl to snap to the grid, Shift to move along one axis" );
	ImGui::EndTooltip();
}

}

// NOLINTEND(cppcoreguidelines-pro-type-vararg)
