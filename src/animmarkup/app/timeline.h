// Copyright © 2026 CCP ehf.

#pragma once

#include "appContext.h"

#include <imgui.h>

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace animmarkup
{

/** The bottom part of the editor: the playback bar, the scrubber, which is the time ruler of the lanes, and one lane
* per track with its markers and ranges, followed by a lane for each of its curves unless the track is collapsed.
*
* The scrubber and the lanes share one time axis, so that they always line up. Ctrl+wheel zooms around the mouse, the
* wheel over the scrubber, Shift+wheel or a middle drag pans, and Fit shows the whole animation.
*/
class Timeline
{
public:
	explicit Timeline( AppContext& context );

	/** Draws the timeline filling the available space. */
	void Draw();

	/** Shows the whole animation, or all markers when there is no animation. */
	void Fit();
	/** Flashes the markers that playback passed when it moved from one time to another; wrapped means that it looped
	* back to the start in between. */
	void OnPlayed( float from, float to, bool wrapped );

	/** Seconds between the grid lines of the current zoom, which times snap to. */
	[[nodiscard]] float GetGridStep() const;
	/** Returns the time playback can't go past: the end of the animation, or of the last marker without animation. */
	[[nodiscard]] float GetEndTime() const;
	/** Returns the time of the previous or next marker, range begin or range end from the playback time, if any. */
	[[nodiscard]] std::optional<float> FindNeighbor( bool next ) const;
	/** Returns true while the mouse drags something in the timeline. */
	[[nodiscard]] bool IsInteracting() const;

private:
	static constexpr float DEFAULT_PIXELS_PER_SECOND = 200.f;

	enum class Drag : uint8_t
	{
		None,
		Scrub,
		MoveItems,
		RangeEdge,
		BoxSelect,
		CreateRange,
		Pan,
		ReorderTrack
	};

	/** Where a marker, range or key is drawn, for hit testing. */
	struct ItemLayout
	{
		ItemRef item;
		ImVec2 min;
		ImVec2 max;
	};

	/** Vertical extent of the lane of a curve, and the values it shows. */
	struct CurveLaneLayout
	{
		float top = 0.f;
		float bottom = 0.f;
		CurveValueRange values;
	};

	/** Vertical extent of a lane: the markers and ranges, then the lanes of the curves. */
	struct LaneLayout
	{
		float top = 0.f;
		/** End of the markers and ranges. */
		float markersBottom = 0.f;
		float bottom = 0.f;
		/** Row of every range of the track. */
		std::vector<uint32_t> rangeRows;
		/** The lanes of the curves; empty when the track is collapsed. */
		std::vector<CurveLaneLayout> curves;
	};

	void DrawPlaybackBar();
	void DrawRuler( float laneLeft, float laneRight );
	void DrawLanes( float headerWidth, float laneRight );
	void DrawTrackHeader( uint32_t track, const ImVec2& min, const ImVec2& max );
	/** Draws the handle that reorders the tracks by dragging. */
	void DrawTrackHandle( uint32_t track, const ImVec2& min, const ImVec2& max, float centerY );
	/** Draws the name of a track, or the field that renames it after a double-click. */
	void DrawTrackName( uint32_t track, const ImVec2& min, const ImVec2& max, float centerY );
	/** Draws the header of the lane of a curve: its name, which renames it after a double-click, and its value at the
	* playhead. */
	void DrawCurveHeader( uint32_t track, uint32_t curve, const ImVec2& min, const ImVec2& max );
	/** Draws the name and value of a curve in its header, which selects the curve and starts renaming it. */
	void DrawCurveName( uint32_t track, uint32_t curve, const ImVec2& min, const ImVec2& max, float nameY );
	/** Draws the field that renames a curve. */
	void DrawCurveRename( uint32_t track, uint32_t curve, const ImVec2& min, const ImVec2& max, float nameY );
	void DrawCurveLane( ImDrawList& drawList, uint32_t track, uint32_t curve, const CurveLaneLayout& layout, float left, float right ) const;
	/** Returns true if the curves of a track are shown. */
	[[nodiscard]] bool IsExpanded( uint32_t track ) const;
	void SetExpanded( uint32_t track, bool expanded );
	void DrawLane( ImDrawList& drawList, uint32_t track, const LaneLayout& lane, float left, float right );
	void DrawRanges( ImDrawList& drawList, uint32_t track ) const;
	void DrawMarkers( ImDrawList& drawList, uint32_t track, const LaneLayout& lane, float right ) const;
	/** Draws the flash of a marker that playback passed, while it lasts. */
	void DrawFlash( ImDrawList& drawList, const ItemRef& item, const ImVec2& center, float size, ImU32 color ) const;
	/** Returns true if a time is after the end of the animation. */
	[[nodiscard]] bool IsPastEnd( float time ) const;
	/** Handles the mouse over the lanes: selecting, dragging, adding and panning. */
	void HandleLaneInput( const ImVec2& min, const ImVec2& max );
	/** Moves the playhead to a double-clicked item, or adds a marker where an empty lane was double-clicked. */
	void OnLaneDoubleClick( const ItemLayout* hit, const ImVec2& mouse );
	void StartLaneDrag( const ItemLayout* hit, const std::optional<bool>& rangeEnd, const ImVec2& mouse );
	void UpdateLaneDrag( const ImVec2& mouse );
	/** Selects the items in the box from the start of the drag to the mouse. */
	void UpdateBoxSelection( const ImVec2& mouse );
	void EndLaneDrag( const ImVec2& mouse );
	void HandleZoomAndPan( float left, float right, bool ruler );
	void DrawGrid( ImDrawList& drawList, float top, float bottom, float left, float right, bool labels ) const;
	void DrawPlayhead( ImDrawList& drawList, float top, float bottom, float left, float right ) const;

	[[nodiscard]] float TimeToX( float time ) const;
	[[nodiscard]] float XToTime( float x ) const;
	/** Snaps a dragged time to the grid, the playhead and the items that are not dragged; Shift doesn't snap. */
	[[nodiscard]] float Snap( float time, const std::vector<ItemRef>& dragged ) const;
	/** Returns the item under a point, preferring markers, and whether the point is on the begin or end of a range. */
	[[nodiscard]] const ItemLayout* HitItem( const ImVec2& point, std::optional<bool>& rangeEnd ) const;
	/** Returns the track of the lane under a height, if any. */
	[[nodiscard]] std::optional<uint32_t> HitLane( float y ) const;
	/** Returns the track and the curve of the curve lane under a height, if any. */
	[[nodiscard]] std::optional<std::pair<uint32_t, uint32_t>> HitCurveLane( float y ) const;
	[[nodiscard]] static float ValueToY( const CurveLaneLayout& layout, float value );
	[[nodiscard]] static float YToValue( const CurveLaneLayout& layout, float y );
	void ShowItemTooltip( const ItemRef& item ) const;

	AppContext* m_context;

	// View
	/** Time at the left edge of the lanes. */
	float m_viewStart = 0.f;
	float m_pixelsPerSecond = DEFAULT_PIXELS_PER_SECOND;
	float m_laneLeft = 0.f;
	float m_laneWidth = 1.f;
	/** Fit once the view knows its width and the animation is known. */
	bool m_fitPending = true;
	float m_fittedDuration = -1.f;

	// Layout of the last frame, for hit testing
	std::vector<ItemLayout> m_items;
	std::vector<LaneLayout> m_lanes;

	// Dragging
	Drag m_drag = Drag::None;
	ImVec2 m_dragStart;
	/** The item being dragged, and for MoveItems its time when the drag began. */
	ItemRef m_dragItem;
	float m_dragAnchor = 0.f;
	/** Change of value per pixel of the curve lane of a dragged key. */
	float m_dragValuePerPixel = 0.f;
	bool m_dragEnd = false;
	uint32_t m_dragTrack = 0;
	bool m_dragMoved = false;
	/** Items selected when a box selection with Ctrl began. */
	std::vector<ItemRef> m_boxBase;
	bool m_wasPlaying = false;

	// Track and curve names
	std::optional<uint32_t> m_renamedTrack;
	std::optional<std::pair<uint32_t, uint32_t>> m_renamedCurve;
	std::string m_renameText;
	bool m_focusRename = false;

	/** Animation and track names of the tracks whose curves are hidden. */
	std::set<std::pair<std::string, std::string>> m_collapsed;

	/** ImGui time at which markers were passed by playback, for their flash. */
	std::map<ItemRef, double> m_flashes;
};

}
