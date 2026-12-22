// Copyright © 2026 CCP ehf.

#pragma once

#include "appContext.h"
#include "plotUtils.h"

#include <imgui.h>

#include <optional>
#include <vector>

namespace canedit
{

/** View of the animations of the open Blend1D node: the x axis with a marker per animation and a graph of the weight
* of every animation along it, like a 1D blend tree. Markers can be selected and dragged to move the animations. While
* the preview plays, the graph shows the x value of the node and the weights at it. */
class Blend1DCanvas
{
public:
	explicit Blend1DCanvas( AppContext& context );

	/** Draws the canvas into a region of the given height of the current window, or all remaining space for 0. The
	* session must show a Blend1D node. */
	void Draw( float height );

private:
	/** Screen space mapping of the x axis. */
	struct Axis
	{
		/** Range of x values shown. */
		float from = 0.f;
		float to = 1.f;
		/** Screen x of from and to. */
		float left = 0.f;
		float right = 1.f;

		[[nodiscard]] float ToScreen( float x ) const;
		[[nodiscard]] float ToValue( float screenX ) const;
	};

	void UpdateLayout( const cmf::AnimationBlend1DSettings& settings, ImVec2 origin, ImVec2 size );
	[[nodiscard]] std::optional<uint32_t> FindMarker( ImVec2 position, const cmf::AnimationBlend1DSettings& settings ) const;
	void HandleInput( bool hovered, const cmf::AnimationBlend1DSettings& settings );
	void HandleShortcuts();
	/** The x value of the node in the preview, after smoothing, and the input value it moves towards. */
	struct PreviewInput
	{
		float value = 0.f;
		float target = 0.f;
	};

	[[nodiscard]] std::optional<PreviewInput> GetPreviewInput() const;

	void DrawRanges( ImDrawList& drawList, const cmf::AnimationBlend1DSettings& settings ) const;
	void UpdateGrid( const cmf::AnimationBlend1DSettings& settings, cmf::AnimationNodeId node );
	void DrawGrid( ImDrawList& drawList ) const;
	void DrawWeights( ImDrawList& drawList, const cmf::AnimationBlend1DSettings& settings ) const;
	void DrawMarkers( ImDrawList& drawList, const cmf::AnimationBlend1DSettings& settings ) const;
	void DrawPreviewInput( ImDrawList& drawList, const cmf::AnimationBlend1DSettings& settings, const PreviewInput& input ) const;
	void DrawPreviewTarget( ImDrawList& drawList, float target ) const;
	void DrawTooltip( const cmf::AnimationBlend1DSettings& settings ) const;

	AppContext* m_context;

	Axis m_axis;
	/** Screen space top and bottom of the weight graph, where weight 1 and 0 are drawn. */
	float m_plotTop = 0.f;
	float m_plotBottom = 0.f;
	/** Screen y of the axis line with the markers. */
	float m_axisY = 0.f;
	ImVec2 m_origin;
	ImVec2 m_size;
	/** Grid of the x axis, which dragged markers snap to. */
	editorcommon::plot::GridLines m_grid;

	std::optional<uint32_t> m_hoveredMarker;
	/** Animation being dragged; the drag is a single edit of the session. */
	std::optional<uint32_t> m_draggedMarker;
	/** Offset between the mouse and the dragged marker when the drag started, in screen pixels. */
	float m_dragOffset = 0.f;
};

}
