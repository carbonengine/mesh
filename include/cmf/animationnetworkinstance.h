// Copyright © 2026 CCP ehf.

#pragma once

#include "animation.h"
#include "animationnetwork.h"
#include "animationnetworkdebugview.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cmf
{

namespace detail
{
struct CompiledNetwork;
struct DebugData;
struct EventListener;
enum class EventKind : uint8_t;
struct EventRecord;
struct MarkerWalk;
struct SampleEventState;
struct Playhead;
struct RandomSwitchState;
struct StateMachineState;
struct StateMachineLayer;
struct TransitionInfo;
struct SyncGroupState;
struct BlendSpaceState;
struct RuntimeNodeState;
struct RuntimeSlot;
struct EventSource;
struct TriggeredSignal;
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
};

/** @brief Evaluates an AnimationNetwork for one animated object.
*
* Create one instance per animated object. Each frame, set the control parameters, call Update with the elapsed
* time and Evaluate to compute the pose: the local bone transforms of the skeleton and the values of the scalar curves
* of the instance (see GetScalarCurveName). The instance keeps the playback state of the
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
* RuntimeAnimation nodes play animations chosen at runtime over their pose input: see PlayRuntimeAnimation.
*
* All instance data is stored in memory allocated by the constructor; Update and Evaluate don't allocate memory. The
* exceptions are the event buffer of networks with markers, the playback state of animations played on
* RuntimeAnimation nodes and the scalar curves these animations add: Update grows them while they are too small and
* reuses them afterwards. Update releases the
* animations played on RuntimeAnimation nodes once they have blended out, which frees them if nothing else references
* them. Instances of the same network can be used on different threads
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

	/** @brief Returns the value of a control parameter, including changes not yet applied by Update and the values
	* set by signal handlers. */
	[[nodiscard]] CARBON_MESH_EXPORT float GetParameter( uint32_t index ) const;

	/** Value returned by FindSignal for unknown names. */
	static constexpr uint32_t INVALID_SIGNAL = can::NO_INDEX;

	/** @brief Returns the index of a signal the network reacts to, or INVALID_SIGNAL. Signals are numbered like in
	* AnimationNetwork::GetSignalName. Look up indices once and use them with TriggerSignal. */
	[[nodiscard]] CARBON_MESH_EXPORT uint32_t FindSignal( std::string_view name ) const;

	/** @brief Triggers a signal. It takes effect at the next Update.
	*
	* At the start of the next Update, after the parameter values are applied, the actions of the triggered signals
	* are executed in the order the signals were triggered; a signal triggered several times executes its actions each
	* time. An action that sets a parameter of the network replaces the value set with SetParameter, and GetParameter
	* returns it afterwards. An action that sets a parameter of a network played by a NetworkReference node replaces
	* the value of the node input for that Update only. Transitions with a Signal condition for the signal can be
	* taken in that Update; a state machine that doesn't contribute to the pose, or isn't in the source state of the
	* transition, ignores the signal.
	*
	* Invalid indices are ignored, like signals triggered on invalid instances. Arguments the signal doesn't declare
	* are ignored. Triggering allocates memory while the queue of signals is too small for the signals triggered
	* between two updates. Signals may be triggered by marker listeners; they take effect at the next Update.
	* @param index Index of the signal, see FindSignal.
	* @param argument0 First argument; it has no meaning to the library.
	* @param argument1 Second argument.
	* @param argument2 Third argument.
	*/
	CARBON_MESH_EXPORT void TriggerSignal( uint32_t index, float argument0 = 0.f, float argument1 = 0.f, float argument2 = 0.f );

	/** @brief Triggers the signal with a name; see the overload taking a signal index. Unknown names are ignored. */
	CARBON_MESH_EXPORT void TriggerSignal( std::string_view name, float argument0 = 0.f, float argument1 = 0.f, float argument2 = 0.f );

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

	/** @brief Returns the number of scalar curves of the instance, 0 for invalid instances: the scalar curves the
	* network animates (AnimationNetwork::GetScalarCurveCount), followed by the scalar curves that the runtime
	* animations played on the instance added (see PlayRuntimeAnimation). The count grows in the Update that starts an
	* animation with scalar curves the instance doesn't have yet, and never shrinks. */
	[[nodiscard]] CARBON_MESH_EXPORT uint32_t GetScalarCurveCount() const;

	/** @brief Returns the name of a scalar curve of the instance, or an empty string if the index is out of range.
	*
	* The scalar curves of the network come first, in the order of AnimationNetwork::GetScalarCurveName. The scalar
	* curves added by runtime animations follow in the order they were added; their indices don't change once they are
	* added. Match the names of the MorphTarget curves (see GetScalarCurveType) to the morph targets of meshes when
	* GetScalarCurveCount changes, not every frame. The string is valid until the instance is destroyed or the network
	* is loaded again.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT std::string_view GetScalarCurveName( uint32_t index ) const;

	/** @brief Returns the type of a scalar curve of the instance: AnimationChannelTargetType::MorphTarget for blend
	* shape weights, AnimationChannelTargetType::Other for other values. Returns Other if the index is out of range. */
	[[nodiscard]] CARBON_MESH_EXPORT AnimationChannelTargetType GetScalarCurveType( uint32_t index ) const;

	/** @brief Returns the scalar curve values computed by the last Evaluate call, one per scalar curve in the order of
	* GetScalarCurveName, or nullptr if Evaluate hasn't succeeded yet or the instance has no scalar curves. The data is
	* valid until the next Update or Evaluate call.
	*
	* Scalar curves an animation doesn't animate are 0 in its pose. Values are not clamped: they keep the range of the
	* animations, and blending and additive blending can produce values outside of it.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT const float* GetScalarCurveValues() const;

	/** @brief Returns a view for inspecting the playback state of the instance, for example to show it in an editor.
	*
	* The first call on a valid instance starts recording the debugging data that some queries of the view report,
	* such as the weights of the edges and the transitions taken; it allocates memory for it and makes Update a
	* little slower for the rest of the life of the instance. See AnimationNetworkDebugView. */
	[[nodiscard]] CARBON_MESH_EXPORT AnimationNetworkDebugView GetDebugView();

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

	/** Value returned by FindRuntimeAnimationNode for unknown names. */
	static constexpr uint32_t INVALID_RUNTIME_NODE = can::NO_INDEX;

	/** @brief How the weight of a runtime animation changes over a blend time while it fades in or out.
	*
	* The names match BlendSmoothing, but the curves map the progress of a fade to a weight. Values that are not one of
	* the enumerators blend like Linear.
	*/
	using BlendCurve = cam::BlendCurve;

	/** @brief A blend time and curve of a runtime animation. */
	using BlendSettings = cam::BlendSettings;

	/** @brief How PlayRuntimeAnimation plays an animation. */
	struct RuntimeAnimationSettings
	{
		/** Playback speed; 1 plays at the speed of the animation, negative values play it backwards. A non-looping
		* animation played backwards ends at its start. */
		float speed = 1.f;
		/** How the animation fades in over the pose input of the node, and over the animation the node played before,
		* which fades out over the same time and along the same curve. A blend time of 0 starts at full weight. When
		* it isn't set, the blend in of the animation is used (see RuntimeAnimation::GetBlendIn). */
		std::optional<BlendSettings> blendIn;
		/** How a non-looping animation fades out before it ends, so that it has faded out completely when it reaches
		* its end; a blend time of 0 plays it at full weight until its end. When the blend times add up to more than
		* the playback time of the animation, both are scaled down to fit it. Looping animations play until they are
		* stopped and only use it for StopRuntimeAnimation. Its curve is also used when StopRuntimeAnimation stops the
		* animation. When it isn't set, the blend out of the animation is used (see RuntimeAnimation::GetBlendOut). */
		std::optional<BlendSettings> blendOut;
		/** Time in seconds in the animation to start at; it is clamped to the duration of the animation, or wrapped
		* for looping animations. */
		float startTime = 0.f;
		/** Play the animation in a loop until StopRuntimeAnimation is called or another animation is played. */
		bool loop = false;
	};

	/** @brief Returns the index of the RuntimeAnimation node with a name, or INVALID_RUNTIME_NODE. Only nodes of the
	* network the instance was created for are found, not the nodes of the networks it references. Look up indices once
	* and use them with the functions that take one. */
	[[nodiscard]] CARBON_MESH_EXPORT uint32_t FindRuntimeAnimationNode( std::string_view name ) const;

	/** @brief Plays an animation on a RuntimeAnimation node, starting at the next Update.
	*
	* The animation replaces the pose input of the node for the bones and scalar curves it animates, faded in as
	* RuntimeAnimationSettings::blendIn says; the other bones and scalar curves keep the pose input. Blend settings that
	* aren't set fall back to those of the animation, which come from its CAM file entry (see
	* RuntimeAnimation::GetBlendIn and RuntimeAnimation::GetBlendOut). Scalar curves of the
	* animation that the instance doesn't have yet are added to it in the next Update, with value 0 everywhere
	* else in the network (see GetScalarCurveName). An animation the node
	* was playing fades out over the same time and along the same curve as the blend in of the new animation while the
	* new animation fades in. The node plays at most two animations:
	* playing a third one while a previous one is still fading out drops the one that is fading out at once.
	*
	* The animation keeps playing whether or not the node contributes to the pose, and it reports its markers and
	* ranges like the animations of AnimationSample nodes while it does. The instance keeps a reference to the
	* animation until it has faded out. Calls before an Update replace each other: only the last Play or Stop call on a
	* node takes effect.
	* @param node Index of the node, see FindRuntimeAnimationNode.
	* @param animation Animation prepared by the network of the instance, see AnimationNetwork::PrepareRuntimeAnimation.
	* @param settings How the animation is played.
	* @return false if the instance is invalid, there is no such node or the animation is nullptr or was prepared by
	* another network or before the network was loaded again.
	*/
	CARBON_MESH_EXPORT bool PlayRuntimeAnimation( uint32_t node, const std::shared_ptr<const RuntimeAnimation>& animation, const RuntimeAnimationSettings& settings );

	/** @brief Plays an animation on the RuntimeAnimation node with a name; see the overload taking a node index. */
	CARBON_MESH_EXPORT bool PlayRuntimeAnimation( std::string_view name, const std::shared_ptr<const RuntimeAnimation>& animation, const RuntimeAnimationSettings& settings );

	/** @brief Fades out the animations a RuntimeAnimation node plays over blendOutTime seconds, starting at the next
	* Update; 0 stops them at once. Each animation fades out from its current weight along the curve of the blend out
	* it was played with (see RuntimeAnimationSettings::blendOut). Animations that already fade out and reach 0 sooner
	* keep doing so; otherwise their fade restarts from their current weight.
	* @return false if the instance is invalid or there is no such node.
	*/
	CARBON_MESH_EXPORT bool StopRuntimeAnimation( uint32_t node, float blendOutTime );

	/** @brief Stops the animations of the RuntimeAnimation node with a name; see the overload taking a node index. */
	CARBON_MESH_EXPORT bool StopRuntimeAnimation( std::string_view name, float blendOutTime );

	/** @brief Fades out the animations a RuntimeAnimation node plays, starting at the next Update, each with the blend
	* out it was played with: the explicit RuntimeAnimationSettings::blendOut, or else that of the animation (see
	* RuntimeAnimation::GetBlendOut). Unlike the end of a non-looping animation, the blend time is not scaled to the
	* playback time, and looping animations use it too. Otherwise it works like the overload taking a blend time.
	* @return false if the instance is invalid or there is no such node.
	*/
	CARBON_MESH_EXPORT bool StopRuntimeAnimation( uint32_t node );

	/** @brief Stops the animations of the RuntimeAnimation node with a name with their own blend out; see the overload
	* taking a node index. */
	CARBON_MESH_EXPORT bool StopRuntimeAnimation( std::string_view name );

	/** @brief Returns true if a RuntimeAnimation node plays an animation, including animations that fade in or out
	* and an animation that PlayRuntimeAnimation asked it to play at the next Update. Once it returns false, the instance
	* holds no reference to the animations played on the node. */
	[[nodiscard]] CARBON_MESH_EXPORT bool IsRuntimeAnimationPlaying( uint32_t node ) const;

	/** @brief Returns true if the RuntimeAnimation node with a name plays an animation; see the overload taking a node
	* index. */
	[[nodiscard]] CARBON_MESH_EXPORT bool IsRuntimeAnimationPlaying( std::string_view name ) const;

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
	friend class AnimationNetworkDebugView;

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
	[[nodiscard]] float* GetCurveSlot( uint32_t slot );
	/** Bone transforms and scalar curve values of the output of an operation. */
	[[nodiscard]] const Transform* GetOutputTransforms( uint32_t opIndex ) const;
	[[nodiscard]] const float* GetOutputCurves( uint32_t opIndex ) const;
	[[nodiscard]] const Transform* GetSlotTransforms( uint32_t slot ) const;
	[[nodiscard]] const float* GetSlotCurves( uint32_t slot ) const;
	/** Weight array of an operation with bone weights, or nullptr. */
	[[nodiscard]] const float* GetBoneWeights( uint32_t opIndex ) const;
	void MarkInput( uint32_t inputOpIndex, float weight );
	void MarkOpInput( uint32_t opIndex, uint32_t input, float weight );
	void MarkSwitchInput( uint32_t opIndex, uint32_t input, float weight );
	void MarkLink( uint32_t link, float weight );
	void RecordEdgeWeights();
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
	void MarkRuntimeAnimationInputs( uint32_t opIndex, bool needed );

	bool SampleCycles( uint32_t opIndex );
	bool NeverCycles( uint32_t opIndex );
	bool BlendCycles( uint32_t opIndex );
	bool AdditiveBlendCycles( uint32_t opIndex );
	bool SelectionCycles( uint32_t opIndex );
	bool RandomSwitchCycles( uint32_t opIndex );
	bool StateMachineCycles( uint32_t opIndex );
	bool BlendSpaceCycles( uint32_t opIndex );
	bool RuntimeAnimationCycles( uint32_t opIndex );

	void ExecuteSample( uint32_t opIndex );
	void ExecuteRestPose( uint32_t opIndex );
	void ExecuteBlend( uint32_t opIndex );
	void ExecuteAdditiveBlend( uint32_t opIndex );
	void ExecuteSelection( uint32_t opIndex );
	void ExecuteStateMachine( uint32_t opIndex );
	void ExecuteBlendSpace( uint32_t opIndex );
	void ExecuteRuntimeAnimation( uint32_t opIndex );
	static void ApplyRuntimeSlot( detail::RuntimeSlot& slot, float weight, Transform* output, float* curves );
	[[nodiscard]] bool CoversPose( const detail::RuntimeSlot& slot ) const;
	void AddScalarCurves( detail::RuntimeSlot& slot );
	/** Weight of an operation with bone weights for the scalar curves added by runtime animations, 1 without. */
	[[nodiscard]] float GetExtraCurveWeight( uint32_t opIndex ) const;
	void ExecuteAdditiveBlendSpace( uint32_t opIndex );
	void ExecuteAdditiveBlendSpaceCurves( uint32_t opIndex, float alpha, float secondAlpha, float thirdAlpha );
	void UpdateStateMachines( float deltaTime );
	void HandleSignals();
	void SetSignalArguments( const detail::TriggeredSignal& signal );
	[[nodiscard]] bool IsSignalConditionSatisfied( const detail::TransitionInfo& transition );
	[[nodiscard]] bool IsTransitionSatisfied( uint32_t machineIndex, uint32_t transitionIndex );
	void EnterState( uint32_t machineIndex, uint32_t state, float duration, uint32_t transition );
	void SampleAnimation( uint32_t sampleIndex, Transform* output, float* curves );
	[[nodiscard]] detail::SampleEventState* GetEventState( uint32_t sampleIndex ) const;
	void BeginEventTracking();
	void CollectEvents();
	void CollectSampleEvents( uint32_t sampleIndex );
	void NumberMarkerCrossings( size_t firstEvent );
	[[nodiscard]] detail::EventSource GetSampleEventSource( uint32_t sampleIndex );
	[[nodiscard]] static detail::EventSource GetRuntimeEventSource( const detail::CompiledNetwork& compiled, detail::RuntimeSlot& slot );
	void WalkMarkers( const detail::EventSource& source, float start, float distance, bool closedStart, float fractionOffset, float fractionScale );
	void CollectCrossedMarkers( const detail::EventSource& source, const detail::MarkerWalk& walk );
	void CollectCrossedRanges( const detail::EventSource& source, const detail::MarkerWalk& walk );
	void JoinRanges( const detail::EventSource& source, float time, float fraction );
	void ReleaseRanges( const detail::EventSource& source, float fraction );
	void SetRangeHeld( const detail::EventSource& source, uint32_t rangeIndex, bool held, float fraction );
	[[nodiscard]] uint32_t& GetRangeCount( const detail::EventRecord& event );
	void ApplyRuntimeCommands();
	void StartRuntimeAnimation( uint32_t nodeIndex );
	static void StopRuntimeSlot( detail::RuntimeSlot& slot, float time, BlendCurve curve );
	void DropRuntimeSlot( detail::RuntimeNodeState& node, uint32_t slotIndex );
	void AdvanceRuntimeAnimations( float deltaTime );
	void CollectRuntimeEvents();
	void ReleaseRuntimeSlots();
	[[nodiscard]] static const detail::RuntimeAnimationData& GetRuntimeData( const RuntimeAnimation& animation );
	[[nodiscard]] detail::RuntimeNodeState* GetRuntimeNode( uint32_t node );
	[[nodiscard]] const detail::RuntimeNodeState* GetRuntimeNode( uint32_t node ) const;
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
	/** Number of scalar curves of the instance: the ones of the network, then m_extraCurveNames. */
	uint32_t m_scalarCurveCount = 0;
	/** Names and types of the scalar curves that runtime animations added, in the order they were added. */
	std::vector<std::string> m_extraCurveNames;
	std::vector<AnimationChannelTargetType> m_extraCurveTypes;
	/** Scalar curve values of each pose slot, m_scalarCurveCount each. */
	std::vector<float> m_curveSlots;
	/** Scalar curve values of the rest pose: m_scalarCurveCount zeros. */
	std::vector<float> m_restCurves;
	CurveEvaluationCache<float>* m_floatCurveCaches = nullptr;
	/** Event tracking state of each sample, or nullptr if the network has no markers. */
	detail::SampleEventState* m_sampleEvents = nullptr;
	/** For each range of the marker set of each sample (see detail::SampleInfo::firstRangeState), 1 if the sample is
	* inside the range. */
	uint8_t* m_rangeStates = nullptr;
	/** For each range of the network, the number of samples inside it. */
	uint32_t* m_rangeCounts = nullptr;
	/** For each parameter of a referenced network that signal actions set, 1 if an action set it in the current
	* update. */
	uint8_t* m_overrides = nullptr;
	/** Signals triggered since the last Update. */
	std::vector<detail::TriggeredSignal> m_pendingSignals;
	/** Signals handled by the last Update. */
	std::vector<detail::TriggeredSignal> m_signals;
	/** State of each RuntimeAnimation node of the network. */
	std::vector<detail::RuntimeNodeState> m_runtimeNodes;
	/** Number of samples and runtime animations inside each range of runtime animations that don't use the marker sets
	* of the network, by animation and range index. */
	std::vector<std::pair<std::pair<const detail::RuntimeAnimationData*, uint32_t>, uint32_t>> m_runtimeRangeCounts;
	/** Runtime animations dropped in the current update; they are released once their events are reported. */
	std::vector<std::shared_ptr<const RuntimeAnimation>> m_droppedRuntimeAnimations;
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
	/** Debugging data, recorded once GetDebugView was called; nullptr before. */
	std::unique_ptr<detail::DebugData> m_debug;
};

}
