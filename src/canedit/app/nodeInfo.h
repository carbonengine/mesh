// Copyright © 2026 CCP ehf.

#pragma once

#include <cmf/animationnetworkbuilder.h>

#include <imgui.h>

#include <optional>
#include <string>
#include <vector>

namespace canedit
{

/** Shown for nodes that are not used (see Document::IsNodeUsed) instead of their problems, which are not reported. */
constexpr const char* UNUSED_NODE_HINT = "Not connected to the output: the node is not exported and its problems are ignored.";
/** Shown for used nodes that don't contribute to the pose the preview shows (see EditorSession::ShowPose). */
constexpr const char* NOT_SHOWN_NODE_HINT = "Not part of the shown pose.";

/** A group of node types in the palette. */
struct NodeCategory
{
	const char* name;
	ImU32 color;
	std::vector<cmf::AnimationNodeType> types;
};

/** Returns the node categories shown in the palette. */
const std::vector<NodeCategory>& GetNodeCategories();

/** Returns the header color of a node type. */
ImU32 GetNodeColor( cmf::AnimationNodeType type );

/** Returns the color of edges and sockets of a socket type. */
ImU32 GetSocketColor( cmf::AnimationSocketType type );

/** Returns a short description of a node type for tooltips. */
const char* GetNodeDescription( cmf::AnimationNodeType type );

/** Returns the node name, or its type name if it has none. */
std::string GetNodeTitle( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node );

/** Returns a one line summary of the node settings, for example the animation of an AnimationSample node. */
std::string GetNodeSummary( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node );

/** Returns the name shown for an animation of a blend space node: the animation name, or the file name. The
* overloads also take the animations of additive nodes. */
std::string GetBlendEntryTitle( const std::string& assetPath, const std::string& animationName );
std::string GetBlendEntryTitle( const cmf::AnimationBlend1DEntry& entry );
std::string GetBlendEntryTitle( const cmf::AnimationBlend2DEntry& entry );

/** Returns the color identifying an animation of a blend space node, by its index in the node settings. */
ImU32 GetBlendEntryColor( size_t index );

/** Problems of a single node, shown as badges in the graph. */
struct NodeIssues
{
	/** Prevent evaluation, for example an unconnected pose input. */
	std::vector<std::string> errors;
	/** Worked around, for example a missing animation. */
	std::vector<std::string> warnings;
};

NodeIssues DiagnoseNode( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node );

/** Returns the state name, or "State #n" if it has none. */
std::string GetStateTitle( const cmf::AnimationStateMachineSettings& settings, uint32_t state );

/** Returns a one line description of the condition and blend of a transition of a network. */
std::string GetTransitionSummary( const cmf::AnimationNetworkBuilder& network, const cmf::AnimationTransition& transition );

/** Returns the problems of a state of a StateMachine node that prevent evaluation. */
std::vector<std::string> DiagnoseState( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, uint32_t state );

/** Returns the problem of a transition of a StateMachine node that prevents evaluation, if any. */
std::optional<std::string> DiagnoseTransition( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationTransition& transition );

/** Returns true if a node type can be added to a graph (interface nodes are limited in the root graph and state
* graphs). */
bool CanAddNode( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeType type );

/** Returns the name of a socket type. */
const char* GetSocketTypeName( cmf::AnimationSocketType type );

}
