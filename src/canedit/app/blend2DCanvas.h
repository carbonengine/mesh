// Copyright © 2026 CCP ehf.

#pragma once

#include "appContext.h"
#include "plotUtils.h"

#include <cmf/animationnetworkinstance.h>

#include <imgui.h>

#include <array>
#include <optional>
#include <vector>

namespace canedit
{

/** View of the animations of the open Blend2D node: the plane of the x and y inputs with a point per animation and the
* triangles the node blends in, like a 2D blend tree. Points can be selected and dragged to move the animations; the
* triangles of the selected animation are shaded by its weight. While the preview plays, the view shows the point the
* node uses, the input it moves towards and the weights of the animations that contribute. */
class Blend2DCanvas
{
public:
	explicit Blend2DCanvas( AppContext& context );

	/** Draws the canvas into a region of the given height of the current window, or all remaining space for 0. The
	* session must show a Blend2D node. */
	void Draw( float height );

private:
	/** Screen space mapping of the plane. */
	struct View
	{
		/** Values shown. */
		float fromX = 0.f;
		float toX = 1.f;
		float fromY = 0.f;
		float toY = 1.f;
		/** Screen rectangle of the plot; y grows upwards in the plot. */
		float left = 0.f;
		float right = 1.f;
		float top = 0.f;
		float bottom = 1.f;

		[[nodiscard]] ImVec2 ToScreen( float x, float y ) const;
		[[nodiscard]] ImVec2 ToValue( ImVec2 screen ) const;
	};

	using PreviewInput = cmf::AnimationNetworkDebugView::Blend2DInput;

	void UpdateView( const cmf::AnimationBlend2DSettings& settings, ImVec2 origin, ImVec2 size );
	[[nodiscard]] std::optional<uint32_t> FindPoint( ImVec2 position, const cmf::AnimationBlend2DSettings& settings ) const;
	void HandleInput( bool hovered, const cmf::AnimationBlend2DSettings& settings );
	void HandleShortcuts();
	[[nodiscard]] std::optional<PreviewInput> GetPreviewInput() const;

	void DrawBackground( ImDrawList& drawList, const cmf::AnimationBlend2DSettings& settings ) const;
	void UpdateGrid( const cmf::AnimationBlend2DSettings& settings, cmf::AnimationNodeId node );
	void DrawGrid( ImDrawList& drawList, const cmf::AnimationBlend2DSettings& settings ) const;
	void DrawTriangles( ImDrawList& drawList, const cmf::AnimationBlend2DSettings& settings, const std::vector<std::array<uint32_t, 3>>& triangles ) const;
	void DrawPoints( ImDrawList& drawList, const cmf::AnimationBlend2DSettings& settings ) const;
	void DrawPreviewInput( ImDrawList& drawList, const cmf::AnimationBlend2DSettings& settings, const PreviewInput& input ) const;
	void DrawTooltip( const cmf::AnimationBlend2DSettings& settings ) const;

	AppContext* m_context;
	View m_view;
	/** Grids of the axes, which dragged points snap to. */
	editorcommon::plot::GridLines m_gridX;
	editorcommon::plot::GridLines m_gridY;
	std::optional<uint32_t> m_hoveredPoint;
	/** Animation being dragged; the drag is a single edit of the session. */
	std::optional<uint32_t> m_draggedPoint;
	/** Mouse position and animation position when the drag started. */
	ImVec2 m_dragStartMouse;
	ImVec2 m_dragStartPosition;
};

}
