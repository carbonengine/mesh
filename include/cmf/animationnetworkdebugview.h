// Copyright © 2026 CCP ehf.

#pragma once

#include "animationnetwork.h"

#include <array>
#include <cstdint>

namespace cmf
{

class AnimationNetworkInstance;

namespace detail
{
class AnimationNetworkInstanceImpl;
}

/** @brief Inspects the playback state of an AnimationNetworkInstance, for example to show it in an editor.
*
* Get a view with AnimationNetworkInstance::GetDebugView. The view is a small handle that refers to the instance; copy
* it freely. It is valid while the instance exists and isn't moved; a moved instance must be asked for a new view.
*
* Nodes are identified by the index of their graph in can::NetworkData::graphs (the same as the index in
* AnimationNetworkBuilder::GetSaveLayout) and their index in the graph. Nodes of referenced networks can't be queried.
* The queries report the state decided by the last Update; Evaluate doesn't change it.
*
* Getting the first view of an instance starts recording the edge weights (GetInputWeight) and the transitions taken
* (GetStateMachineState); they are available after the next Update, see HasData.
*/
class AnimationNetworkDebugView
{
public:
	/** Value returned by GetCurrentState when there is no current state. */
	static constexpr uint32_t INVALID_STATE = can::NO_INDEX;

	/** @brief Creates a view of no instance; all queries fail. */
	AnimationNetworkDebugView() = default;

	/** @brief Returns true if the view refers to a valid instance (see AnimationNetworkInstance::IsValid). */
	[[nodiscard]] CARBON_MESH_EXPORT bool IsValid() const;

	/** @brief Returns true if the instance recorded an Update since the first view was created, so that GetInputWeight
	* and the transitions reported by GetStateMachineState are available. */
	[[nodiscard]] CARBON_MESH_EXPORT bool HasData() const;

	/** @brief How the pose flowing through an edge contributes to the pose of the network, see GetInputWeight. */
	struct InputWeight
	{
		/** Weight of the pose in the output of the network: the sum over all the ways the pose reaches the output. */
		float weight = 0.f;
		/** The pose is computed. It can be computed with weight 0, for example for the base input of an AdditiveBlend
		* node, which is subtracted, or input A of a Blend node with bone weights. */
		bool evaluated = false;
	};

	/** @brief Returns how the pose flowing through the edge connected to a pose input contributes to the output of the
	* network in the last Update.
	*
	* Edges into and out of Subgraph, SubgraphInput and Output nodes carry the pose that passes through them. Edges that
	* carry no pose (for example parameters) and edges that aren't connected report weight 0 and aren't evaluated.
	* @param graphIndex Index of the graph containing the node the edge connects to.
	* @param nodeIndex Index of that node in the graph.
	* @param socket Index of the input socket of the node the edge connects to.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT InputWeight GetInputWeight( uint32_t graphIndex, uint32_t nodeIndex, uint32_t socket ) const;

	/** @brief Returns the current state of a StateMachine node.
	* @param graphIndex Index of the graph containing the node.
	* @param nodeIndex Index of the node in the graph.
	* @return Index of the current state, or INVALID_STATE if the node is not a StateMachine node or hasn't contributed
	* to the pose yet.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT uint32_t GetCurrentState( uint32_t graphIndex, uint32_t nodeIndex ) const;

	/** Value of StateMachineLayer::transition and StateMachineState::lastTransition when there is no transition. */
	static constexpr uint32_t INVALID_TRANSITION = can::NO_INDEX;

	/** Maximum number of states a StateMachine node blends at the same time. */
	static constexpr uint32_t MAX_STATE_MACHINE_LAYERS = 8;

	/** @brief A state of a StateMachine node being blended, see StateMachineState. */
	struct StateMachineLayer
	{
		/** Index of the state. */
		uint32_t state = INVALID_STATE;
		/** Index in can::StateMachineNode::transitions (the order of AnimationStateMachineSettings::transitions) of the
		* transition that entered the state, or INVALID_TRANSITION for the start state. */
		uint32_t transition = INVALID_TRANSITION;
		/** Fade-in progress in [0, 1]; the layer fully covers the layers below it at 1. */
		float progress = 1.f;
	};

	/** @brief State of a StateMachine node, see GetStateMachineState. */
	struct StateMachineState
	{
		/** The states being blended, from the oldest to the current state; the first one is fully visible, each one
		* covers the ones before it by its progress. A layer above the first one whose transition is still blending has
		* a progress below 1. */
		std::array<StateMachineLayer, MAX_STATE_MACHINE_LAYERS> layers;
		uint32_t layerCount = 0;
		/** Weight of the node in the output of the network; 0 if it doesn't contribute. */
		float weight = 0.f;
		/** Index of the last transition taken, like StateMachineLayer::transition, or INVALID_TRANSITION. Transitions
		* with a duration of 0 replace all layers at once, so this is the only trace they leave. */
		uint32_t lastTransition = INVALID_TRANSITION;
		/** Number of transitions taken since the recording started; it changes whenever a transition is taken, even the
		* same one again. */
		uint32_t transitionCount = 0;
	};

	/** @brief Returns the state of a StateMachine node decided by the last Update: the states being blended and the
	* transitions taken. A node that doesn't contribute to the pose keeps the states of the last Update it contributed
	* in.
	* @param graphIndex Index of the graph containing the node.
	* @param nodeIndex Index of the node in the graph.
	* @param state Receives the state. Its lastTransition and transitionCount stay at their defaults until HasData.
	* @return false if the node is not a StateMachine node or Update hasn't been called yet.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT bool GetStateMachineState( uint32_t graphIndex, uint32_t nodeIndex, StateMachineState& state ) const;

	/** @brief Returns true if an AnimationSample node leads its sync group.
	*
	* The leader is chosen by Update among the members of the group that contribute to the pose.
	* @param graphIndex Index of the graph containing the node.
	* @param nodeIndex Index of the node in the graph.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT bool IsSyncLeader( uint32_t graphIndex, uint32_t nodeIndex ) const;

	/** @brief Returns the value of the x input of a Blend1D or AdditiveBlend1D node after smoothing, as used by the
	* last Update, and the input value it moves towards. Use GetBlend1DWeights to get the weights of the animations at
	* the value. Without smoothing, both are the same.
	* @param graphIndex Index of the graph containing the node.
	* @param nodeIndex Index of the node in the graph.
	* @param value Receives the value after smoothing.
	* @param target Receives the value of the x input before smoothing.
	* @return false if the node is not a Blend1D or AdditiveBlend1D node with animations or Update hasn't been called
	* yet.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT bool GetBlend1DInput( uint32_t graphIndex, uint32_t nodeIndex, float& value, float& target ) const;

	/** @brief Values of the inputs of a Blend2D or AdditiveBlend2D node, see GetBlend2DInput. */
	struct Blend2DInput
	{
		/** Values of the x and y inputs after smoothing. */
		float x = 0.f;
		float y = 0.f;
		/** Values of the x and y inputs before smoothing, which the smoothed values move towards. */
		float targetX = 0.f;
		float targetY = 0.f;
	};

	/** @brief Returns the values of the x and y inputs of a Blend2D or AdditiveBlend2D node used by the last Update,
	* after and before smoothing. Use GetBlend2DWeights to get the weights of the animations at the smoothed values.
	* @param graphIndex Index of the graph containing the node.
	* @param nodeIndex Index of the node in the graph.
	* @param input Receives the values.
	* @return false if the node is not a Blend2D or AdditiveBlend2D node with animations or Update hasn't been called
	* yet.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT bool GetBlend2DInput( uint32_t graphIndex, uint32_t nodeIndex, Blend2DInput& input ) const;

	/** @brief Playback state of an AnimationSample node, see GetSampleState. */
	struct SampleState
	{
		/** Local time in the animation. */
		float time = 0.f;
		/** Weight of the animation in the pose; markers and ranges are reported while it is above 0. */
		float weight = 0.f;
	};

	/** @brief Returns the playback state of an AnimationSample node decided by the last Update.
	* @param graphIndex Index of the graph containing the node.
	* @param nodeIndex Index of the node in the graph.
	* @param state Receives the state.
	* @return false if the node is not an AnimationSample node with an animation or Update hasn't been called yet.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT bool GetSampleState( uint32_t graphIndex, uint32_t nodeIndex, SampleState& state ) const;

	/** @brief Playback state of a RuntimeAnimation node, see GetRuntimeAnimationState. */
	struct RuntimeAnimationState
	{
		/** The animation played last, or nullptr if the node plays no animation. */
		const RuntimeAnimation* animation = nullptr;
		/** Local time in the animation. */
		float time = 0.f;
		/** Weight of the animation over the pose input of the node: it rises while the animation blends in and falls
		* while it blends out. */
		float weight = 0.f;
	};

	/** @brief Returns the playback state of the animation a RuntimeAnimation node started last, as decided by the last
	* Update. A node whose animations have faded out, or that plays none, has no animation and weight 0.
	* @param node Index of the node, see AnimationNetworkInstance::FindRuntimeAnimationNode.
	* @param state Receives the state.
	* @return false if the instance is invalid or there is no such node.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT bool GetRuntimeAnimationState( uint32_t node, RuntimeAnimationState& state ) const;

private:
	friend class AnimationNetworkInstance;

	explicit AnimationNetworkDebugView( const detail::AnimationNetworkInstanceImpl* impl ) :
		m_impl( impl )
	{
	}

	const detail::AnimationNetworkInstanceImpl* m_impl = nullptr;
};

}
