// Copyright © 2026 CCP ehf.

#pragma once

#include "animation.h"
#include "animationnetwork.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

namespace cmf
{

namespace detail
{
struct CompiledNetwork;
struct Playhead;
struct RandomSwitchState;
struct StateMachineState;
struct StateMachineLayer;
struct SyncGroupState;
struct BlendSpaceState;
enum class PoseOpType : uint8_t;
}

/** @brief Evaluates an AnimationNetwork for one animated object.
*
* Create one instance per animated object. Each frame, set the control parameters, call Update with the elapsed
* time and Evaluate to compute the pose: the local bone transforms of the skeleton and the weights of the blend shapes
* the network animates (see AnimationNetwork::GetBlendShapeName). The instance keeps the playback state of the
* network: the playhead of every AnimationSample node and of every animation of the blend space nodes, the smoothed
* inputs of these nodes, the selection of every RandomSwitch node and the states of every StateMachine node.
*
* Update advances the time and makes all decisions: it applies the parameter values, takes StateMachine transitions,
* rerolls RandomSwitch nodes and decides which nodes contribute to the pose. Evaluate only computes the pose decided
* by the last Update and changes no state, so it can be skipped, for example for objects that are not visible, or
* called several times. Parameters set after Update take effect at the next Update.
*
* All instance data is stored in a single memory allocation made by the constructor; Update and Evaluate don't
* allocate memory. Instances of the same network can be used on different threads at the same time; a single
* instance must not be used by several threads at once.
*
* The network must be ready (AnimationNetwork::IsReady) when the instance is created, must outlive the instance and
* must not be loaded again while the instance exists.
*/
class AnimationNetworkInstance
{
public:
	/** Value returned by FindParameter for unknown names. */
	static constexpr uint32_t INVALID_PARAMETER = can::NO_INDEX;

	/** @brief Creates an instance of a ready network. If the network isn't ready, the instance is invalid.
	* @param network The network to evaluate.
	* @param seed Seed of the random number generator used by RandomSwitch nodes.
	*/
	CARBON_MESH_EXPORT explicit AnimationNetworkInstance( const AnimationNetwork& network, uint32_t seed = 0 );
	CARBON_MESH_EXPORT ~AnimationNetworkInstance();

	AnimationNetworkInstance( const AnimationNetworkInstance& ) = delete;
	AnimationNetworkInstance& operator=( const AnimationNetworkInstance& ) = delete;
	CARBON_MESH_EXPORT AnimationNetworkInstance( AnimationNetworkInstance&& ) noexcept;
	CARBON_MESH_EXPORT AnimationNetworkInstance& operator=( AnimationNetworkInstance&& ) noexcept;

	/** @brief Returns true if the instance was created for a ready network that hasn't been reloaded since. */
	[[nodiscard]] CARBON_MESH_EXPORT bool IsValid() const;

	/** @brief Returns the index of a control parameter, or INVALID_PARAMETER. Look up indices once and use them
	* with SetParameter every frame. */
	[[nodiscard]] CARBON_MESH_EXPORT uint32_t FindParameter( std::string_view name ) const;

	/** @brief Sets a control parameter. The value is clamped to the parameter range and takes effect at the next
	* Update. */
	CARBON_MESH_EXPORT void SetParameter( uint32_t index, float value );

	/** @brief Returns the value of a control parameter, including changes not yet applied by Update. */
	[[nodiscard]] CARBON_MESH_EXPORT float GetParameter( uint32_t index ) const;

	/** @brief Advances the network by deltaTime and decides the pose that Evaluate computes.
	*
	* Applies the parameter values, smooths the inputs of the blend space nodes, advances the playheads of all
	* AnimationSample nodes and blend space animations by deltaTime multiplied by their speed input, advances the
	* StateMachine nodes that contributed to the pose, takes StateMachine transitions, rerolls RandomSwitch nodes and
	* decides which nodes contribute to the pose. Playheads advance whether or not their node contributes to the pose,
	* so that a node that becomes active again continues in sync. Update( 0 ) applies changed parameters without
	* advancing time; smoothed blend space inputs don't move then.
	*/
	CARBON_MESH_EXPORT void Update( float deltaTime );

	/** @brief Computes the pose decided by the last Update. Only nodes that contribute to the result are evaluated.
	*
	* Evaluate doesn't change the state of the instance.
	* @return false if the instance is invalid or Update hasn't been called yet.
	*/
	CARBON_MESH_EXPORT bool Evaluate();

	/** @brief Returns the total time passed to Update. */
	[[nodiscard]] CARBON_MESH_EXPORT float GetTime() const;

	/** @brief Returns the number of skeleton bones, 0 for invalid instances and networks without a skeleton. */
	[[nodiscard]] CARBON_MESH_EXPORT uint32_t GetBoneCount() const;

	/** @brief Returns the local bone transforms computed by the last Evaluate call, one per skeleton bone, or nullptr
	* if Evaluate hasn't succeeded yet or the network has no skeleton. The data is valid until the next Evaluate
	* call. */
	[[nodiscard]] CARBON_MESH_EXPORT const Transform* GetLocalTransforms() const;

	/** @brief Copies the bone transforms computed by the last Evaluate call. For networks without a skeleton, the pose
	* has no skeleton and no bones. */
	CARBON_MESH_EXPORT void GetPose( SkeletonPose& pose ) const;

	/** @brief Returns the number of blend shapes the network animates, 0 for invalid instances. The same as
	* AnimationNetwork::GetBlendShapeCount. */
	[[nodiscard]] CARBON_MESH_EXPORT uint32_t GetBlendShapeCount() const;

	/** @brief Returns the blend shape weights computed by the last Evaluate call, one per blend shape in the order of
	* AnimationNetwork::GetBlendShapeName, or nullptr if Evaluate hasn't succeeded yet or the network animates no
	* blend shapes. The data is valid until the next Evaluate call.
	*
	* Blend shapes an animation doesn't animate have weight 0 in its pose. Weights are not clamped: blending and
	* additive blending can produce weights outside of the range of the animations.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT const float* GetBlendShapeWeights() const;

	/** @brief Returns the current state of a StateMachine node, for example to show it in an editor.
	* @param graphIndex Index of the graph containing the node in can::NetworkData::graphs (the same as the index in
	* AnimationNetworkBuilder::GetSaveLayout).
	* @param nodeIndex Index of the node in the graph.
	* @return Index of the current state, or INVALID_STATE if the node is not a StateMachine node or hasn't contributed
	* to the pose yet.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT uint32_t GetCurrentState( uint32_t graphIndex, uint32_t nodeIndex ) const;

	/** Value returned by GetCurrentState when there is no current state. */
	static constexpr uint32_t INVALID_STATE = can::NO_INDEX;

	/** @brief Returns true if an AnimationSample node leads its sync group, for example to show it in an editor.
	*
	* The leader is chosen by Update among the members of the group that contribute to the pose. Nodes of referenced
	* networks can't be queried.
	* @param graphIndex Index of the graph containing the node in can::NetworkData::graphs (the same as the index in
	* AnimationNetworkBuilder::GetSaveLayout).
	* @param nodeIndex Index of the node in the graph.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT bool IsSyncLeader( uint32_t graphIndex, uint32_t nodeIndex ) const;

	/** @brief Returns the value of the x input of a Blend1D or AdditiveBlend1D node after smoothing, as used by the
	* last Update, and the
	* input value it moves towards, for example to show them in an editor. Use GetBlend1DWeights to get the weights of
	* the animations at the value. Without smoothing, both are the same.
	*
	* Nodes of referenced networks can't be queried.
	* @param graphIndex Index of the graph containing the node in can::NetworkData::graphs (the same as the index in
	* AnimationNetworkBuilder::GetSaveLayout).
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
	* after and before
	* smoothing, for example to show them in an editor. Use GetBlend2DWeights to get the weights of the animations at
	* the smoothed values. Nodes are identified like in GetBlend1DInput, and nodes of referenced networks can't be
	* queried.
	* @return false if the node is not a Blend2D or AdditiveBlend2D node with animations or Update hasn't been called
	* yet.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT bool GetBlend2DInput( uint32_t graphIndex, uint32_t nodeIndex, Blend2DInput& input ) const;

private:
	void EvaluateFloats();
	/** Functions implementing one pose operation type. */
	struct OperationHandlers
	{
		/** Marks the inputs the operation needs; called for all operations, needed or not, in reverse order. */
		void ( AnimationNetworkInstance::*markInputs )( uint32_t opIndex, bool needed ) = nullptr;
		/** Returns true if the output of a needed operation finishes an animation cycle in this update; called in
		* evaluation order. */
		bool ( AnimationNetworkInstance::*cycles )( uint32_t opIndex ) = nullptr;
		/** Computes the output of a needed operation. */
		void ( AnimationNetworkInstance::*execute )( uint32_t opIndex ) = nullptr;
	};

	static OperationHandlers GetOperationHandlers( detail::PoseOpType type );
	static const OperationHandlers& GetHandlers( detail::PoseOpType type );

	void AdvancePlayheads( float deltaTime );
	void AdvancePlayhead( uint32_t sampleIndex, float timeDelta, bool loop );
	void UpdateBlendSpaces( float deltaTime );
	void SmoothBlendSpaceInput( uint32_t blendIndex, float deltaTime );
	void UpdateBlendSpaceWeights( uint32_t blendIndex );
	void AdvanceSynchronizedBlendSpace( uint32_t blendIndex, float timeDelta, bool loop );
	void ResetBlendSpace( uint32_t blendIndex );
	[[nodiscard]] uint32_t GetBlendSpaceDominantEntry( uint32_t blendIndex ) const;
	[[nodiscard]] uint32_t FindBlendSpace( uint32_t graphIndex, uint32_t nodeIndex, uint32_t dimensions ) const;
	[[nodiscard]] bool IsBlendSpaceFinished( uint32_t blendIndex ) const;
	void MarkNeededOperations();
	void PropagateCycles();
	void ExecuteOperations();
	[[nodiscard]] Transform* GetPoseSlot( uint32_t slot ) const;
	[[nodiscard]] float* GetBlendShapeSlot( uint32_t slot ) const;
	/** Bone transforms and blend shape weights of the output of an operation. */
	[[nodiscard]] const Transform* GetOutputTransforms( uint32_t opIndex ) const;
	[[nodiscard]] const float* GetOutputBlendShapes( uint32_t opIndex ) const;
	[[nodiscard]] const Transform* GetSlotTransforms( uint32_t slot ) const;
	[[nodiscard]] const float* GetSlotBlendShapes( uint32_t slot ) const;
	/** Weight array of an operation with bone weights, or nullptr. */
	[[nodiscard]] const float* GetBoneWeights( uint32_t opIndex ) const;
	void MarkInput( uint32_t inputOpIndex, float weight );
	void SynchronizeGroups();
	void ChooseSyncLeaders();
	void FollowLeader( uint32_t sampleIndex, float phase, bool leaderCycled );
	[[nodiscard]] float GetSamplePhase( uint32_t sampleIndex ) const;
	void PassThrough( uint32_t opIndex, uint32_t inputOpIndex );
	[[nodiscard]] bool InputCycles( uint32_t inputOpIndex ) const;
	[[nodiscard]] uint32_t GetTopLayerInput( uint32_t opIndex ) const;

	void MarkNoInputs( uint32_t opIndex, bool needed );
	void MarkBlendInputs( uint32_t opIndex, bool needed );
	void MarkAdditiveBlendInputs( uint32_t opIndex, bool needed );
	void MarkSwitchInputs( uint32_t opIndex, bool needed );
	void MarkRandomSwitchInputs( uint32_t opIndex, bool needed );
	void MarkStateMachineInputs( uint32_t opIndex, bool needed );
	void MarkBlendSpaceInputs( uint32_t opIndex, bool needed );

	bool SampleCycles( uint32_t opIndex );
	bool NeverCycles( uint32_t opIndex );
	bool BlendCycles( uint32_t opIndex );
	bool AdditiveBlendCycles( uint32_t opIndex );
	bool SelectionCycles( uint32_t opIndex );
	bool RandomSwitchCycles( uint32_t opIndex );
	bool StateMachineCycles( uint32_t opIndex );
	bool BlendSpaceCycles( uint32_t opIndex );

	void ExecuteSample( uint32_t opIndex );
	void ExecuteRestPose( uint32_t opIndex );
	void ExecuteBlend( uint32_t opIndex );
	void ExecuteAdditiveBlend( uint32_t opIndex );
	void ExecuteSelection( uint32_t opIndex );
	void ExecuteStateMachine( uint32_t opIndex );
	void ExecuteBlendSpace( uint32_t opIndex );
	void ExecuteAdditiveBlendSpace( uint32_t opIndex );
	void ExecuteAdditiveBlendSpaceShapes( uint32_t opIndex, float alpha, float secondAlpha, float thirdAlpha );
	void UpdateStateMachines( float deltaTime );
	[[nodiscard]] bool IsTransitionSatisfied( uint32_t machineIndex, uint32_t transitionIndex );
	void EnterState( uint32_t machineIndex, uint32_t state, float duration );
	void SampleAnimation( uint32_t sampleIndex, Transform* output, float* blendShapes );
	[[nodiscard]] float GetSampleTime( uint32_t sampleIndex ) const;
	[[nodiscard]] uint32_t GetSwitchSelection( uint32_t opIndex ) const;
	void Reroll( uint32_t randomSwitchIndex );
	uint32_t NextRandom();

	const AnimationNetwork* m_network = nullptr;
	const detail::CompiledNetwork* m_compiled = nullptr;
	uint32_t m_loadId = 0;
	std::unique_ptr<std::byte[]> m_block; // NOLINT(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays): owner of the raw memory block
	/** Parameter values set by SetParameter; Update copies them to the float slots. */
	float* m_parameters = nullptr;
	float* m_floats = nullptr;
	detail::Playhead* m_playheads = nullptr;
	CurveEvaluationCache<Vector3>* m_vectorCaches = nullptr;
	CurveEvaluationCache<Vector4>* m_quaternionCaches = nullptr;
	detail::RandomSwitchState* m_randomStates = nullptr;
	detail::StateMachineState* m_stateMachineStates = nullptr;
	detail::StateMachineLayer* m_stateMachineLayers = nullptr;
	detail::BlendSpaceState* m_blendSpaceStates = nullptr;
	/** Pose slot holding the output of each operation: its own slot, the slot of an input it passes through, or
	* REST_POSE_SLOT. */
	uint32_t* m_opOutputs = nullptr;
	uint8_t* m_opFlags = nullptr;
	/** Switch, RandomSwitch: the input selected by the last Update. */
	uint32_t* m_opSelections = nullptr;
	/** Weight of the output of each operation in the pose decided by the last Update. */
	float* m_opWeights = nullptr;
	detail::SyncGroupState* m_syncGroups = nullptr;
	Transform* m_poseSlots = nullptr;
	float* m_blendShapeSlots = nullptr;
	CurveEvaluationCache<float>* m_blendShapeCaches = nullptr;
	void* m_arena = nullptr;
	/** Pose slot of the output computed by the last Evaluate call, or can::NO_INDEX before the first one. */
	uint32_t m_output = can::NO_INDEX;
	float m_time = 0.f;
	uint32_t m_random = 0;
	/** Update has been called at least once, so the operations to evaluate are decided. */
	bool m_updated = false;
};

}
