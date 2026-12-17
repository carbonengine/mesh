// Copyright © 2026 CCP ehf.

#pragma once

#include "animationnetwork.h"

#include <cstdint>

namespace cmf
{

class AnimationNetworkInstance;

/** @brief Inspects the playback state of an AnimationNetworkInstance, for example to show it in an editor.
*
* Get a view with AnimationNetworkInstance::GetDebugView. The view is a small handle that refers to the instance; copy
* it freely. It is valid while the instance exists and isn't moved; a moved instance must be asked for a new view.
*
* Nodes are identified by the index of their graph in can::NetworkData::graphs (the same as the index in
* AnimationNetworkBuilder::GetSaveLayout) and their index in the graph. Nodes of referenced networks can't be queried.
* The queries report the state decided by the last Update; Evaluate doesn't change it.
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

	/** @brief Returns the current state of a StateMachine node.
	* @param graphIndex Index of the graph containing the node.
	* @param nodeIndex Index of the node in the graph.
	* @return Index of the current state, or INVALID_STATE if the node is not a StateMachine node or hasn't contributed
	* to the pose yet.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT uint32_t GetCurrentState( uint32_t graphIndex, uint32_t nodeIndex ) const;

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

	explicit AnimationNetworkDebugView( const AnimationNetworkInstance* instance ) :
		m_instance( instance )
	{
	}

	const AnimationNetworkInstance* m_instance = nullptr;
};

}
