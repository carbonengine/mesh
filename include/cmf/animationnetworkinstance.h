// Copyright © 2026 CCP ehf.

#pragma once

#include "animation.h"
#include "animationnetwork.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>
#include <vector>

namespace cmf
{

namespace detail
{
struct CompiledNetwork;
struct EventListener;
enum class EventKind : uint8_t;
struct EventRecord;
struct MarkerWalk;
struct SampleEventState;
struct Playhead;
struct RandomSwitchState;
struct StateMachineState;
struct StateMachineLayer;
struct SyncGroupState;
struct BlendSpaceState;
enum class PoseOpType : uint8_t;
}

/** @brief A marker crossed by an animation played with a CAM file; see AnimationNetworkInstance::AddMarkerListener.
*
* The strings point into the CAM file and stay valid while the AnimationNetwork is loaded; copy them to keep them
* longer. */
struct AnimationMarkerEvent
{
	std::string_view name;
	/** String argument of the marker; it has no meaning to the library. */
	std::string_view stringArgument;
	/** Numeric argument of the marker; it has no meaning to the library. */
	float numericArgument = 0.f;
	/** Time of the marker in the animation, clamped to the duration of the animation. */
	float time = 0.f;
	/** Sum of the weights in the pose of the animations that crossed the marker in the update; in (0, 1] unless the
	* network uses an animation several times. */
	float weight = 0.f;
	/** Name of the track of the marker. */
	std::string_view track;
	/** Name of the animation, as the CAM file names it. */
	std::string_view animation;
};

/** @brief The begin or end of a marker range of an animation played with a CAM file; see
* AnimationNetworkInstance::AddRangeBeginListener. The strings are valid like those of AnimationMarkerEvent. */
struct AnimationMarkerRangeEvent
{
	std::string_view name;
	/** String argument of the range; it has no meaning to the library. */
	std::string_view stringArgument;
	/** Numeric argument of the range; it has no meaning to the library. */
	float numericArgument = 0.f;
	/** Times of the range in the animation, clamped to the duration of the animation. */
	float beginTime = 0.f;
	float endTime = 0.f;
	/** Name of the track of the range. */
	std::string_view track;
	/** Name of the animation, as the CAM file names it. */
	std::string_view animation;
};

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
* Animations played with CAM files report their markers and marker ranges to listeners: see AddMarkerListener,
* AddRangeBeginListener and AddRangeEndListener.
*
* All instance data is stored in a single memory allocation made by the constructor; Update and Evaluate don't
* allocate memory. The exception is the event buffer of networks with markers: Update grows it while it is too small
* for the events of an update and reuses it afterwards. Instances of the same network can be used on different threads
* at the same time; a single instance must not be used by several threads at once.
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

	/** @brief Playback state of an AnimationSample node, see GetSampleState. */
	struct SampleState
	{
		/** Local time in the animation. */
		float time = 0.f;
		/** Weight of the animation in the pose; markers and ranges are reported while it is above 0. */
		float weight = 0.f;
	};

	/** @brief Returns the playback state of an AnimationSample node decided by the last Update, for example to show its
	* markers in an editor. Nodes are identified like in GetBlend1DInput, and nodes of referenced networks can't be
	* queried.
	* @return false if the node is not an AnimationSample node with an animation or Update hasn't been called yet.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT bool GetSampleState( uint32_t graphIndex, uint32_t nodeIndex, SampleState& state ) const;

	/** Identifies a listener added with AddMarkerListener, AddRangeBeginListener or AddRangeEndListener. */
	using ListenerId = uint32_t;

	/** Callback receiving a marker event. */
	using MarkerListener = std::function<void( const AnimationMarkerEvent& )>;
	/** Callback receiving the begin or end of a marker range. */
	using RangeListener = std::function<void( const AnimationMarkerRangeEvent& )>;

	/** @brief Adds a listener called for every marker that an animation played with a CAM file crosses while it
	* contributes to the pose (it has a weight above 0).
	*
	* Playback moving forward crosses the markers after the previous time up to and including the new time, and moving
	* backward the markers before the previous time down to and including the new time. Looping animations cross their
	* markers again in every cycle; an update crosses at most 64 cycles. An animation that starts or restarts (when its
	* state is entered) crosses the markers at its start, including those at time 0. An animation that starts to
	* contribute to the pose in the middle crosses no markers in that update. Sync group followers and synchronized blend
	* spaces cross the markers on the way to their new time, and so do animations driven by their time input; a jump by
	* more than half the duration of a looping animation is taken as a wrap.
	*
	* Several animations crossing the same marker of the same CAM file in an update are reported once, with the sum of
	* their weights.
	*
	* Listeners are called by Update after it made all decisions, in the order the events happened during the update.
	* Listeners may add and remove listeners, which takes effect for the next event, but must not call Update or
	* EndAllRanges.
	* @return Identifier for RemoveMarkerListener.
	*/
	CARBON_MESH_EXPORT ListenerId AddMarkerListener( MarkerListener listener );

	/** @brief Removes a listener added with AddMarkerListener.
	* @return false if there is no such listener.
	*/
	CARBON_MESH_EXPORT bool RemoveMarkerListener( ListenerId id );

	/** @brief Adds a listener called when a marker range of an animation played with a CAM file begins.
	*
	* A range is active while an animation that contributes to the pose plays inside it; it includes both ends. It
	* begins when playback enters it, when an animation that is inside it starts to contribute to the pose, or when an
	* animation restarts inside it. It ends when playback leaves it, when the animation stops contributing to the pose,
	* restarts or EndAllRanges is called. A non-looping animation that stopped at the end of a range stays inside it,
	* and a range covering a whole looping animation doesn't end when the animation loops.
	*
	* Several animations can play the same range of the same CAM file; the range begins when the first of them enters it
	* and ends when the last of them leaves it. So each begin is followed by exactly one end, and listeners can rely on
	* the begin and end events of a range to alternate. Ranges that are active when listeners are added or removed are
	* not reported again.
	*
	* Listeners are called like those added with AddMarkerListener, together with them in event order.
	* @return Identifier for RemoveRangeBeginListener.
	*/
	CARBON_MESH_EXPORT ListenerId AddRangeBeginListener( RangeListener listener );

	/** @brief Removes a listener added with AddRangeBeginListener.
	* @return false if there is no such listener.
	*/
	CARBON_MESH_EXPORT bool RemoveRangeBeginListener( ListenerId id );

	/** @brief Adds a listener called when a marker range of an animation played with a CAM file ends; see
	* AddRangeBeginListener.
	* @return Identifier for RemoveRangeEndListener.
	*/
	CARBON_MESH_EXPORT ListenerId AddRangeEndListener( RangeListener listener );

	/** @brief Removes a listener added with AddRangeEndListener.
	* @return false if there is no such listener.
	*/
	CARBON_MESH_EXPORT bool RemoveRangeEndListener( ListenerId id );

	/** @brief Ends all active marker ranges and reports them to the range end listeners now, for example before the
	* instance is destroyed. Animations that contribute to the pose begin their ranges again in the next Update. The
	* destructor doesn't report active ranges. */
	CARBON_MESH_EXPORT void EndAllRanges();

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
	[[nodiscard]] detail::SampleEventState* GetEventState( uint32_t sampleIndex ) const;
	void BeginEventTracking();
	void CollectEvents();
	void CollectSampleEvents( uint32_t sampleIndex );
	void NumberMarkerCrossings( size_t firstEvent );
	void WalkMarkers( uint32_t sampleIndex, float start, float distance, bool closedStart, float fractionOffset, float fractionScale );
	void CollectCrossedMarkers( uint32_t sampleIndex, const detail::MarkerWalk& walk );
	void CollectCrossedRanges( uint32_t sampleIndex, const detail::MarkerWalk& walk );
	void JoinRanges( uint32_t sampleIndex, float time, float fraction );
	void ReleaseRanges( uint32_t sampleIndex, float fraction );
	void SetRangeHeld( uint32_t sampleIndex, uint32_t rangeIndex, bool held, float fraction );
	void ApplyEvents();
	void DispatchEvents();
	ListenerId AddListener( detail::EventKind kind, MarkerListener markerListener, RangeListener rangeListener );
	bool RemoveListener( detail::EventKind kind, ListenerId id );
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
	/** Event tracking state of each sample, or nullptr if the network has no markers. */
	detail::SampleEventState* m_sampleEvents = nullptr;
	/** For each range of the marker set of each sample (see detail::SampleInfo::firstRangeState), 1 if the sample is
	* inside the range. */
	uint8_t* m_rangeStates = nullptr;
	/** For each range of the network, the number of samples inside it. */
	uint32_t* m_rangeCounts = nullptr;
	/** Events of the current update: collected per sample, then sorted and turned into the events listeners receive. */
	std::vector<detail::EventRecord> m_collectedEvents;
	std::vector<detail::EventRecord> m_events;
	std::vector<std::unique_ptr<detail::EventListener>> m_listeners;
	ListenerId m_nextListenerId = 1;
	/** Listeners are being called; removed listeners are erased afterwards. */
	bool m_dispatching = false;
	void* m_arena = nullptr;
	/** Pose slot of the output computed by the last Evaluate call, or can::NO_INDEX before the first one. */
	uint32_t m_output = can::NO_INDEX;
	float m_time = 0.f;
	uint32_t m_random = 0;
	/** Update has been called at least once, so the operations to evaluate are decided. */
	bool m_updated = false;
};

}
