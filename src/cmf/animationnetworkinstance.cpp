// Copyright © 2026 CCP ehf.

#include "cmf/animationnetworkinstance.h"

#include "animationinternal.h"
#include "animationnetworkcompiled.h"
#include "animationnetworkformat.h"
#include "posekernels.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <utility>

namespace cmf
{
namespace detail
{

/** Debugging data recorded by an instance once it was asked for a debug view. */
struct DebugData
{
	/** Weight of each debug link (see CompiledNetwork::debugLinks) in the pose decided by the last update, and 1 if
	* its operation was evaluated. */
	std::vector<float> linkWeights;
	std::vector<uint8_t> linkEvaluated;
	/** The same for each edge in CompiledNetwork::debugEdges: the sum over the links following it. */
	std::vector<float> edgeWeights;
	std::vector<uint8_t> edgeEvaluated;
	/** Transitions taken by each state machine since the recording started. */
	struct Machine
	{
		/** Index of the last transition in can::StateMachineNode::transitions, or NO_INDEX. */
		uint32_t lastTransition = can::NO_INDEX;
		uint32_t transitionCount = 0;
	};
	std::vector<Machine> machines;
	/** An update was recorded. */
	bool recorded = false;
};

enum class EventKind : uint8_t
{
	Marker,
	/** A sample entered a range; it begins if no other sample is inside it. */
	Enter,
	/** A sample left a range; it ends if no other sample is inside it. */
	Leave,
	RangeBegin,
	RangeEnd,
};

/** An event of an update: a marker or range, when it happened and, for markers, its weight. */
struct EventRecord
{
	/** When the event happened during the update: 0 at the start, 1 at the end. */
	float fraction = 0.f;
	/** Marker markers: sum of the weights of the samples that crossed it. */
	float weight = 0.f;
	/** Index in CompiledNetwork::markers or ranges, or in RuntimeAnimationData::markerInfos or rangeInfos of runtime. */
	uint32_t index = 0;
	/** The runtime animation with its own markers the event comes from, or nullptr for markers and ranges of the
	* network. */
	const RuntimeAnimationData* runtime = nullptr;
	/** Number of times the sample crossed the marker earlier in the update; crossings of different samples with the
	* same number are merged. */
	uint32_t occurrence = 0;
	EventKind kind = EventKind::Marker;
};

struct EventListener
{
	AnimationNetworkInstance::ListenerId id = 0;
	/** EventKind of the events the listener receives: Marker, RangeBegin or RangeEnd. */
	EventKind kind = EventKind::Marker;
	bool removed = false;
	AnimationNetworkInstance::MarkerListener onMarker;
	AnimationNetworkInstance::RangeListener onRange;
};

/** A move of a playhead whose crossed markers are collected. Looping animations move in unwrapped time, where cycle k
* covers [k * cycle, (k + 1) * cycle]; non-looping animations have a single cycle. */
struct MarkerWalk
{
	float start = 0.f;
	float end = 0.f;
	/** Signed distance from start to end. */
	float distance = 0.f;
	/** Duration of the looping animation, or 0 for non-looping animations. */
	float cycle = 0.f;
	/** The cycles that overlap the walked interval. */
	int firstCycle = 0;
	int lastCycle = 0;
	/** The cycle the walk starts in. */
	int startCycle = 0;
	bool forward = true;
	/** Markers and range boundaries at the start are crossed too. */
	bool closedStart = false;
	/** Events get the fraction fractionOffset + fractionScale * (part of the distance moved). */
	float fractionOffset = 0.f;
	float fractionScale = 1.f;

	[[nodiscard]] int GetCycleCount() const
	{
		return lastCycle - firstCycle + 1;
	}

	/** Returns the cycle visited in a step, in the walking direction. */
	[[nodiscard]] int GetCycle( int step ) const
	{
		return forward ? firstCycle + step : lastCycle - step;
	}

	/** Returns the unwrapped position of a time in a cycle. */
	[[nodiscard]] float GetPosition( float time, int k ) const
	{
		return time + static_cast<float>( k ) * cycle;
	}

	/** Returns true if the walk crosses a position of a cycle. A closed start crosses the start position only in its own
	* cycle: the end of the previous cycle is at the same position. */
	[[nodiscard]] bool Reaches( float position, int k ) const
	{
		if( position == start )
		{
			return closedStart && k == startCycle;
		}
		const bool afterStart = forward ? position > start : position < start;
		return afterStart && ( forward ? position <= end : position >= end );
	}

	/** Returns true if the walk moves past a position, which leaves a range ending there; stopping on it stays inside. */
	[[nodiscard]] bool PassesBeyond( float position ) const
	{
		return forward ? position >= start && position < end : position <= start && position > end;
	}

	[[nodiscard]] float GetFraction( float position ) const
	{
		return fractionOffset + ( distance == 0.f ? 0.f : fractionScale * std::abs( position - start ) / std::abs( distance ) );
	}
};

/** The markers and ranges of a playing animation, a sample or a runtime animation, and where it keeps its range
* states. */
struct EventSource
{
	/** Markers sorted by time and ranges of the animation. */
	const MarkerInfo* markers = nullptr;
	uint32_t markerCount = 0;
	const RangeInfo* ranges = nullptr;
	uint32_t rangeCount = 0;
	/** Index of the first marker and range in the arrays of the network, or of the runtime animation. */
	uint32_t firstMarker = 0;
	uint32_t firstRange = 0;
	/** The runtime animation with its own markers, or nullptr. */
	const RuntimeAnimationData* runtime = nullptr;
	/** For each range, 1 if the animation is inside it. */
	uint8_t* held = nullptr;
	float duration = 0.f;
	bool loop = false;
	/** Weight of the animation in the pose decided by the update. */
	float weight = 0.f;
};

/** A runtime animation is inside its ranges (see SampleEventState). */
constexpr uint8_t RUNTIME_EVENT_ACTIVE = 1;
/** A runtime animation started and hasn't moved since; the markers at its start fire when it becomes active. */
constexpr uint8_t RUNTIME_EVENT_START_PENDING = 2;

/** An animation played on a RuntimeAnimation node. */
struct RuntimeSlot
{
	/** The animation, or nullptr for a free slot. */
	std::shared_ptr<const RuntimeAnimation> animation;
	/** Local time in the animation. */
	float time = 0.f;
	float speed = 1.f;
	/** Blend times, scaled down to fit the playback time of non-looping animations. */
	float blendInTime = 0.f;
	float blendOutTime = 0.f;
	/** Blend out time the animation was played with, not scaled; StopRuntimeAnimation without a time fades out over
	* it. */
	float stopBlendOutTime = 0.f;
	AnimationNetworkInstance::BlendCurve blendInCurve = AnimationNetworkInstance::BlendCurve::Linear;
	AnimationNetworkInstance::BlendCurve blendOutCurve = AnimationNetworkInstance::BlendCurve::Linear;
	/** Time since the animation started to blend in. */
	float elapsed = 0.f;
	/** While stopping: the highest weight the animation can have. It falls from stopStartWeight to 0 along stopCurve,
	* while stopProgress rises from 0 to 1 by stopRate per second. */
	float stopWeight = 1.f;
	float stopStartWeight = 1.f;
	float stopProgress = 0.f;
	float stopRate = 0.f;
	AnimationNetworkInstance::BlendCurve stopCurve = AnimationNetworkInstance::BlendCurve::Linear;
	/** Weight over the pose input of the node, decided by the last update. */
	float weight = 0.f;
	/** Weight in the pose decided by the last update: weight, scaled by the weight of the node and by the animations
	* above it that cover the pose. */
	float poseWeight = 0.f;
	/** Distance the animation moved in the current update. */
	float travel = 0.f;
	/** Local time at the end of the last update whose events were collected. */
	float eventTime = 0.f;
	bool loop = false;
	/** The animation was in an update; it doesn't move in the first one. */
	bool started = false;
	bool stopping = false;
	/** A non-looping animation reached its end. */
	bool ended = false;
	/** RUNTIME_EVENT_* flags. */
	uint8_t eventFlags = 0;
	/** For each range of the animation, 1 if the animation is inside it. */
	std::vector<uint8_t> held;
	std::vector<CurveEvaluationCache<Vector3>> vectorCaches;
	std::vector<CurveEvaluationCache<Vector4>> quaternionCaches;
	std::vector<CurveEvaluationCache<float>> floatCurveCaches;
	/** Instance scalar curve index of each scalar curve the animation adds (RuntimeAnimationData::extraCurveKeys). */
	std::vector<uint32_t> extraCurveIndices;
	std::vector<CurveEvaluationCache<float>> extraFloatCurveCaches;
};

/** Maximum number of animations a RuntimeAnimation node plays at the same time: the current one and the one it fades
* out. */
constexpr uint32_t MAX_RUNTIME_SLOTS = 2;

/** State of a RuntimeAnimation node. */
struct RuntimeNodeState
{
	enum class Command : uint8_t
	{
		None,
		Play,
		Stop,
	};

	/** The animations played on the node, the oldest first; the first slotCount slots are used. */
	std::array<RuntimeSlot, MAX_RUNTIME_SLOTS> slots;
	uint32_t slotCount = 0;
	/** Play or Stop call to apply at the next update. */
	Command command = Command::None;
	std::shared_ptr<const RuntimeAnimation> pendingAnimation;
	AnimationNetworkInstance::RuntimeAnimationSettings pendingSettings;
	/** Blend out time of the pending Stop; when it isn't set, each animation fades out with its own blend out. */
	std::optional<float> pendingBlendOutTime;
};
}

namespace
{

constexpr uint8_t OP_NEEDED = 1;
constexpr uint8_t OP_CYCLED = 2;
constexpr uint32_t DEFAULT_SEED = 0x9e3779b9;
constexpr float HALF = 0.5f;
/** Poses of model space transforms an additive blend in a model space mode needs: the pose input and the output, then
* the base and additive inputs of an AdditiveBlend operation or the contributing animations of a blend space. */
constexpr size_t MODEL_SCRATCH_POSES = 2 + std::max<size_t>( 2, detail::MAX_BLEND_CONTRIBUTORS );
/** Scale converting the upper 24 bits of a random number to [0, 1). */
constexpr float RANDOM_SCALE = 1.f / 16777216.f;
constexpr uint32_t RANDOM_SHIFT = 8;
/** EaseInOut smoothing of blend space inputs: the smooth time of the spring, as a fraction of the smoothing time. A
* critically damped spring starting at rest peaks at distance * omega / e, so with 2 / e a move across the whole range
* peaks at the speed of Linear smoothing and shorter moves stay below it. */
constexpr float EASE_IN_OUT_TIME_FRACTION = 0.7357589f;
/** Coefficients of the polynomial approximating the exponential decay of a critically damped spring. */
constexpr float DAMPING_SQUARE = 0.48f;
constexpr float DAMPING_CUBE = 0.235f;
/** Coefficients of smoothstep, 3t² - 2t³, the EaseInOut blend curve of runtime animations. */
constexpr float SMOOTHSTEP_SQUARE = 3.f;
constexpr float SMOOTHSTEP_CUBE = 2.f;

/** Result of a smoothing step of a blend space input. */
struct SmoothResult
{
	float value = 0.f;
	float velocity = 0.f;
};

// Moves a value towards the target at a constant speed
SmoothResult SmoothLinear( float current, float target, float maxStep )
{
	const float difference = target - current;
	if( std::abs( difference ) <= maxStep )
	{
		return { target, 0.f };
	}
	return { current + std::copysign( maxStep, difference ), 0.f };
}

// Moves a value towards the target like a critically damped spring (Game Programming Gems 4, 1.10), limited to the
// maximum speed
SmoothResult SmoothEaseInOut( float current, float target, float velocity, float smoothTime, float maxSpeed, float deltaTime )
{
	const float omega = 2.f / smoothTime;
	const float k = omega * deltaTime;
	const float decay = 1.f / ( 1.f + k + DAMPING_SQUARE * k * k + DAMPING_CUBE * k * k * k );
	const float change = current - target;
	const float temp = ( velocity + omega * change ) * deltaTime;
	SmoothResult result = { target + ( change + temp ) * decay, ( velocity - omega * temp ) * decay };
	if( ( target - current ) * ( result.value - target ) > 0.f )
	{
		// Overshot the target
		return { target, 0.f };
	}
	const float step = result.value - current;
	const float maxStep = maxSpeed * deltaTime;
	if( std::abs( step ) > maxStep )
	{
		result = { current + std::copysign( maxStep, step ), std::copysign( maxSpeed, step ) };
	}
	return result;
}

// Moves the smoothed value of an axis of a blend space towards its input; the smoothing time is the time the value takes
// to cross the range. A smoothing time of 0 and values that can't be smoothed follow the input exactly.
void SmoothAxis( float& value, float& velocity, float target, can::BlendSmoothing smoothing, float time, float range, float deltaTime )
{
	if( !( time > 0.f ) || !std::isfinite( time ) || !( range > 0.f ) || !std::isfinite( range ) || !std::isfinite( value ) || !std::isfinite( target ) )
	{
		value = target;
		velocity = 0.f;
		return;
	}
	if( !( deltaTime > 0.f ) )
	{
		return;
	}
	const float speed = range / time;
	SmoothResult result = { value, velocity };
	// Every smoothing mode needs a case; there is deliberately no default case
	switch( smoothing )
	{
	case can::BlendSmoothing::Linear:
		result = SmoothLinear( value, target, speed * deltaTime );
		break;
	case can::BlendSmoothing::EaseInOut:
		result = SmoothEaseInOut( value, target, velocity, EASE_IN_OUT_TIME_FRACTION * time, speed, deltaTime );
		break;
	}
	value = result.value;
	velocity = result.velocity;
}

float Clamp01( float value )
{
	// Also maps NaN to 0
	return value > 0.f ? std::min( value, 1.f ) : 0.f;
}

// Maps the progress of a blend in [0, 1] to how far the weight has changed, in [0, 1]
float EvaluateBlendCurve( AnimationNetworkInstance::BlendCurve curve, float progress )
{
	const float t = Clamp01( progress );
	// Every curve needs a case; there is deliberately no default case. Undefined values blend like Linear.
	switch( curve )
	{
	case AnimationNetworkInstance::BlendCurve::Linear:
		return t;
	case AnimationNetworkInstance::BlendCurve::EaseInOut:
		return t * t * ( SMOOTHSTEP_SQUARE - SMOOTHSTEP_CUBE * t );
	}
	return t;
}

// Wraps or clamps a time to the animation duration
float ToLocalTime( float time, float duration, bool loop )
{
	if( duration <= 0.f )
	{
		return 0.f;
	}
	if( loop )
	{
		const float wrapped = std::fmod( time, duration );
		return wrapped < 0.f ? wrapped + duration : wrapped;
	}
	return std::clamp( time, 0.f, duration );
}

// Rank of a sync role when choosing the leader of a group: a higher rank wins
int GetSyncRank( can::SyncRole role )
{
	// Every role needs a case; there is deliberately no default case
	switch( role )
	{
	case can::SyncRole::Follower:
		return 0;
	case can::SyncRole::WeightedLeader:
		return 1;
	case can::SyncRole::Leader:
		return 2;
	}
	return 0;
}

/** Maximum number of animation cycles an update crosses markers in; more cycles are skipped. */
constexpr float MAX_EVENT_CYCLES = 64.f;

// Estimates the distance a playhead moved from its old to its new time; looping animations take the shorter way
float EstimateTravel( float from, float to, float duration, bool loop )
{
	float distance = to - from;
	if( loop )
	{
		if( distance > duration * HALF )
		{
			distance -= duration;
		}
		else if( distance < -duration * HALF )
		{
			distance += duration;
		}
	}
	return distance;
}
}

namespace detail
{
/** Implementation of AnimationNetworkInstance; the public methods have the same meaning as those of
* AnimationNetworkInstance. */
class AnimationNetworkInstanceImpl
{
public:
	using ListenerId = AnimationNetworkInstance::ListenerId;
	using MarkerListener = AnimationNetworkInstance::MarkerListener;
	using RangeListener = AnimationNetworkInstance::RangeListener;
	using BlendCurve = AnimationNetworkInstance::BlendCurve;
	using RuntimeAnimationSettings = AnimationNetworkInstance::RuntimeAnimationSettings;
	static constexpr uint32_t INVALID_PARAMETER = AnimationNetworkInstance::INVALID_PARAMETER;
	static constexpr uint32_t INVALID_SIGNAL = AnimationNetworkInstance::INVALID_SIGNAL;
	static constexpr uint32_t INVALID_RUNTIME_NODE = AnimationNetworkInstance::INVALID_RUNTIME_NODE;

	AnimationNetworkInstanceImpl( const AnimationNetwork& network, uint32_t seed );
	~AnimationNetworkInstanceImpl() = default;

	AnimationNetworkInstanceImpl( const AnimationNetworkInstanceImpl& ) = delete;
	AnimationNetworkInstanceImpl( AnimationNetworkInstanceImpl&& ) = delete;
	AnimationNetworkInstanceImpl& operator=( const AnimationNetworkInstanceImpl& ) = delete;
	AnimationNetworkInstanceImpl& operator=( AnimationNetworkInstanceImpl&& ) = delete;

	[[nodiscard]] bool IsValid() const;
	[[nodiscard]] uint32_t FindParameter( std::string_view name ) const;
	void SetParameter( uint32_t index, float value );
	[[nodiscard]] float GetParameter( uint32_t index ) const;
	[[nodiscard]] uint32_t FindSignal( std::string_view name ) const;
	void TriggerSignal( uint32_t index, float argument0, float argument1, float argument2 );
	void Update( float deltaTime );
	bool Evaluate();
	[[nodiscard]] float GetTime() const;
	[[nodiscard]] uint32_t GetBoneCount() const;
	[[nodiscard]] const Transform* GetLocalTransforms() const;
	void GetPose( SkeletonPose& pose ) const;
	[[nodiscard]] uint32_t GetScalarCurveCount() const;
	[[nodiscard]] std::string_view GetScalarCurveName( uint32_t index ) const;
	[[nodiscard]] AnimationChannelTargetType GetScalarCurveType( uint32_t index ) const;
	[[nodiscard]] const float* GetScalarCurveValues() const;
	ListenerId AddMarkerListener( MarkerListener listener );
	[[nodiscard]] uint32_t FindRuntimeAnimationNode( std::string_view name ) const;
	bool PlayRuntimeAnimation( uint32_t node, const std::shared_ptr<const RuntimeAnimation>& animation, const RuntimeAnimationSettings& settings );
	bool StopRuntimeAnimation( uint32_t node, float blendOutTime );
	bool StopRuntimeAnimation( uint32_t node );
	[[nodiscard]] bool IsRuntimeAnimationPlaying( uint32_t node ) const;
	bool RemoveMarkerListener( ListenerId id );
	ListenerId AddRangeBeginListener( RangeListener listener );
	bool RemoveRangeBeginListener( ListenerId id );
	ListenerId AddRangeEndListener( RangeListener listener );
	bool RemoveRangeEndListener( ListenerId id );
	void EndAllRanges();
	/** Starts recording the data returned by AnimationNetworkDebugView, if the instance is valid. */
	void RecordDebugData();

private:
	friend class cmf::AnimationNetworkDebugView;

	void EvaluateFloats();
	/** Functions implementing one pose operation type. */
	struct OperationHandlers
	{
		/** Marks the inputs the operation needs; called for all operations, needed or not, in reverse order. */
		void ( AnimationNetworkInstanceImpl::*markInputs )( uint32_t opIndex, bool needed ) = nullptr;
		/** Returns true if the output of a needed operation finishes an animation cycle in this update; called in
		* evaluation order. */
		bool ( AnimationNetworkInstanceImpl::*cycles )( uint32_t opIndex ) = nullptr;
		/** Computes the output of a needed operation. */
		void ( AnimationNetworkInstanceImpl::*execute )( uint32_t opIndex ) = nullptr;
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
	void ExecuteModelAdditiveBlendSpace( uint32_t opIndex, float alpha, float secondAlpha, float thirdAlpha );
	void ExecuteModelAdditiveBlend( uint32_t opIndex, float alpha );
	[[nodiscard]] detail::ModelAdditiveApplier GetModelAdditiveApplier( uint32_t opIndex, float alpha );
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
	/** Model space transforms of the additive blends in the model space modes, MODEL_SCRATCH_POSES poses of boneCount
	* transforms, or empty if the network has no such blends. */
	std::vector<Transform> m_modelScratch;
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

detail::AnimationNetworkInstanceImpl::AnimationNetworkInstanceImpl( const AnimationNetwork& network, uint32_t seed ) :
	m_network( &network ),
	m_random( seed == 0 ? DEFAULT_SEED : seed )
{
	if( !network.IsReady() )
	{
		return;
	}
	m_compiled = detail::NetworkAccess::GetCompiled( network );
	m_loadId = detail::NetworkAccess::GetLoadId( network );
	const auto& compiled = *m_compiled;
	const auto& layout = compiled.instanceLayout;

	m_block.reset( new std::byte[layout.size] ); // NOLINT(cppcoreguidelines-owning-memory): raw memory block owned by the unique_ptr
	auto* block = m_block.get();
	m_parameters = detail::ConstructArray<float>( block, layout.parameters, compiled.parameterCount );
	m_floats = detail::ConstructArray<float>( block, layout.floatSlots, compiled.floatSlotCount );
	m_playheads = detail::ConstructArray<detail::Playhead>( block, layout.playheads, compiled.sampleCount );
	m_vectorCaches = detail::ConstructArray<CurveEvaluationCache<Vector3>>( block, layout.vectorCaches, compiled.vectorCurveCount );
	m_quaternionCaches = detail::ConstructArray<CurveEvaluationCache<Vector4>>( block, layout.quaternionCaches, compiled.quaternionCurveCount );
	m_floatCurveCaches = detail::ConstructArray<CurveEvaluationCache<float>>( block, layout.floatCurveCaches, compiled.floatCurveCount );
	m_randomStates = detail::ConstructArray<detail::RandomSwitchState>( block, layout.randomStates, compiled.randomSwitchCount );
	m_stateMachineStates = detail::ConstructArray<detail::StateMachineState>( block, layout.stateMachineStates, compiled.stateMachineCount );
	m_stateMachineLayers = detail::ConstructArray<detail::StateMachineLayer>( block, layout.stateMachineLayers, static_cast<size_t>( compiled.stateMachineCount ) * detail::MAX_STATE_MACHINE_LAYERS );
	m_blendSpaceStates = detail::ConstructArray<detail::BlendSpaceState>( block, layout.blendSpaceStates, compiled.blendSpaceCount );
	m_opOutputs = detail::ConstructArray<uint32_t>( block, layout.opOutputs, compiled.poseOpCount );
	m_opFlags = detail::ConstructArray<uint8_t>( block, layout.opFlags, compiled.poseOpCount );
	m_opSelections = detail::ConstructArray<uint32_t>( block, layout.opSelections, compiled.poseOpCount );
	m_opWeights = detail::ConstructArray<float>( block, layout.opWeights, compiled.poseOpCount );
	m_syncGroups = detail::ConstructArray<detail::SyncGroupState>( block, layout.syncGroups, compiled.syncGroupCount );
	m_poseSlots = detail::ConstructArray<Transform>( block, layout.poseSlots, static_cast<size_t>( compiled.poseSlotCount ) * compiled.boneCount );
	m_scalarCurveCount = compiled.scalarCurveCount;
	m_curveSlots.assign( static_cast<size_t>( compiled.poseSlotCount ) * m_scalarCurveCount, 0.f );
	m_restCurves.assign( m_scalarCurveCount, 0.f );
	m_modelScratch.assign( compiled.modelSpaceAdditive ? MODEL_SCRATCH_POSES * compiled.boneCount : 0, Transform{} );
	m_overrides = detail::ConstructArray<uint8_t>( block, layout.overrides, compiled.overrideCount );
	m_arena = compiled.arenaSize > 0 ? block + layout.arena : nullptr;
	if( compiled.markerSetCount > 0 )
	{
		m_sampleEvents = detail::ConstructArray<detail::SampleEventState>( block, layout.sampleEventStates, compiled.sampleCount );
		m_rangeStates = detail::ConstructArray<uint8_t>( block, layout.rangeStates, compiled.rangeStateCount );
		m_rangeCounts = detail::ConstructArray<uint32_t>( block, layout.rangeCounts, compiled.rangeCount );
		// Playheads start at 0, so the first update crosses the markers at the start
		for( uint32_t i = 0; i < compiled.sampleCount; ++i )
		{
			m_sampleEvents[i].flags = detail::EVENT_RESTART_PENDING;
		}
	}

	for( uint32_t i = 0; i < compiled.parameterCount; ++i )
	{
		m_parameters[i] = compiled.parameters[i].defaultValue;
		m_floats[i] = m_parameters[i];
	}
	std::copy( compiled.constants, compiled.constants + compiled.constantCount, m_floats + compiled.parameterCount );
	for( uint32_t i = 0; i < compiled.randomSwitchCount; ++i )
	{
		Reroll( i );
	}
	m_runtimeNodes.resize( compiled.runtimeNodeCount );
}

bool detail::AnimationNetworkInstanceImpl::IsValid() const
{
	return m_compiled && detail::NetworkAccess::GetLoadId( *m_network ) == m_loadId;
}

uint32_t detail::AnimationNetworkInstanceImpl::FindParameter( std::string_view name ) const
{
	if( !m_compiled )
	{
		return INVALID_PARAMETER;
	}
	for( uint32_t i = 0; i < m_compiled->parameterCount; ++i )
	{
		if( ToStdStringView( m_compiled->parameters[i].name ) == name )
		{
			return i;
		}
	}
	return INVALID_PARAMETER;
}

void detail::AnimationNetworkInstanceImpl::SetParameter( uint32_t index, float value )
{
	if( !m_compiled || index >= m_compiled->parameterCount )
	{
		return;
	}
	const auto& parameter = m_compiled->parameters[index];
	m_parameters[index] = std::clamp( value, parameter.minValue, parameter.maxValue );
}

float detail::AnimationNetworkInstanceImpl::GetParameter( uint32_t index ) const
{
	if( !m_compiled || index >= m_compiled->parameterCount )
	{
		return 0.f;
	}
	return m_parameters[index];
}

uint32_t detail::AnimationNetworkInstanceImpl::FindSignal( std::string_view name ) const
{
	if( !m_compiled )
	{
		return INVALID_SIGNAL;
	}
	const auto& signals = m_compiled->signals;
	const auto it = std::find_if( signals.begin(), signals.end(), [name]( const detail::SignalInfo& signal ) { return signal.name == name; } );
	return it == signals.end() ? INVALID_SIGNAL : static_cast<uint32_t>( it - signals.begin() );
}

void detail::AnimationNetworkInstanceImpl::TriggerSignal( uint32_t index, float argument0, float argument1, float argument2 )
{
	if( !IsValid() || index >= m_compiled->signals.size() )
	{
		return;
	}
	m_pendingSignals.push_back( { index, { argument0, argument1, argument2 } } );
}

// Executes the actions of the signals triggered since the last update in the order they were triggered
void detail::AnimationNetworkInstanceImpl::HandleSignals()
{
	const auto& compiled = *m_compiled;
	m_signals.swap( m_pendingSignals );
	m_pendingSignals.clear();
	std::fill( m_overrides, m_overrides + compiled.overrideCount, uint8_t{ 0 } );
	std::array<void*, 1> externData = { m_floats };
	for( const auto& triggered : m_signals )
	{
		const auto& signal = compiled.signals[triggered.signal];
		if( signal.actionCount == 0 )
		{
			continue;
		}
		SetSignalArguments( triggered );
		for( uint32_t a = signal.firstAction; a < signal.firstAction + signal.actionCount; ++a )
		{
			const auto& action = compiled.signalActions[a];
			const auto value = std::clamp( compiled.programs[action.program].Eval( externData.data(), m_arena ), action.minValue, action.maxValue );
			m_floats[action.slot] = value;
			if( action.parameter != can::NO_INDEX )
			{
				m_parameters[action.parameter] = value;
			}
			if( action.override != can::NO_INDEX )
			{
				m_overrides[action.override] = 1;
			}
		}
	}
}

void detail::AnimationNetworkInstanceImpl::SetSignalArguments( const detail::TriggeredSignal& signal )
{
	std::copy( signal.arguments.begin(), signal.arguments.end(), m_floats + m_compiled->signalArgumentSlot );
}

// A Signal condition is satisfied if its signal was handled by the current update and the guard, if any, is not zero for
// one of the times it was triggered
bool detail::AnimationNetworkInstanceImpl::IsSignalConditionSatisfied( const detail::TransitionInfo& transition )
{
	std::array<void*, 1> externData = { m_floats };
	for( const auto& triggered : m_signals )
	{
		if( triggered.signal != transition.signal )
		{
			continue;
		}
		if( transition.program == can::NO_INDEX )
		{
			return true;
		}
		SetSignalArguments( triggered );
		if( m_compiled->programs[transition.program].Eval( externData.data(), m_arena ) != 0.f )
		{
			return true;
		}
	}
	return false;
}

void detail::AnimationNetworkInstanceImpl::Update( float deltaTime )
{
	if( !IsValid() )
	{
		return;
	}
	if( m_dispatching )
	{
		// Listeners must not update the instance that calls them
		return;
	}
	m_time += deltaTime;
	m_collectedEvents.clear();
	BeginEventTracking();
	ApplyRuntimeCommands();
	// Parameters occupy the first float slots
	std::copy( m_parameters, m_parameters + m_compiled->parameterCount, m_floats );
	m_floats[m_compiled->networkTimeSlot] = m_time;
	HandleSignals();
	EvaluateFloats();
	AdvancePlayheads( deltaTime );
	AdvanceRuntimeAnimations( deltaTime );
	UpdateBlendSpaces( deltaTime );
	UpdateStateMachines( deltaTime );
	// Expressions may read the state times that just advanced
	EvaluateFloats();
	MarkNeededOperations();
	SynchronizeGroups();
	PropagateCycles();
	m_updated = true;
	CollectEvents();
	ApplyEvents();
	DispatchEvents();
	ReleaseRuntimeSlots();
}

void detail::AnimationNetworkInstanceImpl::AdvancePlayheads( float deltaTime )
{
	for( uint32_t i = 0; i < m_compiled->sampleCount; ++i )
	{
		const auto& sample = m_compiled->samples[i];
		auto& playhead = m_playheads[i];
		playhead.cycled = false;
		playhead.wasEnded = playhead.ended;
		// The playheads of Blend1D animations are advanced by UpdateBlendSpaces
		if( sample.timeConnected || sample.blendSpace != can::NO_INDEX )
		{
			continue;
		}
		AdvancePlayhead( i, deltaTime * m_floats[sample.speedSlot], m_floats[sample.loopSlot] != 0.f );
	}
}

void detail::AnimationNetworkInstanceImpl::AdvancePlayhead( uint32_t sampleIndex, float timeDelta, bool loop )
{
	const auto& sample = m_compiled->samples[sampleIndex];
	auto& playhead = m_playheads[sampleIndex];
	if( sample.duration <= 0.f )
	{
		return;
	}
	if( auto* events = GetEventState( sampleIndex ) )
	{
		// The time of non-looping animations is clamped below
		events->travel += loop ? timeDelta : std::clamp( playhead.time + timeDelta, 0.f, sample.duration ) - playhead.time;
	}
	const float time = playhead.time + timeDelta;
	if( loop )
	{
		playhead.cycled = time >= sample.duration || time < 0.f;
		playhead.ended = false;
		playhead.time = ToLocalTime( time, sample.duration, true );
	}
	else
	{
		const bool ended = time >= sample.duration;
		playhead.cycled = ended && !playhead.ended;
		playhead.ended = ended;
		playhead.time = ToLocalTime( time, sample.duration, false );
	}
}

// Smooths the inputs of the blend spaces, finds the animations that contribute to the pose and advances their
// playheads
void detail::AnimationNetworkInstanceImpl::UpdateBlendSpaces( float deltaTime )
{
	const auto& compiled = *m_compiled;
	for( uint32_t b = 0; b < compiled.blendSpaceCount; ++b )
	{
		const auto& info = compiled.blendSpaces[b];
		const auto& state = m_blendSpaceStates[b];
		SmoothBlendSpaceInput( b, deltaTime );
		UpdateBlendSpaceWeights( b );
		float speed = m_floats[info.speedSlot];
		if( info.extrapolateSpeed )
		{
			// Each axis scales the speed; the factors multiply
			speed *= detail::GetBlend1DSpeedScale( state.x, info.minX, info.maxX );
			if( info.dimensions == 2 )
			{
				speed *= detail::GetBlend1DSpeedScale( state.y, info.minY, info.maxY );
			}
		}
		const bool loop = m_floats[info.loopSlot] != 0.f;
		if( info.synchronized )
		{
			AdvanceSynchronizedBlendSpace( b, deltaTime * speed, loop );
			continue;
		}
		for( uint32_t e = 0; e < info.entryCount; ++e )
		{
			const auto sample = compiled.blendSpaceEntries[info.firstEntry + e].sample;
			if( sample != can::NO_INDEX )
			{
				AdvancePlayhead( sample, deltaTime * speed, loop );
			}
		}
	}
}

// Moves the smoothed values of a blend space towards its inputs, each axis on its own. Inactive nodes take the input
// values directly, so that a node starts from the current values when it becomes active.
void detail::AnimationNetworkInstanceImpl::SmoothBlendSpaceInput( uint32_t blendIndex, float deltaTime )
{
	const auto& info = m_compiled->blendSpaces[blendIndex];
	auto& state = m_blendSpaceStates[blendIndex];
	state.targetX = m_floats[info.xSlot];
	state.targetY = info.dimensions == 2 ? m_floats[info.ySlot] : 0.f;
	if( !state.active )
	{
		state.x = state.targetX;
		state.y = state.targetY;
		state.velocityX = 0.f;
		state.velocityY = 0.f;
		return;
	}
	SmoothAxis( state.x, state.velocityX, state.targetX, info.smoothingX, info.smoothingTimeX, info.maxX - info.minX, deltaTime );
	SmoothAxis( state.y, state.velocityY, state.targetY, info.smoothingY, info.smoothingTimeY, info.maxY - info.minY, deltaTime );
}

void detail::AnimationNetworkInstanceImpl::UpdateBlendSpaceWeights( uint32_t blendIndex )
{
	const auto& compiled = *m_compiled;
	const auto& info = compiled.blendSpaces[blendIndex];
	auto& state = m_blendSpaceStates[blendIndex];
	if( info.dimensions == 2 )
	{
		const auto point = detail::ScaleBlend2DPoint( state.x, state.y, info.minX, info.maxX, info.minY, info.maxY );
		state.contributors = detail::FindBlend2DContributors( compiled.blend2DLayouts[info.layout], point );
		return;
	}
	const auto segment = detail::FindBlend1DSegment( compiled.blendSpacePositions + info.firstEntry, info.entryCount, state.x );
	auto& contributors = state.contributors;
	contributors = {};
	contributors.Add( segment.lower, 1.f - segment.alpha );
	contributors.Add( segment.lower + 1, segment.alpha );
}

// Advances the shared phase of a synchronized blend space. The cycle length is the duration of the contributing
// animations, weighted by their contribution; all animations play at the same phase.
void detail::AnimationNetworkInstanceImpl::AdvanceSynchronizedBlendSpace( uint32_t blendIndex, float timeDelta, bool loop )
{
	const auto& compiled = *m_compiled;
	const auto& info = compiled.blendSpaces[blendIndex];
	auto& state = m_blendSpaceStates[blendIndex];
	const auto* entries = compiled.blendSpaceEntries + info.firstEntry;
	float weightSum = 0.f;
	float durationSum = 0.f;
	for( const auto& contributor : state.contributors )
	{
		// Missing animations have no duration and don't change the cycle length
		const float duration = entries[contributor.entry].duration;
		if( duration > 0.f )
		{
			weightSum += contributor.weight;
			durationSum += contributor.weight * duration;
		}
	}
	const bool wasEnded = state.ended;
	state.cycled = false;
	const float oldPhase = state.phase;
	// Unwrapped change of the phase of looping animations
	float phaseTravel = 0.f;
	if( durationSum > 0.f )
	{
		phaseTravel = timeDelta * weightSum / durationSum;
		const float phase = state.phase + phaseTravel;
		if( loop )
		{
			state.cycled = phase >= 1.f || phase < 0.f;
			state.ended = false;
			state.phase = phase - std::floor( phase );
		}
		else
		{
			state.ended = phase >= 1.f;
			state.cycled = state.ended && !wasEnded;
			state.phase = std::clamp( phase, 0.f, 1.f );
		}
	}
	for( uint32_t e = 0; e < info.entryCount; ++e )
	{
		const auto& entry = entries[e];
		if( entry.sample == can::NO_INDEX )
		{
			continue;
		}
		auto& playhead = m_playheads[entry.sample];
		playhead.time = state.phase * entry.duration;
		playhead.cycled = state.cycled;
		playhead.ended = state.ended;
		if( auto* events = GetEventState( entry.sample ) )
		{
			events->travel += ( loop ? phaseTravel : state.phase - oldPhase ) * entry.duration;
		}
	}
}

// Restarts a blend space: its smoothed values take the input values and a synchronized node starts at phase 0
void detail::AnimationNetworkInstanceImpl::ResetBlendSpace( uint32_t blendIndex )
{
	const auto& info = m_compiled->blendSpaces[blendIndex];
	auto& state = m_blendSpaceStates[blendIndex];
	state = {};
	state.x = m_floats[info.xSlot];
	state.y = info.dimensions == 2 ? m_floats[info.ySlot] : 0.f;
	state.targetX = state.x;
	state.targetY = state.y;
	UpdateBlendSpaceWeights( blendIndex );
}

void detail::AnimationNetworkInstanceImpl::UpdateStateMachines( float deltaTime )
{
	for( uint32_t m = 0; m < m_compiled->stateMachineCount; ++m )
	{
		auto& state = m_stateMachineStates[m];
		if( !state.active )
		{
			continue;
		}
		state.stateTime += deltaTime;
		m_floats[m_compiled->stateMachines[m].stateTimeSlot] = state.stateTime;
		auto* layers = m_stateMachineLayers + static_cast<size_t>( m ) * detail::MAX_STATE_MACHINE_LAYERS;
		// The bottom layer is fully visible; the layers above it fade in
		for( uint32_t i = 1; i < state.layerCount; ++i )
		{
			auto& layer = layers[i];
			layer.progress = layer.duration > 0.f ? std::min( layer.progress + deltaTime / layer.duration, 1.f ) : 1.f;
		}
	}
}

bool detail::AnimationNetworkInstanceImpl::Evaluate()
{
	if( !IsValid() || !m_updated )
	{
		return false;
	}
	ExecuteOperations();
	m_output = m_opOutputs[m_compiled->poseOpCount - 1];
	return true;
}

float detail::AnimationNetworkInstanceImpl::GetTime() const
{
	return m_time;
}

uint32_t detail::AnimationNetworkInstanceImpl::GetBoneCount() const
{
	return m_compiled ? m_compiled->boneCount : 0;
}

const Transform* detail::AnimationNetworkInstanceImpl::GetLocalTransforms() const
{
	if( m_output == can::NO_INDEX || m_compiled->boneCount == 0 )
	{
		return nullptr;
	}
	return GetSlotTransforms( m_output );
}

void detail::AnimationNetworkInstanceImpl::GetPose( SkeletonPose& pose ) const
{
	if( m_output == can::NO_INDEX )
	{
		return;
	}
	pose.skeleton = m_compiled->skeleton;
	const auto* transforms = GetLocalTransforms();
	if( transforms == nullptr )
	{
		pose.boneTransforms.clear();
		return;
	}
	pose.boneTransforms.assign( transforms, transforms + m_compiled->boneCount );
}

uint32_t detail::AnimationNetworkInstanceImpl::GetScalarCurveCount() const
{
	return IsValid() ? m_scalarCurveCount : 0;
}

std::string_view detail::AnimationNetworkInstanceImpl::GetScalarCurveName( uint32_t index ) const
{
	if( !IsValid() || index >= m_scalarCurveCount )
	{
		return {};
	}
	const auto networkCount = m_compiled->scalarCurveCount;
	return index < networkCount ? std::string_view( m_compiled->scalarCurveKeys[index].name ) : std::string_view( m_extraCurveNames[index - networkCount] );
}

AnimationChannelTargetType detail::AnimationNetworkInstanceImpl::GetScalarCurveType( uint32_t index ) const
{
	if( !IsValid() || index >= m_scalarCurveCount )
	{
		return AnimationChannelTargetType::Other;
	}
	const auto networkCount = m_compiled->scalarCurveCount;
	return index < networkCount ? m_compiled->scalarCurveKeys[index].type : m_extraCurveTypes[index - networkCount];
}

const float* detail::AnimationNetworkInstanceImpl::GetScalarCurveValues() const
{
	if( m_output == can::NO_INDEX || m_scalarCurveCount == 0 )
	{
		return nullptr;
	}
	return GetSlotCurves( m_output );
}

void detail::AnimationNetworkInstanceImpl::EvaluateFloats()
{
	const auto& compiled = *m_compiled;
	std::array<void*, 1> externData = { m_floats };
	for( uint32_t i = 0; i < compiled.floatOpCount; ++i )
	{
		const auto& op = compiled.floatOps[i];
		if( op.program != can::NO_INDEX )
		{
			m_floats[op.outputSlot] = compiled.programs[op.program].Eval( externData.data(), m_arena );
		}
		else if( m_overrides[op.override] == 0 )
		{
			// Copy of the input of a parameter of a referenced network, unless a signal action set it in this update
			m_floats[op.outputSlot] = m_floats[op.source];
		}
	}
}

detail::AnimationNetworkInstanceImpl::OperationHandlers detail::AnimationNetworkInstanceImpl::GetOperationHandlers( detail::PoseOpType type )
{
	using Instance = detail::AnimationNetworkInstanceImpl;
	// Every operation type needs a case; there is deliberately no default case
	switch( type )
	{
	case detail::PoseOpType::Sample:
		return { &Instance::MarkNoInputs, &Instance::SampleCycles, &Instance::ExecuteSample };
	case detail::PoseOpType::RestPose:
		return { &Instance::MarkNoInputs, &Instance::NeverCycles, &Instance::ExecuteRestPose };
	case detail::PoseOpType::Blend:
		return { &Instance::MarkBlendInputs, &Instance::BlendCycles, &Instance::ExecuteBlend };
	case detail::PoseOpType::AdditiveBlend:
		return { &Instance::MarkAdditiveBlendInputs, &Instance::AdditiveBlendCycles, &Instance::ExecuteAdditiveBlend };
	case detail::PoseOpType::Switch:
		return { &Instance::MarkSwitchInputs, &Instance::SelectionCycles, &Instance::ExecuteSelection };
	case detail::PoseOpType::RandomSwitch:
		return { &Instance::MarkRandomSwitchInputs, &Instance::RandomSwitchCycles, &Instance::ExecuteSelection };
	case detail::PoseOpType::StateMachine:
		return { &Instance::MarkStateMachineInputs, &Instance::StateMachineCycles, &Instance::ExecuteStateMachine };
	case detail::PoseOpType::BlendSpace:
		return { &Instance::MarkBlendSpaceInputs, &Instance::BlendSpaceCycles, &Instance::ExecuteBlendSpace };
	case detail::PoseOpType::RuntimeAnimation:
		return { &Instance::MarkRuntimeAnimationInputs, &Instance::RuntimeAnimationCycles, &Instance::ExecuteRuntimeAnimation };
	case detail::PoseOpType::Count:
		break;
	}
	return {};
}

const detail::AnimationNetworkInstanceImpl::OperationHandlers& detail::AnimationNetworkInstanceImpl::GetHandlers( detail::PoseOpType type )
{
	static const auto handlers = [] {
		std::array<OperationHandlers, static_cast<size_t>( detail::PoseOpType::Count )> result;
		for( size_t i = 0; i < result.size(); ++i )
		{
			result[i] = GetOperationHandlers( static_cast<detail::PoseOpType>( i ) ); // NOLINT(cppcoreguidelines-pro-bounds-constant-array-index): i is below the array size
		}
		return result;
	}();
	return handlers[static_cast<size_t>( type )]; // NOLINT(cppcoreguidelines-pro-bounds-constant-array-index): operation types of compiled networks are valid
}

// Walks the operations from the output back to the inputs and marks the ones that contribute to the result
void detail::AnimationNetworkInstanceImpl::MarkNeededOperations()
{
	const auto& compiled = *m_compiled;
	std::fill( m_opFlags, m_opFlags + compiled.poseOpCount, static_cast<uint8_t>( 0 ) );
	std::fill( m_opWeights, m_opWeights + compiled.poseOpCount, 0.f );
	m_opFlags[compiled.poseOpCount - 1] = OP_NEEDED;
	m_opWeights[compiled.poseOpCount - 1] = 1.f;
	if( m_debug != nullptr )
	{
		std::fill( m_debug->linkWeights.begin(), m_debug->linkWeights.end(), 0.f );
		std::fill( m_debug->linkEvaluated.begin(), m_debug->linkEvaluated.end(), static_cast<uint8_t>( 0 ) );
		MarkLink( compiled.debugOutputLink, 1.f );
	}
	for( uint32_t i = compiled.poseOpCount; i-- > 0; )
	{
		const bool needed = ( m_opFlags[i] & OP_NEEDED ) != 0;
		( this->*GetHandlers( compiled.poseOps[i].type ).markInputs )( i, needed );
	}
	if( m_debug != nullptr )
	{
		RecordEdgeWeights();
	}
}

// Adds the weights of the debug links to the edges they follow
void detail::AnimationNetworkInstanceImpl::RecordEdgeWeights()
{
	const auto& compiled = *m_compiled;
	auto& debug = *m_debug;
	std::fill( debug.edgeWeights.begin(), debug.edgeWeights.end(), 0.f );
	std::fill( debug.edgeEvaluated.begin(), debug.edgeEvaluated.end(), static_cast<uint8_t>( 0 ) );
	for( size_t l = 0; l < compiled.debugLinks.size(); ++l )
	{
		if( debug.linkEvaluated[l] == 0 )
		{
			continue;
		}
		const auto& link = compiled.debugLinks[l];
		for( uint32_t e = link.firstEdge; e < link.firstEdge + link.edgeCount; ++e )
		{
			const auto edge = compiled.debugLinkEdges[e];
			debug.edgeWeights[edge] += debug.linkWeights[l];
			debug.edgeEvaluated[edge] = 1;
		}
	}
	debug.recorded = true;
}

// Finds the needed operations whose output finishes an animation cycle in this update, in evaluation order so that
// the signal flows from the samples to the operations that use them
void detail::AnimationNetworkInstanceImpl::PropagateCycles()
{
	const auto& compiled = *m_compiled;
	for( uint32_t i = 0; i < compiled.poseOpCount; ++i )
	{
		if( ( m_opFlags[i] & OP_NEEDED ) != 0 && ( this->*GetHandlers( compiled.poseOps[i].type ).cycles )( i ) )
		{
			m_opFlags[i] |= OP_CYCLED;
		}
	}
}

void detail::AnimationNetworkInstanceImpl::ExecuteOperations()
{
	const auto& compiled = *m_compiled;
	for( uint32_t i = 0; i < compiled.poseOpCount; ++i )
	{
		if( ( m_opFlags[i] & OP_NEEDED ) != 0 )
		{
			( this->*GetHandlers( compiled.poseOps[i].type ).execute )( i );
		}
	}
}

// Marks an input as needed and adds the weight of its contribution to the pose
void detail::AnimationNetworkInstanceImpl::MarkInput( uint32_t inputOpIndex, float weight )
{
	m_opFlags[inputOpIndex] |= OP_NEEDED;
	m_opWeights[inputOpIndex] += weight;
}

// Marks a fixed pose input of an operation (see detail::PoseOp::inputs) and records its debug link
void detail::AnimationNetworkInstanceImpl::MarkOpInput( uint32_t opIndex, uint32_t input, float weight )
{
	MarkInput( *( m_compiled->poseOps[opIndex].inputs.data() + input ), weight );
	if( m_debug != nullptr )
	{
		MarkLink( m_compiled->debugOpInputLinks[static_cast<size_t>( opIndex ) * detail::POSE_OP_INPUT_COUNT + input], weight );
	}
}

// Marks an input of an operation in CompiledNetwork::switchInputs and records its debug link
void detail::AnimationNetworkInstanceImpl::MarkSwitchInput( uint32_t opIndex, uint32_t input, float weight )
{
	const auto index = m_compiled->poseOps[opIndex].firstInput + input;
	MarkInput( m_compiled->switchInputs[index], weight );
	if( m_debug != nullptr )
	{
		MarkLink( m_compiled->debugSwitchInputLinks[index], weight );
	}
}

void detail::AnimationNetworkInstanceImpl::MarkLink( uint32_t link, float weight )
{
	if( link != can::NO_INDEX )
	{
		m_debug->linkWeights[link] += weight;
		m_debug->linkEvaluated[link] = 1;
	}
}

void detail::AnimationNetworkInstanceImpl::MarkNoInputs( uint32_t /*opIndex*/, bool /*needed*/ )
{
}

void detail::AnimationNetworkInstanceImpl::MarkBlendInputs( uint32_t opIndex, bool needed )
{
	const auto& op = m_compiled->poseOps[opIndex];
	if( !needed )
	{
		return;
	}
	const float alpha = Clamp01( m_floats[op.floatSlot] );
	// Bone weights don't change the weights of the inputs, only which bones they affect
	const float weight = m_opWeights[opIndex];
	if( alpha < 1.f || op.boneWeights != can::NO_INDEX )
	{
		MarkOpInput( opIndex, 0, weight * ( 1.f - alpha ) );
	}
	if( alpha > 0.f )
	{
		MarkOpInput( opIndex, 1, weight * alpha );
	}
}

void detail::AnimationNetworkInstanceImpl::MarkAdditiveBlendInputs( uint32_t opIndex, bool needed )
{
	const auto& op = m_compiled->poseOps[opIndex];
	if( !needed )
	{
		return;
	}
	const float weight = m_opWeights[opIndex];
	const float alpha = Clamp01( m_floats[op.floatSlot] );
	MarkOpInput( opIndex, 0, weight );
	if( alpha > 0.f )
	{
		// The base pose is subtracted, it doesn't contribute
		MarkOpInput( opIndex, 1, 0.f );
		MarkOpInput( opIndex, 2, weight * alpha );
	}
}

void detail::AnimationNetworkInstanceImpl::MarkSwitchInputs( uint32_t opIndex, bool needed )
{
	if( needed )
	{
		m_opSelections[opIndex] = GetSwitchSelection( opIndex );
		MarkSwitchInput( opIndex, m_opSelections[opIndex], m_opWeights[opIndex] );
	}
}

void detail::AnimationNetworkInstanceImpl::MarkRandomSwitchInputs( uint32_t opIndex, bool needed )
{
	const auto& op = m_compiled->poseOps[opIndex];
	auto& state = m_randomStates[op.data];
	if( needed && !state.active && m_compiled->randomSwitches[op.data].rerollOnActivate )
	{
		Reroll( op.data );
	}
	state.active = needed;
	if( needed )
	{
		// A reroll in PropagateCycles changes the selection for the next update, not the evaluated one
		m_opSelections[opIndex] = state.selected;
		MarkSwitchInput( opIndex, state.selected, m_opWeights[opIndex] );
	}
}

// Takes the state machine transitions and marks the states that contribute to its pose. Operations are marked in
// reverse order, so a state machine decides before the state machines nested in its states.
void detail::AnimationNetworkInstanceImpl::MarkStateMachineInputs( uint32_t opIndex, bool needed )
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	const auto machineIndex = op.data;
	const auto& machine = compiled.stateMachines[machineIndex];
	auto& state = m_stateMachineStates[machineIndex];
	if( !needed )
	{
		state.active = false;
		return;
	}
	auto* layers = m_stateMachineLayers + static_cast<size_t>( machineIndex ) * detail::MAX_STATE_MACHINE_LAYERS;
	if( !state.active && ( !state.started || !machine.resumeOnActivate ) )
	{
		state.started = true;
		state.layerCount = 0;
		EnterState( machineIndex, machine.startState, 0.f, can::NO_INDEX );
	}
	state.active = true;

	// Layers below a fully faded in layer are no longer visible
	for( uint32_t i = state.layerCount; i-- > 1; )
	{
		if( layers[i].progress >= 1.f )
		{
			std::copy( layers + i, layers + state.layerCount, layers );
			state.layerCount -= i;
			break;
		}
	}

	const auto& current = compiled.states[machine.firstState + layers[state.layerCount - 1].state];
	for( uint32_t t = 0; t < current.transitionCount; ++t )
	{
		const auto transitionIndex = current.firstTransition + t;
		if( IsTransitionSatisfied( machineIndex, transitionIndex ) )
		{
			const auto& transition = compiled.transitions[transitionIndex];
			EnterState( machineIndex, transition.target, transition.duration, transitionIndex );
			if( m_debug != nullptr )
			{
				auto& record = m_debug->machines[machineIndex];
				record.lastTransition = transition.fileIndex;
				++record.transitionCount;
			}
			break;
		}
	}

	// Each layer covers the layers below it by its progress; the bottom layer is fully visible
	float visible = m_opWeights[opIndex];
	for( uint32_t i = state.layerCount; i-- > 0; )
	{
		const float progress = i == 0 ? 1.f : Clamp01( layers[i].progress );
		MarkSwitchInput( opIndex, layers[i].state, visible * progress );
		visible *= 1.f - progress;
	}
}

void detail::AnimationNetworkInstanceImpl::MarkBlendSpaceInputs( uint32_t opIndex, bool needed )
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	auto& state = m_blendSpaceStates[op.data];
	state.active = needed;
	if( !needed )
	{
		return;
	}
	float weight = m_opWeights[opIndex];
	if( compiled.blendSpaces[op.data].additive )
	{
		// The animations are added to the pose input by alpha; at 0, they are not sampled. The decision depends on
		// alpha alone, like in ExecuteAdditiveBlendSpace: a node needed with no weight still samples them.
		MarkOpInput( opIndex, 0, weight );
		const float alpha = Clamp01( m_floats[op.floatSlot] );
		if( alpha <= 0.f )
		{
			return;
		}
		weight *= alpha;
	}
	for( const auto& contributor : state.contributors )
	{
		MarkSwitchInput( opIndex, contributor.entry, weight * contributor.weight );
	}
}

bool detail::AnimationNetworkInstanceImpl::IsTransitionSatisfied( uint32_t machineIndex, uint32_t transitionIndex )
{
	const auto& compiled = *m_compiled;
	const auto& transition = compiled.transitions[transitionIndex];
	const auto& state = m_stateMachineStates[machineIndex];
	// Every condition type needs a case; there is deliberately no default case
	switch( transition.condition )
	{
	case can::TransitionCondition::Expression: {
		std::array<void*, 1> externData = { m_floats };
		return compiled.programs[transition.program].Eval( externData.data(), m_arena ) != 0.f;
	}
	case can::TransitionCondition::AnimationFinished: {
		const auto& machine = compiled.stateMachines[machineIndex];
		const auto* layers = m_stateMachineLayers + static_cast<size_t>( machineIndex ) * detail::MAX_STATE_MACHINE_LAYERS;
		const auto& current = compiled.states[machine.firstState + layers[state.layerCount - 1].state];
		if( current.finishBlendSpace != can::NO_INDEX )
		{
			return IsBlendSpaceFinished( current.finishBlendSpace );
		}
		if( current.finishSample == can::NO_INDEX )
		{
			return false;
		}
		// The advance of a sync group follower by its own speed is replaced by the phase of the leader after the
		// transitions are taken, so they use the end state it got from the leader in the last update
		const auto& playhead = m_playheads[current.finishSample];
		return playhead.following ? playhead.wasEnded : playhead.ended;
	}
	case can::TransitionCondition::Timeout:
		return state.stateTime >= transition.timeout;
	case can::TransitionCondition::Signal:
		return IsSignalConditionSatisfied( transition );
	}
	return false;
}

// Makes a state the current state: restarts its animations and adds a layer fading it in over the duration
void detail::AnimationNetworkInstanceImpl::EnterState( uint32_t machineIndex, uint32_t stateIndex, float duration, uint32_t transition )
{
	const auto& compiled = *m_compiled;
	const auto& machine = compiled.stateMachines[machineIndex];
	const auto& info = compiled.states[machine.firstState + stateIndex];
	for( uint32_t i = info.firstSample; i < info.firstSample + info.sampleCount; ++i )
	{
		auto* events = GetEventState( i );
		// A state entered twice in an update restarts its samples once; the playback before the first restart counts.
		// Samples driven by their time input don't restart.
		if( events != nullptr && ( events->flags & detail::EVENT_RESTARTED ) == 0 && !compiled.samples[i].timeConnected )
		{
			events->restartTime = GetSampleTime( i );
			events->flags |= detail::EVENT_RESTARTED;
		}
	}
	std::fill( m_playheads + info.firstSample, m_playheads + info.firstSample + info.sampleCount, detail::Playhead{} );
	for( uint32_t b = info.firstBlendSpace; b < info.firstBlendSpace + info.blendSpaceCount; ++b )
	{
		ResetBlendSpace( b );
	}

	auto& state = m_stateMachineStates[machineIndex];
	state.stateTime = 0.f;
	m_floats[machine.stateTimeSlot] = 0.f;
	auto* layers = m_stateMachineLayers + static_cast<size_t>( machineIndex ) * detail::MAX_STATE_MACHINE_LAYERS;
	if( duration <= 0.f || state.layerCount == 0 )
	{
		layers[0] = { stateIndex, 1.f, 0.f, transition };
		state.layerCount = 1;
		return;
	}
	if( state.layerCount == detail::MAX_STATE_MACHINE_LAYERS )
	{
		// Drop the oldest fading state
		std::copy( layers + 1, layers + state.layerCount, layers );
		--state.layerCount;
	}
	layers[state.layerCount++] = { stateIndex, 0.f, duration, transition };
}

uint32_t detail::AnimationNetworkInstanceImpl::GetTopLayerInput( uint32_t opIndex ) const
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	const auto& state = m_stateMachineStates[op.data];
	const auto* layers = m_stateMachineLayers + static_cast<size_t>( op.data ) * detail::MAX_STATE_MACHINE_LAYERS;
	return compiled.switchInputs[op.firstInput + layers[state.layerCount - 1].state];
}

bool detail::AnimationNetworkInstanceImpl::InputCycles( uint32_t inputOpIndex ) const
{
	return ( m_opFlags[inputOpIndex] & OP_CYCLED ) != 0;
}

bool detail::AnimationNetworkInstanceImpl::SampleCycles( uint32_t opIndex )
{
	return m_playheads[m_compiled->poseOps[opIndex].data].cycled;
}

bool detail::AnimationNetworkInstanceImpl::NeverCycles( uint32_t /*opIndex*/ ) // NOLINT(readability-convert-member-functions-to-static): called through a member function pointer
{
	return false;
}

bool detail::AnimationNetworkInstanceImpl::BlendCycles( uint32_t opIndex )
{
	const auto& op = m_compiled->poseOps[opIndex];
	// The cycle signal comes from the input with the larger contribution
	return InputCycles( Clamp01( m_floats[op.floatSlot] ) < HALF ? op.inputs[0] : op.inputs[1] );
}

bool detail::AnimationNetworkInstanceImpl::AdditiveBlendCycles( uint32_t opIndex )
{
	return InputCycles( m_compiled->poseOps[opIndex].inputs[0] );
}

bool detail::AnimationNetworkInstanceImpl::SelectionCycles( uint32_t opIndex )
{
	const auto& op = m_compiled->poseOps[opIndex];
	return InputCycles( m_compiled->switchInputs[op.firstInput + m_opSelections[opIndex]] );
}

bool detail::AnimationNetworkInstanceImpl::RandomSwitchCycles( uint32_t opIndex )
{
	const bool cycled = SelectionCycles( opIndex );
	if( cycled )
	{
		// The selected input finished a cycle: pick the input for the next updates
		Reroll( m_compiled->poseOps[opIndex].data );
	}
	return cycled;
}

bool detail::AnimationNetworkInstanceImpl::StateMachineCycles( uint32_t opIndex )
{
	return InputCycles( GetTopLayerInput( opIndex ) );
}

// Returns the index within its node of the animation with the largest contribution to a blend space; ties go to the
// later contributor
uint32_t detail::AnimationNetworkInstanceImpl::GetBlendSpaceDominantEntry( uint32_t blendIndex ) const
{
	const auto& contributors = m_blendSpaceStates[blendIndex].contributors;
	const auto* dominant = contributors.begin();
	for( const auto& contributor : contributors )
	{
		if( contributor.weight >= dominant->weight )
		{
			dominant = &contributor;
		}
	}
	return dominant->entry;
}

bool detail::AnimationNetworkInstanceImpl::BlendSpaceCycles( uint32_t opIndex )
{
	const auto& op = m_compiled->poseOps[opIndex];
	if( m_compiled->blendSpaces[op.data].additive )
	{
		// Like AdditiveBlend nodes, additive blend spaces cycle with their pose input
		return InputCycles( op.inputs[0] );
	}
	if( m_compiled->blendSpaces[op.data].synchronized )
	{
		return m_blendSpaceStates[op.data].cycled;
	}
	// The cycle signal comes from the animation with the largest contribution
	return InputCycles( m_compiled->switchInputs[op.firstInput + GetBlendSpaceDominantEntry( op.data )] );
}

// A synchronized node finishes when its phase reaches the end; otherwise it finishes with the animation that has the
// largest contribution
bool detail::AnimationNetworkInstanceImpl::IsBlendSpaceFinished( uint32_t blendIndex ) const
{
	const auto& compiled = *m_compiled;
	const auto& info = compiled.blendSpaces[blendIndex];
	if( info.synchronized )
	{
		return m_blendSpaceStates[blendIndex].ended;
	}
	const auto sample = compiled.blendSpaceEntries[info.firstEntry + GetBlendSpaceDominantEntry( blendIndex )].sample;
	return sample != can::NO_INDEX && m_playheads[sample].ended;
}

// Blends the contributing animations: the first two by their relative weights, then the third one by its weight
void detail::AnimationNetworkInstanceImpl::ExecuteBlendSpace( uint32_t opIndex )
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	if( compiled.blendSpaces[op.data].additive )
	{
		ExecuteAdditiveBlendSpace( opIndex );
		return;
	}
	const auto& contributors = m_blendSpaceStates[op.data].contributors;
	const auto* inputs = compiled.switchInputs + op.firstInput;
	const auto* items = contributors.begin();
	if( contributors.count == 1 )
	{
		PassThrough( opIndex, inputs[items[0].entry] );
		return;
	}
	auto* output = GetPoseSlot( op.outputSlot );
	auto* outputCurves = GetCurveSlot( op.outputSlot );
	const auto first = inputs[items[0].entry];
	const auto second = inputs[items[1].entry];
	const float secondAlpha = items[1].weight / ( items[0].weight + items[1].weight );
	detail::BlendTransforms( output, GetOutputTransforms( first ), GetOutputTransforms( second ), compiled.boneCount, secondAlpha );
	detail::BlendCurveValues( outputCurves, GetOutputCurves( first ), GetOutputCurves( second ), m_scalarCurveCount, secondAlpha );
	if( contributors.count == 3 )
	{
		const auto third = inputs[items[2].entry];
		detail::BlendTransforms( output, output, GetOutputTransforms( third ), compiled.boneCount, items[2].weight );
		detail::BlendCurveValues( outputCurves, outputCurves, GetOutputCurves( third ), m_scalarCurveCount, items[2].weight );
	}
	m_opOutputs[opIndex] = op.outputSlot;
}

// Blends the differences of the contributing animations to their base poses like ExecuteBlendSpace blends the
// animations, and adds the result to the pose input, scaled by alpha and the bone weights
void detail::AnimationNetworkInstanceImpl::ExecuteAdditiveBlendSpace( uint32_t opIndex )
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	const float alpha = Clamp01( m_floats[op.floatSlot] );
	if( alpha <= 0.f )
	{
		PassThrough( opIndex, op.inputs[0] );
		return;
	}
	const auto& contributors = m_blendSpaceStates[op.data].contributors;
	const auto* items = contributors.begin();
	const float secondAlpha = contributors.count > 1 ? items[1].weight / ( items[0].weight + items[1].weight ) : 0.f;
	const float thirdAlpha = contributors.count > 2 ? items[2].weight : 0.f;
	ExecuteAdditiveBlendSpaceCurves( opIndex, alpha, secondAlpha, thirdAlpha );
	m_opOutputs[opIndex] = op.outputSlot;
	if( op.additiveSpace != can::AdditiveSpace::Local )
	{
		ExecuteModelAdditiveBlendSpace( opIndex, alpha, secondAlpha, thirdAlpha );
		return;
	}
	const auto& info = compiled.blendSpaces[op.data];
	const auto* inputs = compiled.switchInputs + op.firstInput;
	// Animation pose and inverse base pose of each contributor; missing animations have no base pose and add nothing
	std::array<const Transform*, detail::MAX_BLEND_CONTRIBUTORS> poses = {};
	std::array<const Transform*, detail::MAX_BLEND_CONTRIBUTORS> inverseBases = {};
	for( uint32_t i = 0; i < contributors.count; ++i )
	{
		const auto& contributor = *( contributors.begin() + i );
		const auto inverseBase = compiled.blendSpaceEntries[info.firstEntry + contributor.entry].base;
		*( poses.data() + i ) = GetOutputTransforms( inputs[contributor.entry] );
		*( inverseBases.data() + i ) = inverseBase == can::NO_INDEX ? nullptr : compiled.additiveBases + static_cast<size_t>( inverseBase ) * compiled.boneCount;
	}
	const auto difference = [&poses, &inverseBases]( uint32_t contributor, uint32_t bone ) {
		const auto* inverseBase = *( inverseBases.data() + contributor );
		return inverseBase == nullptr ? Transform{} : Multiply( inverseBase[bone], ( *( poses.data() + contributor ) )[bone] );
	};
	const auto* pose = GetOutputTransforms( op.inputs[0] );
	const auto* weights = GetBoneWeights( opIndex );
	auto* output = GetPoseSlot( op.outputSlot );
	for( uint32_t b = 0; b < compiled.boneCount; ++b )
	{
		auto blended = difference( 0, b );
		if( contributors.count > 1 )
		{
			blended = Lerp( blended, difference( 1, b ), secondAlpha );
		}
		if( contributors.count > 2 )
		{
			blended = Lerp( blended, difference( 2, b ), thirdAlpha );
		}
		const float boneAlpha = weights == nullptr ? alpha : weights[b] * alpha;
		output[b] = Multiply( pose[b], Lerp( Transform{}, blended, boneAlpha ) );
	}
}

// The bone part of ExecuteAdditiveBlendSpace in the model space modes: the differences of the contributing animations
// to their base poses are computed in model space, blended and applied to the pose input (see can::AdditiveSpace)
void detail::AnimationNetworkInstanceImpl::ExecuteModelAdditiveBlendSpace( uint32_t opIndex, float alpha, float secondAlpha, float thirdAlpha )
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	const auto& info = compiled.blendSpaces[op.data];
	const auto& contributors = m_blendSpaceStates[op.data].contributors;
	const auto* inputs = compiled.switchInputs + op.firstInput;
	const auto applier = GetModelAdditiveApplier( opIndex, alpha );
	// Animation pose, base pose and model space transforms of each contributor; missing animations have no base pose
	// and add nothing
	std::array<const Transform*, detail::MAX_BLEND_CONTRIBUTORS> poses = {};
	std::array<const Transform*, detail::MAX_BLEND_CONTRIBUTORS> bases = {};
	std::array<Transform*, detail::MAX_BLEND_CONTRIBUTORS> models = {};
	for( uint32_t i = 0; i < contributors.count; ++i )
	{
		const auto& contributor = *( contributors.begin() + i );
		const auto base = compiled.blendSpaceEntries[info.firstEntry + contributor.entry].base;
		*( poses.data() + i ) = GetOutputTransforms( inputs[contributor.entry] );
		*( bases.data() + i ) = base == can::NO_INDEX ? nullptr : compiled.additiveBases + static_cast<size_t>( base ) * compiled.boneCount;
		*( models.data() + i ) = m_modelScratch.data() + static_cast<size_t>( 2 + i ) * compiled.boneCount;
	}
	const auto* parents = applier.parents;
	const auto difference = [&poses, &bases, &models, parents, &applier]( uint32_t contributor, uint32_t bone ) {
		const auto* base = *( bases.data() + contributor );
		if( base == nullptr )
		{
			return Transform{};
		}
		const auto* pose = *( poses.data() + contributor );
		auto* model = *( models.data() + contributor );
		model[bone] = detail::ToModelSpace( pose[bone], detail::GetParentModel( model, parents, bone ) );
		return detail::ModelAdditiveDifference( base[bone], pose[bone], model[bone], applier.modelTranslation );
	};
	for( uint32_t b = 0; b < compiled.boneCount; ++b )
	{
		auto blended = difference( 0, b );
		if( contributors.count > 1 )
		{
			blended = Lerp( blended, difference( 1, b ), secondAlpha );
		}
		if( contributors.count > 2 )
		{
			blended = Lerp( blended, difference( 2, b ), thirdAlpha );
		}
		applier.Apply( b, blended );
	}
}

// Prepares the application of the model space differences of an AdditiveBlend or additive BlendSpace operation to its
// pose input; the first two poses of m_modelScratch receive the model space transforms of the pose input and output
detail::ModelAdditiveApplier detail::AnimationNetworkInstanceImpl::GetModelAdditiveApplier( uint32_t opIndex, float alpha )
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	detail::ModelAdditiveApplier applier;
	applier.pose = GetOutputTransforms( op.inputs[0] );
	applier.output = GetPoseSlot( op.outputSlot );
	applier.poseModels = m_modelScratch.data();
	applier.outputModels = m_modelScratch.data() + compiled.boneCount;
	applier.parents = compiled.skeleton->parents.data();
	applier.boneWeights = GetBoneWeights( opIndex );
	applier.alpha = alpha;
	applier.modelTranslation = op.additiveSpace == can::AdditiveSpace::ModelTransform;
	return applier;
}

// The bone part of ExecuteAdditiveBlend in the model space modes: the difference of the additive input to the base
// input is computed in model space and applied to the pose input (see can::AdditiveSpace)
void detail::AnimationNetworkInstanceImpl::ExecuteModelAdditiveBlend( uint32_t opIndex, float alpha )
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	const auto applier = GetModelAdditiveApplier( opIndex, alpha );
	const auto* base = GetOutputTransforms( op.inputs[1] );
	const auto* additive = GetOutputTransforms( op.inputs[2] );
	auto* baseModels = m_modelScratch.data() + static_cast<size_t>( 2 ) * compiled.boneCount;
	auto* additiveModels = baseModels + compiled.boneCount;
	for( uint32_t b = 0; b < compiled.boneCount; ++b )
	{
		baseModels[b] = detail::ToModelSpace( base[b], detail::GetParentModel( baseModels, applier.parents, b ) );
		additiveModels[b] = detail::ToModelSpace( additive[b], detail::GetParentModel( additiveModels, applier.parents, b ) );
		const auto preparedBase = detail::MakeModelAdditiveBase( base[b], baseModels[b], applier.modelTranslation );
		applier.Apply( b, detail::ModelAdditiveDifference( preparedBase, additive[b], additiveModels[b], applier.modelTranslation ) );
	}
}

// The scalar curve part of ExecuteAdditiveBlendSpace: the differences of the values of the contributing animations to
// the values of their base poses are blended and added to the values of the pose input
void detail::AnimationNetworkInstanceImpl::ExecuteAdditiveBlendSpaceCurves( uint32_t opIndex, float alpha, float secondAlpha, float thirdAlpha )
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	const auto& info = compiled.blendSpaces[op.data];
	const auto& contributors = m_blendSpaceStates[op.data].contributors;
	const auto* inputs = compiled.switchInputs + op.firstInput;
	std::array<const float*, detail::MAX_BLEND_CONTRIBUTORS> poses = {};
	std::array<const float*, detail::MAX_BLEND_CONTRIBUTORS> bases = {};
	for( uint32_t i = 0; i < contributors.count; ++i )
	{
		const auto& contributor = *( contributors.begin() + i );
		const auto base = compiled.blendSpaceEntries[info.firstEntry + contributor.entry].base;
		*( poses.data() + i ) = GetOutputCurves( inputs[contributor.entry] );
		*( bases.data() + i ) = base == can::NO_INDEX ? nullptr : compiled.additiveBaseCurves + static_cast<size_t>( base ) * compiled.scalarCurveCount;
	}
	// The base poses don't animate the scalar curves added by runtime animations, so their value there is 0
	const auto networkCount = compiled.scalarCurveCount;
	const auto difference = [&poses, &bases, networkCount]( uint32_t contributor, uint32_t index ) {
		const auto* base = *( bases.data() + contributor );
		if( base == nullptr )
		{
			return 0.f;
		}
		return ( *( poses.data() + contributor ) )[index] - ( index < networkCount ? base[index] : 0.f );
	};
	const auto* pose = GetOutputCurves( op.inputs[0] );
	const auto* weights = GetBoneWeights( opIndex );
	const auto* curveMasks = weights == nullptr ? nullptr : weights + compiled.boneCount;
	const float extraWeight = GetExtraCurveWeight( opIndex );
	auto* output = GetCurveSlot( op.outputSlot );
	for( uint32_t s = 0; s < m_scalarCurveCount; ++s )
	{
		float blended = difference( 0, s );
		if( contributors.count > 1 )
		{
			blended += ( difference( 1, s ) - blended ) * secondAlpha;
		}
		if( contributors.count > 2 )
		{
			blended += ( difference( 2, s ) - blended ) * thirdAlpha;
		}
		// Without bone weights, extraWeight is 1
		const float curveMask = curveMasks != nullptr && s < networkCount ? curveMasks[s] : extraWeight;
		const float curveAlpha = curveMask * alpha;
		output[s] = pose[s] + blended * curveAlpha;
	}
}

uint32_t detail::AnimationNetworkInstanceImpl::FindBlendSpace( uint32_t graphIndex, uint32_t nodeIndex, uint32_t dimensions ) const
{
	if( !IsValid() || !m_updated )
	{
		return can::NO_INDEX;
	}
	for( uint32_t b = 0; b < m_compiled->blendSpaceCount; ++b )
	{
		const auto& info = m_compiled->blendSpaces[b];
		if( info.graph == graphIndex && info.node == nodeIndex )
		{
			return info.dimensions == dimensions ? b : can::NO_INDEX;
		}
	}
	return can::NO_INDEX;
}

void detail::AnimationNetworkInstanceImpl::ExecuteStateMachine( uint32_t opIndex )
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	const auto& state = m_stateMachineStates[op.data];
	const auto* layers = m_stateMachineLayers + static_cast<size_t>( op.data ) * detail::MAX_STATE_MACHINE_LAYERS;
	if( state.layerCount == 1 )
	{
		PassThrough( opIndex, GetTopLayerInput( opIndex ) );
		return;
	}
	// Blend the layers bottom to top: each layer covers the result of the layers below it by its fade-in progress
	auto* output = GetPoseSlot( op.outputSlot );
	auto* outputCurves = GetCurveSlot( op.outputSlot );
	const auto bottom = compiled.switchInputs[op.firstInput + layers[0].state];
	const Transform* blended = GetOutputTransforms( bottom );
	const float* blendedCurves = GetOutputCurves( bottom );
	for( uint32_t i = 1; i < state.layerCount; ++i )
	{
		const auto input = compiled.switchInputs[op.firstInput + layers[i].state];
		const float progress = Clamp01( layers[i].progress );
		detail::BlendTransforms( output, blended, GetOutputTransforms( input ), compiled.boneCount, progress );
		detail::BlendCurveValues( outputCurves, blendedCurves, GetOutputCurves( input ), m_scalarCurveCount, progress );
		blended = output;
		blendedCurves = outputCurves;
	}
	m_opOutputs[opIndex] = op.outputSlot;
}

void detail::AnimationNetworkInstanceImpl::ExecuteRestPose( uint32_t opIndex )
{
	m_opOutputs[opIndex] = detail::REST_POSE_SLOT;
}

void detail::AnimationNetworkInstanceImpl::ExecuteSelection( uint32_t opIndex )
{
	const auto& op = m_compiled->poseOps[opIndex];
	PassThrough( opIndex, m_compiled->switchInputs[op.firstInput + m_opSelections[opIndex]] );
}

Transform* detail::AnimationNetworkInstanceImpl::GetPoseSlot( uint32_t slot ) const
{
	return m_poseSlots + static_cast<size_t>( slot ) * m_compiled->boneCount;
}

float* detail::AnimationNetworkInstanceImpl::GetCurveSlot( uint32_t slot )
{
	return m_curveSlots.data() + static_cast<size_t>( slot ) * m_scalarCurveCount;
}

const Transform* detail::AnimationNetworkInstanceImpl::GetSlotTransforms( uint32_t slot ) const
{
	if( slot == detail::REST_POSE_SLOT )
	{
		return m_compiled->skeleton ? m_compiled->skeleton->restTransforms.data() : nullptr;
	}
	return GetPoseSlot( slot );
}

const float* detail::AnimationNetworkInstanceImpl::GetSlotCurves( uint32_t slot ) const
{
	return slot == detail::REST_POSE_SLOT ? m_restCurves.data() : m_curveSlots.data() + static_cast<size_t>( slot ) * m_scalarCurveCount;
}

const Transform* detail::AnimationNetworkInstanceImpl::GetOutputTransforms( uint32_t opIndex ) const
{
	return GetSlotTransforms( m_opOutputs[opIndex] );
}

const float* detail::AnimationNetworkInstanceImpl::GetOutputCurves( uint32_t opIndex ) const
{
	return GetSlotCurves( m_opOutputs[opIndex] );
}

const float* detail::AnimationNetworkInstanceImpl::GetBoneWeights( uint32_t opIndex ) const
{
	const auto& op = m_compiled->poseOps[opIndex];
	return op.boneWeights == can::NO_INDEX ? nullptr : m_compiled->boneWeights + op.boneWeights * m_compiled->GetWeightStride();
}

float detail::AnimationNetworkInstanceImpl::GetExtraCurveWeight( uint32_t opIndex ) const
{
	const auto& op = m_compiled->poseOps[opIndex];
	return op.boneWeights == can::NO_INDEX ? 1.f : m_compiled->curveDefaultWeights[op.boneWeights];
}

// Uses the output of an input operation as the output of an operation
void detail::AnimationNetworkInstanceImpl::PassThrough( uint32_t opIndex, uint32_t inputOpIndex )
{
	m_opOutputs[opIndex] = m_opOutputs[inputOpIndex];
}

void detail::AnimationNetworkInstanceImpl::ExecuteSample( uint32_t opIndex )
{
	const auto& op = m_compiled->poseOps[opIndex];
	SampleAnimation( op.data, GetPoseSlot( op.outputSlot ), GetCurveSlot( op.outputSlot ) );
	m_opOutputs[opIndex] = op.outputSlot;
}

void detail::AnimationNetworkInstanceImpl::ExecuteBlend( uint32_t opIndex )
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	const float alpha = Clamp01( m_floats[op.floatSlot] );
	const auto* weights = GetBoneWeights( opIndex );
	if( alpha <= 0.f )
	{
		PassThrough( opIndex, op.inputs[0] );
		return;
	}
	if( alpha >= 1.f && !weights )
	{
		PassThrough( opIndex, op.inputs[1] );
		return;
	}
	auto* output = GetPoseSlot( op.outputSlot );
	auto* outputCurves = GetCurveSlot( op.outputSlot );
	const auto* poseA = GetOutputTransforms( op.inputs[0] );
	const auto* poseB = GetOutputTransforms( op.inputs[1] );
	const auto* curvesA = GetOutputCurves( op.inputs[0] );
	const auto* curvesB = GetOutputCurves( op.inputs[1] );
	if( weights )
	{
		const auto count = compiled.scalarCurveCount;
		detail::BlendTransformsWeighted( output, poseA, poseB, weights, compiled.boneCount, alpha );
		detail::BlendCurveValuesWeighted( outputCurves, curvesA, curvesB, weights + compiled.boneCount, count, alpha );
		detail::BlendCurveValues( outputCurves + count, curvesA + count, curvesB + count, m_scalarCurveCount - count, GetExtraCurveWeight( opIndex ) * alpha );
	}
	else
	{
		detail::BlendTransforms( output, poseA, poseB, compiled.boneCount, alpha );
		detail::BlendCurveValues( outputCurves, curvesA, curvesB, m_scalarCurveCount, alpha );
	}
	m_opOutputs[opIndex] = op.outputSlot;
}

void detail::AnimationNetworkInstanceImpl::ExecuteAdditiveBlend( uint32_t opIndex )
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	const float alpha = Clamp01( m_floats[op.floatSlot] );
	if( alpha <= 0.f )
	{
		PassThrough( opIndex, op.inputs[0] );
		return;
	}
	auto* output = GetPoseSlot( op.outputSlot );
	auto* outputCurves = GetCurveSlot( op.outputSlot );
	const auto* pose = GetOutputTransforms( op.inputs[0] );
	const auto* base = GetOutputTransforms( op.inputs[1] );
	const auto* additive = GetOutputTransforms( op.inputs[2] );
	const auto* curvePose = GetOutputCurves( op.inputs[0] );
	const auto* curveBase = GetOutputCurves( op.inputs[1] );
	const auto* curveAdditive = GetOutputCurves( op.inputs[2] );
	const bool local = op.additiveSpace == can::AdditiveSpace::Local;
	if( !local )
	{
		ExecuteModelAdditiveBlend( opIndex, alpha );
	}
	if( const auto* weights = GetBoneWeights( opIndex ) )
	{
		const auto count = compiled.scalarCurveCount;
		if( local )
		{
			detail::BlendAdditiveTransformsWeighted( output, pose, base, additive, weights, compiled.boneCount, alpha );
		}
		detail::BlendAdditiveCurveValuesWeighted( outputCurves, curvePose, curveBase, curveAdditive, weights + compiled.boneCount, count, alpha );
		detail::BlendAdditiveCurveValues( outputCurves + count, curvePose + count, curveBase + count, curveAdditive + count, m_scalarCurveCount - count, GetExtraCurveWeight( opIndex ) * alpha );
	}
	else
	{
		if( local )
		{
			detail::BlendAdditiveTransforms( output, pose, base, additive, compiled.boneCount, alpha );
		}
		detail::BlendAdditiveCurveValues( outputCurves, curvePose, curveBase, curveAdditive, m_scalarCurveCount, alpha );
	}
	m_opOutputs[opIndex] = op.outputSlot;
}

void detail::AnimationNetworkInstanceImpl::SampleAnimation( uint32_t sampleIndex, Transform* output, float* curves )
{
	const auto& compiled = *m_compiled;
	const auto& sample = compiled.samples[sampleIndex];
	if( compiled.skeleton )
	{
		std::copy( compiled.skeleton->restTransforms.begin(), compiled.skeleton->restTransforms.end(), output );
	}
	// Scalar curves the animation doesn't animate are 0
	std::fill( curves, curves + m_scalarCurveCount, 0.f );
	const float time = GetSampleTime( sampleIndex );
	for( uint32_t i = 0; i < sample.floatCurveCount; ++i )
	{
		const auto index = sample.firstFloatCurve + i;
		const auto& curve = compiled.floatCurves[index];
		curves[curve.bone] = detail::SampleCurve( curve.knots, curve.values, curve.interpolation, time, m_floatCurveCaches[index] );
	}
	for( uint32_t i = 0; i < sample.vectorCurveCount; ++i )
	{
		const auto index = sample.firstVectorCurve + i;
		const auto& curve = compiled.vectorCurves[index];
		const auto value = detail::SampleCurve( curve.knots, curve.values, curve.interpolation, time, m_vectorCaches[index] );
		auto& transform = output[curve.bone];
		( curve.scale ? transform.scale : transform.position ) = value;
	}
	for( uint32_t i = 0; i < sample.quaternionCurveCount; ++i )
	{
		const auto index = sample.firstQuaternionCurve + i;
		const auto& curve = compiled.quaternionCurves[index];
		output[curve.bone].rotation = detail::SampleQuaternionCurve( curve.knots, curve.values, curve.interpolation, time, m_quaternionCaches[index] );
	}
}

float detail::AnimationNetworkInstanceImpl::GetSampleTime( uint32_t sampleIndex ) const
{
	const auto& sample = m_compiled->samples[sampleIndex];
	if( !sample.timeConnected )
	{
		return m_playheads[sampleIndex].time;
	}
	return ToLocalTime( m_floats[sample.timeSlot], sample.duration, m_floats[sample.loopSlot] != 0.f );
}

// Position of a sample in its animation, from 0 at the start to 1 at the end
float detail::AnimationNetworkInstanceImpl::GetSamplePhase( uint32_t sampleIndex ) const
{
	const auto& sample = m_compiled->samples[sampleIndex];
	if( !sample.timeConnected && m_playheads[sampleIndex].ended )
	{
		return 1.f;
	}
	return Clamp01( GetSampleTime( sampleIndex ) / sample.duration );
}

// Among the active members of each sync group, a Leader wins over a WeightedLeader, which wins over a Follower; a
// larger weight wins within a role and ties go to the first sample
void detail::AnimationNetworkInstanceImpl::ChooseSyncLeaders()
{
	const auto& compiled = *m_compiled;
	for( uint32_t g = 0; g < compiled.syncGroupCount; ++g )
	{
		m_syncGroups[g].leader = can::NO_INDEX;
	}
	for( uint32_t i = 0; i < compiled.sampleCount; ++i )
	{
		const auto& sample = compiled.samples[i];
		if( sample.syncGroup == can::NO_INDEX || !( m_opWeights[sample.poseOp] > 0.f ) )
		{
			continue;
		}
		auto& group = m_syncGroups[sample.syncGroup];
		if( group.leader != can::NO_INDEX )
		{
			const auto& leader = compiled.samples[group.leader];
			const int rank = GetSyncRank( sample.syncRole );
			const int leaderRank = GetSyncRank( leader.syncRole );
			if( rank < leaderRank || ( rank == leaderRank && m_opWeights[sample.poseOp] <= m_opWeights[leader.poseOp] ) )
			{
				continue;
			}
		}
		group.leader = i;
	}
}

// Chooses the leader of each sync group among the members that contribute to the pose and moves the playheads of the
// other members to the phase of the leader
void detail::AnimationNetworkInstanceImpl::SynchronizeGroups()
{
	const auto& compiled = *m_compiled;
	if( compiled.syncGroupCount == 0 )
	{
		return;
	}
	ChooseSyncLeaders();
	for( uint32_t g = 0; g < compiled.syncGroupCount; ++g )
	{
		auto& group = m_syncGroups[g];
		if( group.leader == can::NO_INDEX )
		{
			group.active = false;
			continue;
		}
		const float phase = GetSamplePhase( group.leader );
		if( compiled.samples[group.leader].timeConnected )
		{
			// A leader driven by its time input has no playhead; a jump by more than half a cycle is taken as a wrap
			group.cycled = group.active && std::abs( phase - group.phase ) > HALF;
		}
		else
		{
			group.cycled = m_playheads[group.leader].cycled;
		}
		group.phase = phase;
		group.active = true;
	}
	// Inactive members follow too, so that they are in phase when they become active
	for( uint32_t i = 0; i < compiled.sampleCount; ++i )
	{
		const auto& sample = compiled.samples[i];
		if( sample.syncGroup == can::NO_INDEX || sample.timeConnected )
		{
			continue;
		}
		const auto& group = m_syncGroups[sample.syncGroup];
		m_playheads[i].following = group.leader != can::NO_INDEX && group.leader != i;
		if( m_playheads[i].following )
		{
			FollowLeader( i, group.phase, group.cycled );
		}
	}
}

// Moves the playhead of a sample to the phase of the leader of its group, replacing the advance by its own speed
void detail::AnimationNetworkInstanceImpl::FollowLeader( uint32_t sampleIndex, float phase, bool leaderCycled )
{
	const auto& sample = m_compiled->samples[sampleIndex];
	auto& playhead = m_playheads[sampleIndex];
	if( auto* events = GetEventState( sampleIndex ) )
	{
		// The distance to the phase of the leader is estimated from the times
		events->flags &= static_cast<uint8_t>( ~detail::EVENT_EXACT_TRAVEL );
	}
	if( m_floats[sample.loopSlot] != 0.f )
	{
		playhead.time = ToLocalTime( phase * sample.duration, sample.duration, true );
		playhead.cycled = leaderCycled;
		playhead.ended = false;
		return;
	}
	// A non-looping follower ends when the leader finishes a cycle, and stays at its end until it is restarted
	const bool ended = playhead.wasEnded || leaderCycled || phase >= 1.f;
	playhead.cycled = ended && !playhead.wasEnded;
	playhead.ended = ended;
	playhead.time = ended ? sample.duration : phase * sample.duration;
}

const detail::RuntimeAnimationData& detail::AnimationNetworkInstanceImpl::GetRuntimeData( const RuntimeAnimation& animation )
{
	return detail::NetworkAccess::GetRuntimeData( animation );
}

detail::RuntimeNodeState* detail::AnimationNetworkInstanceImpl::GetRuntimeNode( uint32_t node )
{
	return IsValid() && node < m_runtimeNodes.size() ? &m_runtimeNodes[node] : nullptr;
}

const detail::RuntimeNodeState* detail::AnimationNetworkInstanceImpl::GetRuntimeNode( uint32_t node ) const
{
	return IsValid() && node < m_runtimeNodes.size() ? &m_runtimeNodes[node] : nullptr;
}

uint32_t detail::AnimationNetworkInstanceImpl::FindRuntimeAnimationNode( std::string_view name ) const
{
	if( !m_compiled )
	{
		return INVALID_RUNTIME_NODE;
	}
	for( uint32_t i = 0; i < m_compiled->runtimeNodeCount; ++i )
	{
		if( m_compiled->runtimeNodes[i].name == name )
		{
			return i;
		}
	}
	return INVALID_RUNTIME_NODE;
}

bool detail::AnimationNetworkInstanceImpl::PlayRuntimeAnimation( uint32_t node, const std::shared_ptr<const RuntimeAnimation>& animation, const RuntimeAnimationSettings& settings )
{
	auto* state = GetRuntimeNode( node );
	if( state == nullptr || animation == nullptr )
	{
		return false;
	}
	const auto& data = GetRuntimeData( *animation );
	if( data.network != m_network || data.loadId != m_loadId )
	{
		return false;
	}
	state->command = detail::RuntimeNodeState::Command::Play;
	state->pendingAnimation = animation;
	state->pendingSettings = settings;
	return true;
}

bool detail::AnimationNetworkInstanceImpl::StopRuntimeAnimation( uint32_t node, float blendOutTime )
{
	auto* state = GetRuntimeNode( node );
	if( state == nullptr )
	{
		return false;
	}
	state->command = detail::RuntimeNodeState::Command::Stop;
	state->pendingAnimation.reset();
	state->pendingBlendOutTime = blendOutTime;
	return true;
}

bool detail::AnimationNetworkInstanceImpl::StopRuntimeAnimation( uint32_t node )
{
	auto* state = GetRuntimeNode( node );
	if( state == nullptr )
	{
		return false;
	}
	state->command = detail::RuntimeNodeState::Command::Stop;
	state->pendingAnimation.reset();
	state->pendingBlendOutTime.reset();
	return true;
}

bool detail::AnimationNetworkInstanceImpl::IsRuntimeAnimationPlaying( uint32_t node ) const
{
	const auto* state = GetRuntimeNode( node );
	return state != nullptr && ( state->command == detail::RuntimeNodeState::Command::Play || state->slotCount > 0 );
}

// Applies the Play and Stop calls made since the last update
void detail::AnimationNetworkInstanceImpl::ApplyRuntimeCommands()
{
	for( uint32_t n = 0; n < m_runtimeNodes.size(); ++n )
	{
		auto& node = m_runtimeNodes[n];
		const auto command = node.command;
		node.command = detail::RuntimeNodeState::Command::None;
		switch( command )
		{
		case detail::RuntimeNodeState::Command::Play:
			StartRuntimeAnimation( n );
			break;
		case detail::RuntimeNodeState::Command::Stop:
			for( uint32_t i = 0; i < node.slotCount; ++i )
			{
				auto& slot = *( node.slots.data() + i );
				StopRuntimeSlot( slot, node.pendingBlendOutTime.value_or( slot.stopBlendOutTime ), slot.blendOutCurve );
			}
			break;
		case detail::RuntimeNodeState::Command::None:
			break;
		}
	}
}

// Starts the pending animation of a node: the animations the node plays fade out while it fades in
void detail::AnimationNetworkInstanceImpl::StartRuntimeAnimation( uint32_t nodeIndex )
{
	auto& node = m_runtimeNodes[nodeIndex];
	const auto settings = node.pendingSettings;
	// Blend settings that aren't set come from the animation
	const auto blendIn = settings.blendIn.value_or( node.pendingAnimation->GetBlendIn() );
	const auto blendOut = settings.blendOut.value_or( node.pendingAnimation->GetBlendOut() );
	for( uint32_t i = 0; i < node.slotCount; ++i )
	{
		StopRuntimeSlot( *( node.slots.data() + i ), blendIn.time, blendIn.curve );
	}
	if( node.slotCount == detail::MAX_RUNTIME_SLOTS )
	{
		// The oldest animation is fading out already
		DropRuntimeSlot( node, 0 );
	}
	auto& slot = *( node.slots.data() + node.slotCount++ );
	slot.animation = std::move( node.pendingAnimation );
	const auto& data = GetRuntimeData( *slot.animation );
	const float duration = data.duration;
	slot.loop = settings.loop;
	slot.speed = std::isfinite( settings.speed ) ? settings.speed : 0.f;
	slot.time = ToLocalTime( std::isfinite( settings.startTime ) ? settings.startTime : 0.f, duration, slot.loop );
	slot.blendInTime = blendIn.time > 0.f ? blendIn.time : 0.f;
	slot.stopBlendOutTime = blendOut.time > 0.f ? blendOut.time : 0.f;
	slot.blendOutTime = slot.loop ? 0.f : slot.stopBlendOutTime;
	slot.blendInCurve = blendIn.curve;
	slot.blendOutCurve = blendOut.curve;
	// Non-looping animations fade in and out within their playback time
	const float blendTime = slot.blendInTime + slot.blendOutTime;
	if( !slot.loop && slot.speed != 0.f && blendTime > 0.f )
	{
		const float playbackTime = ( slot.speed > 0.f ? duration - slot.time : slot.time ) / std::abs( slot.speed );
		if( blendTime > playbackTime )
		{
			const float scale = playbackTime / blendTime;
			slot.blendInTime *= scale;
			slot.blendOutTime *= scale;
		}
	}
	slot.elapsed = 0.f;
	slot.stopping = false;
	slot.stopWeight = 1.f;
	slot.stopStartWeight = 1.f;
	slot.stopProgress = 0.f;
	slot.stopRate = 0.f;
	slot.stopCurve = AnimationNetworkInstance::BlendCurve::Linear;
	slot.weight = 0.f;
	slot.poseWeight = 0.f;
	slot.started = false;
	slot.ended = false;
	slot.travel = 0.f;
	slot.eventTime = slot.time;
	slot.eventFlags = detail::RUNTIME_EVENT_START_PENDING;
	const auto rangeCount = data.compiledMarkerSet != can::NO_INDEX ? m_compiled->markerSets[data.compiledMarkerSet].rangeCount : static_cast<uint32_t>( data.rangeInfos.size() );
	slot.held.assign( rangeCount, 0 );
	slot.vectorCaches.assign( data.vectorCurves.size(), {} );
	slot.quaternionCaches.assign( data.quaternionCurves.size(), {} );
	slot.floatCurveCaches.assign( data.floatCurves.size(), {} );
	slot.extraFloatCurveCaches.assign( data.extraFloatCurves.size(), {} );
	AddScalarCurves( slot );
}

// Adds the scalar curves of a runtime animation that the instance doesn't have yet, and finds the instance indices of
// all scalar curves the animation adds
void detail::AnimationNetworkInstanceImpl::AddScalarCurves( detail::RuntimeSlot& slot )
{
	const auto& data = GetRuntimeData( *slot.animation );
	const auto networkCount = m_compiled->scalarCurveCount;
	const auto oldCount = m_scalarCurveCount;
	slot.extraCurveIndices.clear();
	for( const auto& id : data.extraCurveKeys )
	{
		uint32_t index = 0;
		while( index < m_extraCurveNames.size() && ( m_extraCurveTypes[index] != id.type || m_extraCurveNames[index] != id.name ) )
		{
			++index;
		}
		slot.extraCurveIndices.push_back( networkCount + index );
		if( index == m_extraCurveNames.size() )
		{
			m_extraCurveNames.emplace_back( id.name );
			m_extraCurveTypes.push_back( id.type );
		}
	}
	m_scalarCurveCount = networkCount + static_cast<uint32_t>( m_extraCurveNames.size() );
	if( m_scalarCurveCount == oldCount )
	{
		return;
	}
	// Each pose slot keeps its values; the added scalar curves are 0 until the next Evaluate
	std::vector<float> slots( static_cast<size_t>( m_compiled->poseSlotCount ) * m_scalarCurveCount, 0.f );
	for( size_t i = 0; i < m_compiled->poseSlotCount; ++i )
	{
		const auto source = m_curveSlots.begin() + static_cast<std::ptrdiff_t>( i * oldCount );
		std::copy( source, source + oldCount, slots.begin() + static_cast<std::ptrdiff_t>( i * m_scalarCurveCount ) );
	}
	m_curveSlots = std::move( slots );
	m_restCurves.assign( m_scalarCurveCount, 0.f );
}

// An animation that animates every bone and scalar curve of the instance hides the pose input of its node at full
// weight
bool detail::AnimationNetworkInstanceImpl::CoversPose( const detail::RuntimeSlot& slot ) const
{
	const auto& data = GetRuntimeData( *slot.animation );
	// The scalar curves an animation adds are different from each other, and the instance has all of them
	return data.coversPose && data.extraCurveKeys.size() == m_extraCurveNames.size();
}

// Fades an animation out along a curve over a time, from its current weight; an animation fading out that reaches 0
// sooner keeps doing so
void detail::AnimationNetworkInstanceImpl::StopRuntimeSlot( detail::RuntimeSlot& slot, float time, BlendCurve curve )
{
	if( !slot.stopping )
	{
		slot.stopping = true;
		slot.stopWeight = slot.weight;
		slot.stopRate = 0.f;
	}
	else if( slot.stopWeight <= 0.f || ( slot.stopRate > 0.f && ( 1.f - slot.stopProgress ) / slot.stopRate <= time ) )
	{
		// Reaches 0 no later than the new fade would
		return;
	}
	if( !( time > 0.f ) )
	{
		slot.stopWeight = 0.f;
		slot.stopStartWeight = 0.f;
		slot.stopProgress = 1.f;
		slot.stopRate = 0.f;
		return;
	}
	// Falls from the current weight to 0 over the time
	slot.stopStartWeight = slot.stopWeight;
	slot.stopProgress = 0.f;
	slot.stopRate = 1.f / time;
	slot.stopCurve = curve;
}

// Removes an animation from a node at once. It leaves its ranges, and the instance keeps the animation until the
// events of the update are reported.
void detail::AnimationNetworkInstanceImpl::DropRuntimeSlot( detail::RuntimeNodeState& node, uint32_t slotIndex )
{
	auto& slot = *( node.slots.data() + slotIndex );
	if( GetRuntimeData( *slot.animation ).markers )
	{
		ReleaseRanges( GetRuntimeEventSource( *m_compiled, slot ), 0.f );
	}
	m_droppedRuntimeAnimations.push_back( std::move( slot.animation ) );
	slot.animation.reset();
	for( uint32_t i = slotIndex; i + 1 < node.slotCount; ++i )
	{
		std::swap( *( node.slots.data() + i ), *( node.slots.data() + i + 1 ) );
	}
	--node.slotCount;
}

namespace
{

// Moves a runtime animation by the elapsed time. It doesn't move in the update it starts in, which shows its start time.
void MoveRuntimeSlot( detail::RuntimeSlot& slot, float duration, float deltaTime )
{
	slot.travel = 0.f;
	if( !slot.started )
	{
		slot.started = true;
		return;
	}
	const float timeDelta = deltaTime * slot.speed;
	if( slot.loop )
	{
		slot.travel = duration > 0.f ? timeDelta : 0.f;
		slot.time = ToLocalTime( slot.time + timeDelta, duration, true );
	}
	else
	{
		const float time = std::clamp( slot.time + timeDelta, 0.f, duration );
		slot.travel = time - slot.time;
		slot.time = time;
	}
	slot.elapsed += deltaTime;
	if( slot.stopping && slot.stopRate > 0.f )
	{
		slot.stopProgress = std::min( slot.stopProgress + deltaTime * slot.stopRate, 1.f );
		slot.stopWeight = slot.stopStartWeight * ( 1.f - EvaluateBlendCurve( slot.stopCurve, slot.stopProgress ) );
	}
}

// Returns the weight of a runtime animation over the pose input of its node
float GetRuntimeSlotWeight( const detail::RuntimeSlot& slot, float duration )
{
	if( slot.ended )
	{
		return 0.f;
	}
	float weight = slot.blendInTime > 0.f ? EvaluateBlendCurve( slot.blendInCurve, slot.elapsed / slot.blendInTime ) : 1.f;
	if( !slot.loop && slot.blendOutTime > 0.f && slot.speed != 0.f )
	{
		// Fades out so that it reaches 0 at the end
		const float remaining = ( slot.speed > 0.f ? duration - slot.time : slot.time ) / std::abs( slot.speed );
		const float progress = 1.f - Clamp01( remaining / slot.blendOutTime );
		weight = std::min( weight, 1.f - EvaluateBlendCurve( slot.blendOutCurve, progress ) );
	}
	return slot.stopping ? std::min( weight, slot.stopWeight ) : weight;
}

}

// Advances the runtime animations and decides their weights over the pose inputs of their nodes
void detail::AnimationNetworkInstanceImpl::AdvanceRuntimeAnimations( float deltaTime )
{
	for( auto& node : m_runtimeNodes )
	{
		for( uint32_t i = 0; i < node.slotCount; ++i )
		{
			auto& slot = *( node.slots.data() + i );
			const float duration = GetRuntimeData( *slot.animation ).duration;
			MoveRuntimeSlot( slot, duration, deltaTime );
			slot.ended = !slot.loop && ( slot.speed > 0.f ? slot.time >= duration : slot.speed < 0.f && slot.time <= 0.f );
			slot.weight = GetRuntimeSlotWeight( slot, duration );
		}
	}
}

// Releases the animations that have faded out, once their events are reported
void detail::AnimationNetworkInstanceImpl::ReleaseRuntimeSlots()
{
	for( auto& node : m_runtimeNodes )
	{
		for( uint32_t i = node.slotCount; i-- > 0; )
		{
			const auto& slot = *( node.slots.data() + i );
			if( slot.weight <= 0.f && ( slot.ended || slot.stopping ) )
			{
				// Its ranges were left when its weight reached 0
				auto& freed = *( node.slots.data() + i );
				freed.animation.reset();
				for( uint32_t j = i; j + 1 < node.slotCount; ++j )
				{
					std::swap( *( node.slots.data() + j ), *( node.slots.data() + j + 1 ) );
				}
				--node.slotCount;
			}
		}
	}
	m_droppedRuntimeAnimations.clear();
}

// The input of a RuntimeAnimation node contributes where the animations don't cover it. Animations that animate the
// whole pose hide the input by their weight; the others only replace a part of it, so the input keeps its weight for
// the markers of its animations.
void detail::AnimationNetworkInstanceImpl::MarkRuntimeAnimationInputs( uint32_t opIndex, bool needed )
{
	const auto& op = m_compiled->poseOps[opIndex];
	auto& node = m_runtimeNodes[op.data];
	float visible = needed ? m_opWeights[opIndex] : 0.f;
	bool hidden = false;
	for( uint32_t i = node.slotCount; i-- > 0; )
	{
		auto& slot = *( node.slots.data() + i );
		slot.poseWeight = visible * slot.weight;
		if( CoversPose( slot ) )
		{
			visible *= 1.f - slot.weight;
			hidden = hidden || slot.weight >= 1.f;
		}
	}
	if( needed && !hidden )
	{
		MarkOpInput( opIndex, 0, visible );
	}
}

bool detail::AnimationNetworkInstanceImpl::RuntimeAnimationCycles( uint32_t opIndex )
{
	// Runtime animations never finish a cycle of the network
	return InputCycles( m_compiled->poseOps[opIndex].inputs[0] );
}

void detail::AnimationNetworkInstanceImpl::ExecuteRuntimeAnimation( uint32_t opIndex )
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	auto& node = m_runtimeNodes[op.data];
	bool playing = false;
	bool hidden = false;
	for( uint32_t i = 0; i < node.slotCount; ++i )
	{
		const auto& slot = *( node.slots.data() + i );
		playing = playing || slot.weight > 0.f;
		hidden = hidden || ( slot.weight >= 1.f && CoversPose( slot ) );
	}
	if( !playing )
	{
		PassThrough( opIndex, op.inputs[0] );
		return;
	}
	// A hidden input isn't evaluated; the animations replace all of the rest pose instead
	const auto baseSlot = hidden ? detail::REST_POSE_SLOT : m_opOutputs[op.inputs[0]];
	auto* output = GetPoseSlot( op.outputSlot );
	auto* curves = GetCurveSlot( op.outputSlot );
	const auto* baseTransforms = GetSlotTransforms( baseSlot );
	if( baseTransforms != nullptr )
	{
		std::copy( baseTransforms, baseTransforms + compiled.boneCount, output );
	}
	const auto* baseCurves = GetSlotCurves( baseSlot );
	std::copy( baseCurves, baseCurves + m_scalarCurveCount, curves );
	// The newer animations cover the older ones
	for( uint32_t i = 0; i < node.slotCount; ++i )
	{
		auto& slot = *( node.slots.data() + i );
		if( slot.weight > 0.f )
		{
			ApplyRuntimeSlot( slot, slot.weight, output, curves );
		}
	}
	m_opOutputs[opIndex] = op.outputSlot;
}

// Blends the bones and scalar curves a runtime animation animates towards their values in the animation
void detail::AnimationNetworkInstanceImpl::ApplyRuntimeSlot( detail::RuntimeSlot& slot, float weight, Transform* output, float* curves )
{
	const auto& data = GetRuntimeData( *slot.animation );
	const float time = slot.time;
	for( size_t i = 0; i < data.floatCurves.size(); ++i )
	{
		const auto& curve = data.floatCurves[i];
		const float value = detail::SampleCurve( curve.knots, curve.values, curve.interpolation, time, slot.floatCurveCaches[i] );
		auto& target = curves[curve.bone];
		target += ( value - target ) * weight;
	}
	for( size_t i = 0; i < data.extraFloatCurves.size(); ++i )
	{
		const auto& curve = data.extraFloatCurves[i];
		const float value = detail::SampleCurve( curve.knots, curve.values, curve.interpolation, time, slot.extraFloatCurveCaches[i] );
		auto& target = curves[slot.extraCurveIndices[curve.bone]];
		target += ( value - target ) * weight;
	}
	for( size_t i = 0; i < data.vectorCurves.size(); ++i )
	{
		const auto& curve = data.vectorCurves[i];
		const auto value = detail::SampleCurve( curve.knots, curve.values, curve.interpolation, time, slot.vectorCaches[i] );
		auto& transform = output[curve.bone];
		auto& target = curve.scale ? transform.scale : transform.position;
		target = target + ( value - target ) * weight;
	}
	for( size_t i = 0; i < data.quaternionCurves.size(); ++i )
	{
		const auto& curve = data.quaternionCurves[i];
		const auto value = detail::SampleQuaternionCurve( curve.knots, curve.values, curve.interpolation, time, slot.quaternionCaches[i] );
		auto& rotation = output[curve.bone].rotation;
		rotation = Slerp( rotation, value, weight );
	}
}

uint32_t detail::AnimationNetworkInstanceImpl::GetSwitchSelection( uint32_t opIndex ) const
{
	const auto& op = m_compiled->poseOps[opIndex];
	const float value = m_floats[op.floatSlot];
	// Selector values are truncated: [0, 1) selects the first input, [1, 2) the second and so on
	if( !( value > 0.f ) )
	{
		return 0;
	}
	return static_cast<uint32_t>( std::min( value, static_cast<float>( op.inputCount - 1 ) ) );
}

void detail::AnimationNetworkInstanceImpl::Reroll( uint32_t randomSwitchIndex )
{
	const auto& info = m_compiled->randomSwitches[randomSwitchIndex];
	const float value = static_cast<float>( NextRandom() >> RANDOM_SHIFT ) * RANDOM_SCALE;
	const auto* thresholds = m_compiled->randomThresholds + info.firstThreshold;
	const auto* selected = std::upper_bound( thresholds, thresholds + info.inputCount, value );
	m_randomStates[randomSwitchIndex].selected = std::min( static_cast<uint32_t>( selected - thresholds ), info.inputCount - 1 );
}

detail::SampleEventState* detail::AnimationNetworkInstanceImpl::GetEventState( uint32_t sampleIndex ) const
{
	if( m_sampleEvents == nullptr || m_compiled->samples[sampleIndex].markerSet == can::NO_INDEX )
	{
		return nullptr;
	}
	return m_sampleEvents + sampleIndex;
}

// Prepares the samples with markers for recording how far their playheads move in the update
void detail::AnimationNetworkInstanceImpl::BeginEventTracking()
{
	for( uint32_t i = 0; i < m_compiled->sampleCount; ++i )
	{
		if( auto* events = GetEventState( i ) )
		{
			events->travel = 0.f;
			events->flags &= static_cast<uint8_t>( ~detail::EVENT_RESTARTED );
			// The distance moved by samples driven by their time input is estimated from the times
			if( m_compiled->samples[i].timeConnected )
			{
				events->flags &= static_cast<uint8_t>( ~detail::EVENT_EXACT_TRAVEL );
			}
			else
			{
				events->flags |= detail::EVENT_EXACT_TRAVEL;
			}
		}
	}
}

void detail::AnimationNetworkInstanceImpl::CollectEvents()
{
	if( m_sampleEvents != nullptr )
	{
		for( uint32_t i = 0; i < m_compiled->sampleCount; ++i )
		{
			if( GetEventState( i ) != nullptr )
			{
				CollectSampleEvents( i );
			}
		}
	}
	CollectRuntimeEvents();
}

detail::EventSource detail::AnimationNetworkInstanceImpl::GetSampleEventSource( uint32_t sampleIndex )
{
	const auto& compiled = *m_compiled;
	const auto& sample = compiled.samples[sampleIndex];
	const auto& set = compiled.markerSets[sample.markerSet];
	detail::EventSource source;
	source.markers = compiled.markers + set.firstMarker;
	source.markerCount = set.markerCount;
	source.ranges = compiled.ranges + set.firstRange;
	source.rangeCount = set.rangeCount;
	source.firstMarker = set.firstMarker;
	source.firstRange = set.firstRange;
	source.held = m_rangeStates + sample.firstRangeState;
	source.duration = sample.duration;
	source.loop = m_floats[sample.loopSlot] != 0.f && sample.duration > 0.f;
	source.weight = m_opWeights[sample.poseOp];
	return source;
}

detail::EventSource detail::AnimationNetworkInstanceImpl::GetRuntimeEventSource( const detail::CompiledNetwork& compiled, detail::RuntimeSlot& slot )
{
	const auto& data = GetRuntimeData( *slot.animation );
	detail::EventSource source;
	if( data.compiledMarkerSet != can::NO_INDEX )
	{
		const auto& set = compiled.markerSets[data.compiledMarkerSet];
		source.markers = compiled.markers + set.firstMarker;
		source.markerCount = set.markerCount;
		source.ranges = compiled.ranges + set.firstRange;
		source.rangeCount = set.rangeCount;
		source.firstMarker = set.firstMarker;
		source.firstRange = set.firstRange;
	}
	else
	{
		source.markers = data.markerInfos.data();
		source.markerCount = static_cast<uint32_t>( data.markerInfos.size() );
		source.ranges = data.rangeInfos.data();
		source.rangeCount = static_cast<uint32_t>( data.rangeInfos.size() );
		source.runtime = &data;
	}
	source.held = slot.held.data();
	source.duration = data.duration;
	source.loop = slot.loop && data.duration > 0.f;
	source.weight = slot.poseWeight;
	return source;
}

// Collects the markers a sample crossed and the ranges it entered and left in the update. Samples that don't
// contribute to the pose are outside all ranges and cross no markers.
void detail::AnimationNetworkInstanceImpl::CollectSampleEvents( uint32_t sampleIndex )
{
	const auto& sample = m_compiled->samples[sampleIndex];
	auto& events = m_sampleEvents[sampleIndex];
	const auto source = GetSampleEventSource( sampleIndex );
	const float previous = events.time;
	const float current = GetSampleTime( sampleIndex );
	const bool loop = source.loop;
	const bool active = source.weight > 0.f;
	const bool wasActive = ( events.flags & detail::EVENT_ACTIVE ) != 0;
	const bool restarted = ( events.flags & detail::EVENT_RESTARTED ) != 0;
	const bool restartPending = ( events.flags & detail::EVENT_RESTART_PENDING ) != 0;
	// Distance moved from the previous time to a time, unless the sample restarted
	const auto travel = [&events, previous, &sample, loop]( float to ) { return ( events.flags & detail::EVENT_EXACT_TRAVEL ) != 0 ? events.travel : EstimateTravel( previous, to, sample.duration, loop ); };
	const auto firstEvent = m_collectedEvents.size();

	if( wasActive && active )
	{
		// Ranges ended by EndAllRanges begin again
		JoinRanges( source, previous, 0.f );
		WalkMarkers( source, previous, travel( restarted ? events.restartTime : current ), false, 0.f, 1.f );
		if( restarted )
		{
			ReleaseRanges( source, 1.f );
			WalkMarkers( source, 0.f, current, true, 1.f, 0.f );
		}
	}
	else if( wasActive )
	{
		// The sample left its ranges at its time in the last update
		ReleaseRanges( source, 0.f );
	}
	else if( active && restarted )
	{
		WalkMarkers( source, 0.f, current, true, 1.f, 0.f );
	}
	else if( active && restartPending )
	{
		WalkMarkers( source, previous, travel( current ), true, 0.f, 1.f );
	}
	else if( active )
	{
		JoinRanges( source, current, 1.f );
	}
	NumberMarkerCrossings( firstEvent );

	// A restart the sample doesn't play from stays pending until the sample moves
	const bool keepPending = !active && ( restarted || ( restartPending && current == 0.f ) );
	events.time = current;
	events.flags = static_cast<uint8_t>( ( active ? detail::EVENT_ACTIVE : 0 ) | ( keepPending ? detail::EVENT_RESTART_PENDING : 0 ) );
}

// Collects the events of the runtime animations with markers, like CollectSampleEvents. Runtime animations move by
// their own speed only, so the distance they moved is exact.
void detail::AnimationNetworkInstanceImpl::CollectRuntimeEvents()
{
	for( auto& node : m_runtimeNodes )
	{
		for( uint32_t i = 0; i < node.slotCount; ++i )
		{
			auto& slot = *( node.slots.data() + i );
			if( !GetRuntimeData( *slot.animation ).markers )
			{
				continue;
			}
			const auto source = GetRuntimeEventSource( *m_compiled, slot );
			const float previous = slot.eventTime;
			const bool active = source.weight > 0.f;
			const bool wasActive = ( slot.eventFlags & detail::RUNTIME_EVENT_ACTIVE ) != 0;
			const bool startPending = ( slot.eventFlags & detail::RUNTIME_EVENT_START_PENDING ) != 0;
			const auto firstEvent = m_collectedEvents.size();
			if( wasActive && active )
			{
				JoinRanges( source, previous, 0.f );
				WalkMarkers( source, previous, slot.travel, false, 0.f, 1.f );
			}
			else if( wasActive )
			{
				ReleaseRanges( source, 0.f );
			}
			else if( active && startPending )
			{
				// Animations can start inside their ranges
				JoinRanges( source, previous, 0.f );
				WalkMarkers( source, previous, slot.travel, true, 0.f, 1.f );
			}
			else if( active )
			{
				JoinRanges( source, slot.time, 1.f );
			}
			NumberMarkerCrossings( firstEvent );
			// The start stays pending until the animation moves
			const bool keepPending = !active && startPending && slot.travel == 0.f;
			slot.eventTime = slot.time;
			slot.eventFlags = static_cast<uint8_t>( ( active ? detail::RUNTIME_EVENT_ACTIVE : 0 ) | ( keepPending ? detail::RUNTIME_EVENT_START_PENDING : 0 ) );
		}
	}
}

// Numbers the crossings of each marker among the events collected for a sample, so that crossings of the same marker by
// different samples are merged by number
void detail::AnimationNetworkInstanceImpl::NumberMarkerCrossings( size_t firstEvent )
{
	const auto first = m_collectedEvents.begin() + static_cast<std::ptrdiff_t>( firstEvent );
	for( auto it = first; it != m_collectedEvents.end(); ++it )
	{
		const auto index = it->index;
		const auto* runtime = it->runtime;
		const auto sameMarker = [index, runtime]( const detail::EventRecord& other ) { return other.kind == detail::EventKind::Marker && other.index == index && other.runtime == runtime; };
		if( it->kind == detail::EventKind::Marker )
		{
			it->occurrence = static_cast<uint32_t>( std::count_if( first, it, sameMarker ) );
		}
	}
}

// Collects the markers an animation crosses when its playhead moves by a distance from a start time, and the ranges it
// enters and leaves. Looping animations are walked in unwrapped time, where cycle k covers [k * duration, (k + 1) *
// duration]. A closed start crosses the markers and enters the ranges at the start time. Events get the fraction
// fractionOffset + fractionScale * (part of the distance moved).
void detail::AnimationNetworkInstanceImpl::WalkMarkers( const detail::EventSource& source, float start, float distance, bool closedStart, float fractionOffset, float fractionScale )
{
	detail::MarkerWalk walk;
	walk.start = start;
	walk.closedStart = closedStart;
	walk.fractionOffset = fractionOffset;
	walk.fractionScale = fractionScale;
	walk.distance = distance;
	if( source.loop )
	{
		walk.cycle = source.duration;
		const float maxDistance = MAX_EVENT_CYCLES * walk.cycle;
		walk.distance = std::clamp( distance, -maxDistance, maxDistance );
	}
	if( !std::isfinite( walk.distance ) || ( walk.distance == 0.f && !closedStart ) )
	{
		return;
	}
	walk.end = start + walk.distance;
	walk.forward = walk.distance >= 0.f;
	if( source.loop )
	{
		walk.firstCycle = static_cast<int>( std::floor( std::min( start, walk.end ) / walk.cycle ) ) - 1;
		walk.lastCycle = static_cast<int>( std::floor( std::max( start, walk.end ) / walk.cycle ) );
		walk.startCycle = static_cast<int>( std::floor( start / walk.cycle ) );
	}
	CollectCrossedMarkers( source, walk );
	CollectCrossedRanges( source, walk );
}

void detail::AnimationNetworkInstanceImpl::CollectCrossedMarkers( const detail::EventSource& source, const detail::MarkerWalk& walk )
{
	for( int step = 0; step < walk.GetCycleCount(); ++step )
	{
		const int k = walk.GetCycle( step );
		for( uint32_t m = 0; m < source.markerCount; ++m )
		{
			const auto index = walk.forward ? m : source.markerCount - 1 - m;
			const float position = walk.GetPosition( source.markers[index].time, k );
			if( walk.Reaches( position, k ) )
			{
				detail::EventRecord event;
				event.kind = detail::EventKind::Marker;
				event.index = source.firstMarker + index;
				event.runtime = source.runtime;
				event.fraction = walk.GetFraction( position );
				event.weight = source.weight;
				m_collectedEvents.push_back( event );
			}
		}
	}
}

void detail::AnimationNetworkInstanceImpl::CollectCrossedRanges( const detail::EventSource& source, const detail::MarkerWalk& walk )
{
	for( uint32_t r = 0; r < source.rangeCount; ++r )
	{
		const auto& range = source.ranges[r];
		if( walk.cycle > 0.f && range.beginTime <= 0.f && range.endTime >= walk.cycle )
		{
			// A range covering the whole looping animation contains every time
			SetRangeHeld( source, r, true, walk.GetFraction( walk.start ) );
			continue;
		}
		for( int step = 0; step < walk.GetCycleCount(); ++step )
		{
			const int k = walk.GetCycle( step );
			// The boundary where playback enters the range and the one where it leaves it
			const float entry = walk.GetPosition( walk.forward ? range.beginTime : range.endTime, k );
			const float exit = walk.GetPosition( walk.forward ? range.endTime : range.beginTime, k );
			if( walk.Reaches( entry, k ) )
			{
				SetRangeHeld( source, r, true, walk.GetFraction( entry ) );
			}
			if( walk.PassesBeyond( exit ) )
			{
				SetRangeHeld( source, r, false, walk.GetFraction( exit ) );
			}
		}
	}
}

// Enters the ranges of an animation that contain a time
void detail::AnimationNetworkInstanceImpl::JoinRanges( const detail::EventSource& source, float time, float fraction )
{
	for( uint32_t r = 0; r < source.rangeCount; ++r )
	{
		const auto& range = source.ranges[r];
		if( time >= range.beginTime && time <= range.endTime )
		{
			SetRangeHeld( source, r, true, fraction );
		}
	}
}

// Leaves all ranges of an animation
void detail::AnimationNetworkInstanceImpl::ReleaseRanges( const detail::EventSource& source, float fraction )
{
	for( uint32_t r = 0; r < source.rangeCount; ++r )
	{
		SetRangeHeld( source, r, false, fraction );
	}
}

// Records that an animation entered or left one of its ranges, if that changes whether it is inside
void detail::AnimationNetworkInstanceImpl::SetRangeHeld( const detail::EventSource& source, uint32_t rangeIndex, bool held, float fraction )
{
	auto& state = source.held[rangeIndex];
	if( ( state != 0 ) == held )
	{
		return;
	}
	state = held ? 1 : 0;
	detail::EventRecord event;
	event.kind = held ? detail::EventKind::Enter : detail::EventKind::Leave;
	event.index = source.firstRange + rangeIndex;
	event.runtime = source.runtime;
	event.fraction = fraction;
	m_collectedEvents.push_back( event );
}

// Number of samples and runtime animations inside the range of an Enter or Leave event
uint32_t& detail::AnimationNetworkInstanceImpl::GetRangeCount( const detail::EventRecord& event )
{
	if( event.runtime == nullptr )
	{
		return m_rangeCounts[event.index];
	}
	const auto key = std::make_pair( event.runtime, event.index );
	const auto it = std::find_if( m_runtimeRangeCounts.begin(), m_runtimeRangeCounts.end(), [&key]( const auto& entry ) { return entry.first == key; } );
	if( it != m_runtimeRangeCounts.end() )
	{
		return it->second;
	}
	m_runtimeRangeCounts.emplace_back( key, 0 );
	return m_runtimeRangeCounts.back().second;
}

// Turns the collected events into the events listeners receive, in the order they happened: crossings of the same
// marker are merged, and a range begins when the first animation enters it and ends when the last one leaves it
void detail::AnimationNetworkInstanceImpl::ApplyEvents()
{
	m_events.clear();
	std::stable_sort( m_collectedEvents.begin(), m_collectedEvents.end(), []( const detail::EventRecord& a, const detail::EventRecord& b ) { return a.fraction < b.fraction; } );
	for( const auto& event : m_collectedEvents )
	{
		switch( event.kind )
		{
		case detail::EventKind::Marker: {
			auto merged = std::find_if( m_events.begin(), m_events.end(), [&event]( const detail::EventRecord& other ) { return other.kind == detail::EventKind::Marker && other.index == event.index && other.runtime == event.runtime && other.occurrence == event.occurrence; } );
			if( merged != m_events.end() )
			{
				merged->weight += event.weight;
			}
			else
			{
				m_events.push_back( event );
			}
			break;
		}
		case detail::EventKind::Enter:
			if( GetRangeCount( event )++ == 0 )
			{
				m_events.push_back( event );
				m_events.back().kind = detail::EventKind::RangeBegin;
			}
			break;
		case detail::EventKind::Leave:
			if( --GetRangeCount( event ) == 0 )
			{
				m_events.push_back( event );
				m_events.back().kind = detail::EventKind::RangeEnd;
			}
			break;
		case detail::EventKind::RangeBegin:
		case detail::EventKind::RangeEnd:
			break;
		}
	}
	// Ranges nobody is inside are forgotten, so that no count outlives its runtime animation
	m_runtimeRangeCounts.erase( std::remove_if( m_runtimeRangeCounts.begin(), m_runtimeRangeCounts.end(), []( const auto& entry ) { return entry.second == 0; } ), m_runtimeRangeCounts.end() );
}

void detail::AnimationNetworkInstanceImpl::DispatchEvents()
{
	if( m_events.empty() || m_listeners.empty() )
	{
		return;
	}
	const auto& compiled = *m_compiled;
	m_dispatching = true;
	for( const auto& event : m_events )
	{
		const auto* runtime = event.runtime;
		AnimationMarkerEvent markerEvent;
		AnimationMarkerRangeEvent rangeEvent;
		if( event.kind == detail::EventKind::Marker )
		{
			const auto& info = runtime ? runtime->markerInfos[event.index] : compiled.markers[event.index];
			markerEvent.name = ToStdStringView( info.marker->name );
			markerEvent.stringArgument = ToStdStringView( info.marker->stringArgument );
			markerEvent.numericArgument = info.marker->numericArgument;
			markerEvent.time = info.time;
			markerEvent.weight = event.weight;
		}
		else
		{
			const auto& info = runtime ? runtime->rangeInfos[event.index] : compiled.ranges[event.index];
			rangeEvent.name = ToStdStringView( info.range->name );
			rangeEvent.stringArgument = ToStdStringView( info.range->stringArgument );
			rangeEvent.numericArgument = info.range->numericArgument;
			rangeEvent.beginTime = info.beginTime;
			rangeEvent.endTime = info.endTime;
		}
		// Listeners added by listeners are called from the next event on; the vector may grow during the calls
		const auto count = m_listeners.size();
		for( size_t i = 0; i < count; ++i )
		{
			const auto* listener = m_listeners[i].get();
			if( listener->removed || listener->kind != event.kind )
			{
				continue;
			}
			if( event.kind == detail::EventKind::Marker )
			{
				listener->onMarker( markerEvent );
			}
			else
			{
				listener->onRange( rangeEvent );
			}
		}
	}
	m_dispatching = false;
	m_listeners.erase( std::remove_if( m_listeners.begin(), m_listeners.end(), []( const auto& listener ) { return listener->removed; } ), m_listeners.end() );
}

void detail::AnimationNetworkInstanceImpl::EndAllRanges()
{
	if( !IsValid() || m_dispatching )
	{
		return;
	}
	m_collectedEvents.clear();
	if( m_sampleEvents != nullptr )
	{
		for( uint32_t i = 0; i < m_compiled->sampleCount; ++i )
		{
			if( GetEventState( i ) != nullptr )
			{
				ReleaseRanges( GetSampleEventSource( i ), 0.f );
			}
		}
	}
	for( auto& node : m_runtimeNodes )
	{
		for( uint32_t i = 0; i < node.slotCount; ++i )
		{
			auto& slot = *( node.slots.data() + i );
			if( GetRuntimeData( *slot.animation ).markers )
			{
				ReleaseRanges( GetRuntimeEventSource( *m_compiled, slot ), 0.f );
			}
		}
	}
	ApplyEvents();
	DispatchEvents();
}

AnimationNetworkInstance::ListenerId detail::AnimationNetworkInstanceImpl::AddListener( detail::EventKind kind, MarkerListener markerListener, RangeListener rangeListener )
{
	auto listener = std::make_unique<detail::EventListener>();
	listener->id = m_nextListenerId++;
	listener->kind = kind;
	listener->onMarker = std::move( markerListener );
	listener->onRange = std::move( rangeListener );
	const auto id = listener->id;
	m_listeners.push_back( std::move( listener ) );
	return id;
}

bool detail::AnimationNetworkInstanceImpl::RemoveListener( detail::EventKind kind, ListenerId id )
{
	const auto it = std::find_if( m_listeners.begin(), m_listeners.end(), [kind, id]( const auto& listener ) { return listener->id == id && listener->kind == kind && !listener->removed; } );
	if( it == m_listeners.end() )
	{
		return false;
	}
	if( m_dispatching )
	{
		// Erased once the listeners are called
		( *it )->removed = true;
	}
	else
	{
		m_listeners.erase( it );
	}
	return true;
}

AnimationNetworkInstance::ListenerId detail::AnimationNetworkInstanceImpl::AddMarkerListener( MarkerListener listener )
{
	return AddListener( detail::EventKind::Marker, std::move( listener ), {} );
}

bool detail::AnimationNetworkInstanceImpl::RemoveMarkerListener( ListenerId id )
{
	return RemoveListener( detail::EventKind::Marker, id );
}

AnimationNetworkInstance::ListenerId detail::AnimationNetworkInstanceImpl::AddRangeBeginListener( RangeListener listener )
{
	return AddListener( detail::EventKind::RangeBegin, {}, std::move( listener ) );
}

bool detail::AnimationNetworkInstanceImpl::RemoveRangeBeginListener( ListenerId id )
{
	return RemoveListener( detail::EventKind::RangeBegin, id );
}

AnimationNetworkInstance::ListenerId detail::AnimationNetworkInstanceImpl::AddRangeEndListener( RangeListener listener )
{
	return AddListener( detail::EventKind::RangeEnd, {}, std::move( listener ) );
}

bool detail::AnimationNetworkInstanceImpl::RemoveRangeEndListener( ListenerId id )
{
	return RemoveListener( detail::EventKind::RangeEnd, id );
}

uint32_t detail::AnimationNetworkInstanceImpl::NextRandom()
{
	// xorshift32
	constexpr uint32_t shiftA = 13;
	constexpr uint32_t shiftB = 17;
	constexpr uint32_t shiftC = 5;
	m_random ^= m_random << shiftA;
	m_random ^= m_random >> shiftB;
	m_random ^= m_random << shiftC;
	return m_random;
}

void detail::AnimationNetworkInstanceImpl::RecordDebugData()
{
	if( m_debug == nullptr && IsValid() )
	{
		const auto& compiled = *m_compiled;
		m_debug = std::make_unique<detail::DebugData>();
		m_debug->linkWeights.resize( compiled.debugLinks.size() );
		m_debug->linkEvaluated.resize( compiled.debugLinks.size() );
		m_debug->edgeWeights.resize( compiled.debugEdges.size() );
		m_debug->edgeEvaluated.resize( compiled.debugEdges.size() );
		m_debug->machines.resize( compiled.stateMachineCount );
	}
}

AnimationNetworkInstance::AnimationNetworkInstance( const AnimationNetwork& network, uint32_t seed ) :
	m_impl( std::make_unique<detail::AnimationNetworkInstanceImpl>( network, seed ) )
{
}

AnimationNetworkInstance::~AnimationNetworkInstance() = default;

AnimationNetworkInstance::AnimationNetworkInstance( AnimationNetworkInstance&& ) noexcept = default;

AnimationNetworkInstance& AnimationNetworkInstance::operator=( AnimationNetworkInstance&& ) noexcept = default;

bool AnimationNetworkInstance::IsValid() const
{
	return m_impl != nullptr && m_impl->IsValid();
}

uint32_t AnimationNetworkInstance::FindParameter( std::string_view name ) const
{
	return m_impl != nullptr ? m_impl->FindParameter( name ) : INVALID_PARAMETER;
}

void AnimationNetworkInstance::SetParameter( uint32_t index, float value )
{
	if( m_impl != nullptr )
	{
		m_impl->SetParameter( index, value );
	}
}

float AnimationNetworkInstance::GetParameter( uint32_t index ) const
{
	return m_impl != nullptr ? m_impl->GetParameter( index ) : 0.f;
}

uint32_t AnimationNetworkInstance::FindSignal( std::string_view name ) const
{
	return m_impl != nullptr ? m_impl->FindSignal( name ) : INVALID_SIGNAL;
}

void AnimationNetworkInstance::TriggerSignal( uint32_t index, float argument0, float argument1, float argument2 )
{
	if( m_impl != nullptr )
	{
		m_impl->TriggerSignal( index, argument0, argument1, argument2 );
	}
}

void AnimationNetworkInstance::Update( float deltaTime )
{
	if( m_impl != nullptr )
	{
		m_impl->Update( deltaTime );
	}
}

bool AnimationNetworkInstance::Evaluate()
{
	return m_impl != nullptr ? m_impl->Evaluate() : false;
}

float AnimationNetworkInstance::GetTime() const
{
	return m_impl != nullptr ? m_impl->GetTime() : 0.f;
}

uint32_t AnimationNetworkInstance::GetBoneCount() const
{
	return m_impl != nullptr ? m_impl->GetBoneCount() : 0;
}

const Transform* AnimationNetworkInstance::GetLocalTransforms() const
{
	return m_impl != nullptr ? m_impl->GetLocalTransforms() : nullptr;
}

void AnimationNetworkInstance::GetPose( SkeletonPose& pose ) const
{
	if( m_impl != nullptr )
	{
		m_impl->GetPose( pose );
	}
}

uint32_t AnimationNetworkInstance::GetScalarCurveCount() const
{
	return m_impl != nullptr ? m_impl->GetScalarCurveCount() : 0;
}

std::string_view AnimationNetworkInstance::GetScalarCurveName( uint32_t index ) const
{
	return m_impl != nullptr ? m_impl->GetScalarCurveName( index ) : std::string_view();
}

AnimationChannelTargetType AnimationNetworkInstance::GetScalarCurveType( uint32_t index ) const
{
	return m_impl != nullptr ? m_impl->GetScalarCurveType( index ) : AnimationChannelTargetType::Other;
}

const float* AnimationNetworkInstance::GetScalarCurveValues() const
{
	return m_impl != nullptr ? m_impl->GetScalarCurveValues() : nullptr;
}

AnimationNetworkInstance::ListenerId AnimationNetworkInstance::AddMarkerListener( MarkerListener listener )
{
	return m_impl != nullptr ? m_impl->AddMarkerListener( std::move( listener ) ) : 0;
}

uint32_t AnimationNetworkInstance::FindRuntimeAnimationNode( std::string_view name ) const
{
	return m_impl != nullptr ? m_impl->FindRuntimeAnimationNode( name ) : INVALID_RUNTIME_NODE;
}

bool AnimationNetworkInstance::PlayRuntimeAnimation( uint32_t node, const std::shared_ptr<const RuntimeAnimation>& animation, const RuntimeAnimationSettings& settings )
{
	return m_impl != nullptr ? m_impl->PlayRuntimeAnimation( node, animation, settings ) : false;
}

bool AnimationNetworkInstance::StopRuntimeAnimation( uint32_t node, float blendOutTime )
{
	return m_impl != nullptr ? m_impl->StopRuntimeAnimation( node, blendOutTime ) : false;
}

bool AnimationNetworkInstance::StopRuntimeAnimation( uint32_t node )
{
	return m_impl != nullptr ? m_impl->StopRuntimeAnimation( node ) : false;
}

bool AnimationNetworkInstance::IsRuntimeAnimationPlaying( uint32_t node ) const
{
	return m_impl != nullptr ? m_impl->IsRuntimeAnimationPlaying( node ) : false;
}

bool AnimationNetworkInstance::RemoveMarkerListener( ListenerId id )
{
	return m_impl != nullptr ? m_impl->RemoveMarkerListener( id ) : false;
}

AnimationNetworkInstance::ListenerId AnimationNetworkInstance::AddRangeBeginListener( RangeListener listener )
{
	return m_impl != nullptr ? m_impl->AddRangeBeginListener( std::move( listener ) ) : 0;
}

bool AnimationNetworkInstance::RemoveRangeBeginListener( ListenerId id )
{
	return m_impl != nullptr ? m_impl->RemoveRangeBeginListener( id ) : false;
}

AnimationNetworkInstance::ListenerId AnimationNetworkInstance::AddRangeEndListener( RangeListener listener )
{
	return m_impl != nullptr ? m_impl->AddRangeEndListener( std::move( listener ) ) : 0;
}

bool AnimationNetworkInstance::RemoveRangeEndListener( ListenerId id )
{
	return m_impl != nullptr ? m_impl->RemoveRangeEndListener( id ) : false;
}

void AnimationNetworkInstance::EndAllRanges()
{
	if( m_impl != nullptr )
	{
		m_impl->EndAllRanges();
	}
}

AnimationNetworkDebugView AnimationNetworkInstance::GetDebugView()
{
	if( m_impl != nullptr )
	{
		m_impl->RecordDebugData();
	}
	return AnimationNetworkDebugView( m_impl.get() );
}

bool AnimationNetworkDebugView::IsValid() const
{
	return m_impl != nullptr && m_impl->IsValid();
}

uint32_t AnimationNetworkDebugView::GetCurrentState( uint32_t graphIndex, uint32_t nodeIndex ) const
{
	if( !IsValid() )
	{
		return INVALID_STATE;
	}
	const auto& compiled = *m_impl->m_compiled;
	for( uint32_t m = 0; m < compiled.stateMachineCount; ++m )
	{
		const auto& machine = compiled.stateMachines[m];
		if( machine.graph == graphIndex && machine.node == nodeIndex )
		{
			const auto& state = m_impl->m_stateMachineStates[m];
			if( state.layerCount == 0 )
			{
				return INVALID_STATE;
			}
			return m_impl->m_stateMachineLayers[static_cast<size_t>( m ) * detail::MAX_STATE_MACHINE_LAYERS + state.layerCount - 1].state;
		}
	}
	return INVALID_STATE;
}

bool AnimationNetworkDebugView::HasData() const
{
	return IsValid() && m_impl->m_debug != nullptr && m_impl->m_debug->recorded;
}

AnimationNetworkDebugView::InputWeight AnimationNetworkDebugView::GetInputWeight( uint32_t graphIndex, uint32_t nodeIndex, uint32_t socket ) const
{
	if( !HasData() )
	{
		return {};
	}
	const auto& edges = m_impl->m_compiled->debugEdges;
	const detail::DebugEdge key = { graphIndex, nodeIndex, socket };
	const auto it = std::lower_bound( edges.begin(), edges.end(), key );
	if( it == edges.end() || !( *it == key ) )
	{
		return {};
	}
	const auto index = static_cast<size_t>( it - edges.begin() );
	const auto& debug = *m_impl->m_debug;
	return { debug.edgeWeights[index], debug.edgeEvaluated[index] != 0 };
}

bool AnimationNetworkDebugView::GetStateMachineState( uint32_t graphIndex, uint32_t nodeIndex, StateMachineState& state ) const
{
	static_assert( MAX_STATE_MACHINE_LAYERS == detail::MAX_STATE_MACHINE_LAYERS, "The public and internal layer limits must match" );
	if( !IsValid() || !m_impl->m_updated )
	{
		return false;
	}
	const auto& compiled = *m_impl->m_compiled;
	for( uint32_t m = 0; m < compiled.stateMachineCount; ++m )
	{
		const auto& machine = compiled.stateMachines[m];
		if( machine.graph != graphIndex || machine.node != nodeIndex )
		{
			continue;
		}
		const auto& machineState = m_impl->m_stateMachineStates[m];
		const auto* layers = m_impl->m_stateMachineLayers + static_cast<size_t>( m ) * detail::MAX_STATE_MACHINE_LAYERS;
		state = {};
		state.layerCount = machineState.layerCount;
		for( uint32_t i = 0; i < machineState.layerCount; ++i )
		{
			const auto& layer = layers[i];
			auto& target = *( state.layers.data() + i );
			target.state = layer.state;
			target.transition = layer.transition == can::NO_INDEX ? INVALID_TRANSITION : compiled.transitions[layer.transition].fileIndex;
			target.progress = layer.progress;
		}
		state.weight = machineState.active ? m_impl->m_opWeights[machine.poseOp] : 0.f;
		if( m_impl->m_debug != nullptr )
		{
			const auto& record = m_impl->m_debug->machines[m];
			state.lastTransition = record.lastTransition;
			state.transitionCount = record.transitionCount;
		}
		return true;
	}
	return false;
}

bool AnimationNetworkDebugView::IsSyncLeader( uint32_t graphIndex, uint32_t nodeIndex ) const
{
	if( !IsValid() )
	{
		return false;
	}
	const auto& compiled = *m_impl->m_compiled;
	for( uint32_t i = 0; i < compiled.sampleCount; ++i )
	{
		const auto& sample = compiled.samples[i];
		if( sample.graph == graphIndex && sample.node == nodeIndex )
		{
			return sample.syncGroup != can::NO_INDEX && m_impl->m_syncGroups[sample.syncGroup].leader == i;
		}
	}
	return false;
}

bool AnimationNetworkDebugView::GetBlend1DInput( uint32_t graphIndex, uint32_t nodeIndex, float& value, float& target ) const
{
	if( m_impl == nullptr )
	{
		return false;
	}
	const auto index = m_impl->FindBlendSpace( graphIndex, nodeIndex, 1 );
	if( index == can::NO_INDEX )
	{
		return false;
	}
	value = m_impl->m_blendSpaceStates[index].x;
	target = m_impl->m_blendSpaceStates[index].targetX;
	return true;
}

bool AnimationNetworkDebugView::GetBlend2DInput( uint32_t graphIndex, uint32_t nodeIndex, Blend2DInput& input ) const
{
	if( m_impl == nullptr )
	{
		return false;
	}
	const auto index = m_impl->FindBlendSpace( graphIndex, nodeIndex, 2 );
	if( index == can::NO_INDEX )
	{
		return false;
	}
	const auto& state = m_impl->m_blendSpaceStates[index];
	input = { state.x, state.y, state.targetX, state.targetY };
	return true;
}

bool AnimationNetworkDebugView::GetSampleState( uint32_t graphIndex, uint32_t nodeIndex, SampleState& state ) const
{
	if( !IsValid() || !m_impl->m_updated )
	{
		return false;
	}
	const auto& compiled = *m_impl->m_compiled;
	for( uint32_t i = 0; i < compiled.sampleCount; ++i )
	{
		const auto& sample = compiled.samples[i];
		if( sample.graph == graphIndex && sample.node == nodeIndex )
		{
			state.time = m_impl->GetSampleTime( i );
			state.weight = m_impl->m_opWeights[sample.poseOp];
			return true;
		}
	}
	return false;
}

bool AnimationNetworkDebugView::GetRuntimeAnimationState( uint32_t node, RuntimeAnimationState& state ) const
{
	const auto* runtime = m_impl == nullptr ? nullptr : m_impl->GetRuntimeNode( node );
	if( runtime == nullptr )
	{
		return false;
	}
	state = {};
	if( runtime->slotCount > 0 )
	{
		const auto& slot = *( runtime->slots.data() + runtime->slotCount - 1 );
		state.animation = slot.animation.get();
		state.time = slot.time;
		state.weight = slot.weight;
	}
	return true;
}
}
