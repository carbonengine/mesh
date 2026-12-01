// Copyright © 2026 CCP ehf.

#pragma once

#include "document.h"

#include <imgui.h>

#include <map>
#include <set>
#include <string>
#include <tuple>

namespace canedit
{

class PreviewController; // NOLINT(readability-identifier-naming): forward declaration of a CamelCase class

/** What the sync group highlighting mode shows: the color of each sync group and where the current leaders of the
* preview are. Rebuilt every frame while the mode is on. */
class SyncHighlight
{
public:
	struct Group
	{
		ImU32 color = 0;
		/** Title of the node leading the group in the preview, empty if no node leads it. */
		std::string leader;
	};

	/** Collects the sync groups of the document and the leaders of the preview. */
	void Update( const Document& document, const PreviewController& preview );

	[[nodiscard]] const std::map<std::string, Group>& GetGroups() const;
	/** Returns the color of a sync group. */
	[[nodiscard]] static ImU32 GetColor( const std::string& group );

	/** Returns true if a node leads its sync group in the preview. */
	[[nodiscard]] bool IsLeader( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node ) const;
	/** Returns true if a Subgraph or StateMachine node contains the leader of a sync group. */
	[[nodiscard]] bool ContainsLeader( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node ) const;
	/** Returns true if a state of a StateMachine node contains the leader of a sync group. */
	[[nodiscard]] bool StateContainsLeader( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, uint32_t state ) const;

private:
	/** A node, or a state of a StateMachine node (NO_STATE for nodes). */
	using NodeKey = std::tuple<const cmf::AnimationGraphBuilder*, uint32_t, uint32_t, uint32_t>;

	void AddGraph( const Document& document, const PreviewController& preview, const cmf::AnimationGraphBuilder& graph, std::vector<NodeKey>& ancestors );
	static NodeKey MakeKey( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, uint32_t state );

	std::map<std::string, Group> m_groups;
	std::set<NodeKey> m_leaders;
	/** Subgraph and StateMachine nodes, and states, that contain a leader. */
	std::set<NodeKey> m_leaderContainers;
};

/** Draws a small crown marking the leader of a sync group, centered horizontally on center.x, with its base at
* center.y + size / 2. */
void DrawCrown( ImDrawList& drawList, ImVec2 center, float size, ImU32 color );

/** Draws one dot per sync group in a row ending at right, vertically centered on right.y. */
void DrawSyncGroupDots( ImDrawList& drawList, ImVec2 right, float radius, const std::set<std::string>& groups );

/** Draws the legend of the sync groups in the top right corner of a canvas. */
void DrawSyncGroupLegend( ImDrawList& drawList, ImVec2 canvasMin, ImVec2 canvasMax, const SyncHighlight& highlight );

}
