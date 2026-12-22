// Copyright © 2026 CCP ehf.

#pragma once

#include "document.h"

#include <cmf/animationnetworkbuilder.h>

#include <map>
#include <optional>
#include <vector>

namespace canedit
{

/** A Pose output of a node whose pose the preview shows instead of the output of the network. */
struct ShownPose
{
	/** Path to the graph containing the node. It enters Subgraph nodes and states, and doesn't end in a state machine
	* or blend space view. */
	GraphPath graph;
	/** The Pose output socket. */
	cmf::AnimationSocketRef output;

	bool operator==( const ShownPose& other ) const
	{
		return graph == other.graph && output == other.output;
	}
	bool operator!=( const ShownPose& other ) const
	{
		return !( *this == other );
	}
};

/** Returns true if the output of a shown pose is a Pose output of a node in a graph of the document. The output
* doesn't need to be connected. */
[[nodiscard]] bool IsShownPoseValid( const Document& document, const ShownPose& pose );

/** The network the preview evaluates to show a pose: a copy of the document network whose output is the shown
* output.
*
* In the copy, the shown output is connected to the Output node of its graph. If that graph is a subgraph, the
* output goes to a new Output node that replaces the outputs of the subgraph, and the output of the Subgraph node is
* connected to the Output node of the graph containing it, and so on up to the root graph. If the graph is a state, its StateMachine node
* starts in that state and has no transitions, so that it stays in it.
*
* Nodes keep their handles in the copy, so nodes of the document can be located in the network the preview evaluates
* (see LocateExported).
*/
class PosePreview
{
public:
	/** The loader must outlive the object. */
	explicit PosePreview( cmf::AnimationAssetLoader& loader );

	/** Builds the network for a shown pose of the document. Fails, leaving no network, if the shown pose is not valid
	* (see IsShownPoseValid). */
	cmf::ValidationResult Build( const Document& document, const ShownPose& pose );
	/** Forgets the network. */
	void Clear();

	/** Returns true if a network was built. */
	[[nodiscard]] bool IsBuilt() const;
	/** Returns the built network, or an empty network if none is built. */
	[[nodiscard]] const cmf::AnimationNetworkBuilder& GetNetwork() const;

	/** Returns the location of a node of the document network in the saved network of the preview (see
	* AnimationNetworkBuilder::GetSaveLayout), or nullopt if the preview doesn't use the node. The graph must belong
	* to the document network as it was when the network was built. */
	[[nodiscard]] std::optional<NodeLocation> LocateExported( const cmf::AnimationGraphBuilder& documentGraph, cmf::AnimationNodeId node ) const;
	/** Returns true if the node of the document network contributes to the shown pose. Nodes in the states a
	* StateMachine node doesn't enter because it stays in the state of the shown pose don't. */
	[[nodiscard]] bool IsNodeUsed( const cmf::AnimationGraphBuilder& documentGraph, cmf::AnimationNodeId node ) const;
	/** Returns the state a StateMachine node of the document network stays in because the shown pose is in it, or
	* nullopt if the node takes its transitions as usual. */
	[[nodiscard]] std::optional<uint32_t> GetPinnedState( const cmf::AnimationGraphBuilder& documentGraph, cmf::AnimationNodeId node ) const;

private:
	/** Connects the shown output to the output of the root graph of the copied network (see the class description). */
	cmf::ValidationResult RouteToRootOutput( const ShownPose& pose );
	/** Finds the StateMachine nodes the path of the shown pose goes through states of. */
	void FindPinnedStates( const Document& document, const ShownPose& pose );
	/** Finds the graphs of the document network in the save layout of the copied network. */
	void MapSavedGraphs( const Document& document );

	/** A StateMachine node that stays in the state containing the shown pose. */
	struct PinnedState
	{
		const cmf::AnimationGraphBuilder* graph = nullptr;
		cmf::AnimationNodeId node;
		uint32_t state = 0;
	};

	cmf::AnimationNetworkBuilder m_network;
	bool m_built = false;
	/** Save layout of m_network, and the index in it of each graph of the document network the preview uses. */
	std::vector<cmf::AnimationGraphLayout> m_saveLayout;
	std::map<const cmf::AnimationGraphBuilder*, uint32_t> m_savedGraphs;
	std::vector<PinnedState> m_pinnedStates;
};

}
