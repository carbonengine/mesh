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

namespace cmf
{
namespace detail
{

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
	/** Index in CompiledNetwork::markers or ranges. */
	uint32_t index = 0;
	/** Index in CompiledNetwork::markerSets. */
	uint32_t set = 0;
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

}

namespace
{

constexpr uint8_t OP_NEEDED = 1;
constexpr uint8_t OP_CYCLED = 2;
constexpr uint32_t DEFAULT_SEED = 0x9e3779b9;
constexpr float HALF = 0.5f;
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

AnimationNetworkInstance::AnimationNetworkInstance( const AnimationNetwork& network, uint32_t seed ) :
	m_network( &network ),
	m_random( seed == 0 ? DEFAULT_SEED : seed )
{
	if( !network.IsReady() )
	{
		return;
	}
	m_compiled = network.m_compiled.get();
	m_loadId = network.m_loadId;
	const auto& compiled = *m_compiled;
	const auto& layout = compiled.instanceLayout;

	m_block.reset( new std::byte[layout.size] ); // NOLINT(cppcoreguidelines-owning-memory): raw memory block owned by the unique_ptr
	auto* block = m_block.get();
	m_parameters = detail::ConstructArray<float>( block, layout.parameters, compiled.parameterCount );
	m_floats = detail::ConstructArray<float>( block, layout.floatSlots, compiled.floatSlotCount );
	m_playheads = detail::ConstructArray<detail::Playhead>( block, layout.playheads, compiled.sampleCount );
	m_vectorCaches = detail::ConstructArray<CurveEvaluationCache<Vector3>>( block, layout.vectorCaches, compiled.vectorCurveCount );
	m_quaternionCaches = detail::ConstructArray<CurveEvaluationCache<Vector4>>( block, layout.quaternionCaches, compiled.quaternionCurveCount );
	m_blendShapeCaches = detail::ConstructArray<CurveEvaluationCache<float>>( block, layout.blendShapeCaches, compiled.blendShapeCurveCount );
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
	m_blendShapeSlots = detail::ConstructArray<float>( block, layout.blendShapeSlots, static_cast<size_t>( compiled.poseSlotCount ) * compiled.blendShapeCount );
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
}

AnimationNetworkInstance::~AnimationNetworkInstance() = default;

AnimationNetworkInstance::AnimationNetworkInstance( AnimationNetworkInstance&& ) noexcept = default;

AnimationNetworkInstance& AnimationNetworkInstance::operator=( AnimationNetworkInstance&& ) noexcept = default;

bool AnimationNetworkInstance::IsValid() const
{
	return m_compiled && m_network->m_loadId == m_loadId;
}

uint32_t AnimationNetworkInstance::FindParameter( std::string_view name ) const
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

void AnimationNetworkInstance::SetParameter( uint32_t index, float value )
{
	if( !m_compiled || index >= m_compiled->parameterCount )
	{
		return;
	}
	const auto& parameter = m_compiled->parameters[index];
	m_parameters[index] = std::clamp( value, parameter.minValue, parameter.maxValue );
}

float AnimationNetworkInstance::GetParameter( uint32_t index ) const
{
	if( !m_compiled || index >= m_compiled->parameterCount )
	{
		return 0.f;
	}
	return m_parameters[index];
}

void AnimationNetworkInstance::Update( float deltaTime )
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
	BeginEventTracking();
	// Parameters occupy the first float slots
	std::copy( m_parameters, m_parameters + m_compiled->parameterCount, m_floats );
	m_floats[m_compiled->networkTimeSlot] = m_time;
	EvaluateFloats();
	AdvancePlayheads( deltaTime );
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
}

void AnimationNetworkInstance::AdvancePlayheads( float deltaTime )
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

void AnimationNetworkInstance::AdvancePlayhead( uint32_t sampleIndex, float timeDelta, bool loop )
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
void AnimationNetworkInstance::UpdateBlendSpaces( float deltaTime )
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
void AnimationNetworkInstance::SmoothBlendSpaceInput( uint32_t blendIndex, float deltaTime )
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

void AnimationNetworkInstance::UpdateBlendSpaceWeights( uint32_t blendIndex )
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
void AnimationNetworkInstance::AdvanceSynchronizedBlendSpace( uint32_t blendIndex, float timeDelta, bool loop )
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
void AnimationNetworkInstance::ResetBlendSpace( uint32_t blendIndex )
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

void AnimationNetworkInstance::UpdateStateMachines( float deltaTime )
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

uint32_t AnimationNetworkInstance::GetCurrentState( uint32_t graphIndex, uint32_t nodeIndex ) const
{
	if( !IsValid() )
	{
		return INVALID_STATE;
	}
	for( uint32_t m = 0; m < m_compiled->stateMachineCount; ++m )
	{
		const auto& machine = m_compiled->stateMachines[m];
		if( machine.graph == graphIndex && machine.node == nodeIndex )
		{
			const auto& state = m_stateMachineStates[m];
			if( state.layerCount == 0 )
			{
				return INVALID_STATE;
			}
			return m_stateMachineLayers[static_cast<size_t>( m ) * detail::MAX_STATE_MACHINE_LAYERS + state.layerCount - 1].state;
		}
	}
	return INVALID_STATE;
}

bool AnimationNetworkInstance::Evaluate()
{
	if( !IsValid() || !m_updated )
	{
		return false;
	}
	ExecuteOperations();
	m_output = m_opOutputs[m_compiled->poseOpCount - 1];
	return true;
}

float AnimationNetworkInstance::GetTime() const
{
	return m_time;
}

uint32_t AnimationNetworkInstance::GetBoneCount() const
{
	return m_compiled ? m_compiled->boneCount : 0;
}

const Transform* AnimationNetworkInstance::GetLocalTransforms() const
{
	if( m_output == can::NO_INDEX || m_compiled->boneCount == 0 )
	{
		return nullptr;
	}
	return GetSlotTransforms( m_output );
}

void AnimationNetworkInstance::GetPose( SkeletonPose& pose ) const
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

uint32_t AnimationNetworkInstance::GetBlendShapeCount() const
{
	return m_compiled ? m_compiled->blendShapeCount : 0;
}

const float* AnimationNetworkInstance::GetBlendShapeWeights() const
{
	if( m_output == can::NO_INDEX || m_compiled->blendShapeCount == 0 )
	{
		return nullptr;
	}
	return GetSlotBlendShapes( m_output );
}

void AnimationNetworkInstance::EvaluateFloats()
{
	const auto& compiled = *m_compiled;
	std::array<void*, 1> externData = { m_floats };
	for( uint32_t i = 0; i < compiled.floatOpCount; ++i )
	{
		const auto& op = compiled.floatOps[i];
		m_floats[op.outputSlot] = compiled.programs[op.program].Eval( externData.data(), m_arena );
	}
}

AnimationNetworkInstance::OperationHandlers AnimationNetworkInstance::GetOperationHandlers( detail::PoseOpType type )
{
	using Instance = AnimationNetworkInstance;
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
	case detail::PoseOpType::Count:
		break;
	}
	return {};
}

const AnimationNetworkInstance::OperationHandlers& AnimationNetworkInstance::GetHandlers( detail::PoseOpType type )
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
void AnimationNetworkInstance::MarkNeededOperations()
{
	const auto& compiled = *m_compiled;
	std::fill( m_opFlags, m_opFlags + compiled.poseOpCount, static_cast<uint8_t>( 0 ) );
	std::fill( m_opWeights, m_opWeights + compiled.poseOpCount, 0.f );
	m_opFlags[compiled.poseOpCount - 1] = OP_NEEDED;
	m_opWeights[compiled.poseOpCount - 1] = 1.f;
	for( uint32_t i = compiled.poseOpCount; i-- > 0; )
	{
		const bool needed = ( m_opFlags[i] & OP_NEEDED ) != 0;
		( this->*GetHandlers( compiled.poseOps[i].type ).markInputs )( i, needed );
	}
}

// Finds the needed operations whose output finishes an animation cycle in this update, in evaluation order so that
// the signal flows from the samples to the operations that use them
void AnimationNetworkInstance::PropagateCycles()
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

void AnimationNetworkInstance::ExecuteOperations()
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
void AnimationNetworkInstance::MarkInput( uint32_t inputOpIndex, float weight )
{
	m_opFlags[inputOpIndex] |= OP_NEEDED;
	m_opWeights[inputOpIndex] += weight;
}

void AnimationNetworkInstance::MarkNoInputs( uint32_t /*opIndex*/, bool /*needed*/ )
{
}

void AnimationNetworkInstance::MarkBlendInputs( uint32_t opIndex, bool needed )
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
		MarkInput( op.inputs[0], weight * ( 1.f - alpha ) );
	}
	if( alpha > 0.f )
	{
		MarkInput( op.inputs[1], weight * alpha );
	}
}

void AnimationNetworkInstance::MarkAdditiveBlendInputs( uint32_t opIndex, bool needed )
{
	const auto& op = m_compiled->poseOps[opIndex];
	if( !needed )
	{
		return;
	}
	const float weight = m_opWeights[opIndex];
	const float alpha = Clamp01( m_floats[op.floatSlot] );
	MarkInput( op.inputs[0], weight );
	if( alpha > 0.f )
	{
		// The base pose is subtracted, it doesn't contribute
		MarkInput( op.inputs[1], 0.f );
		MarkInput( op.inputs[2], weight * alpha );
	}
}

void AnimationNetworkInstance::MarkSwitchInputs( uint32_t opIndex, bool needed )
{
	const auto& op = m_compiled->poseOps[opIndex];
	if( needed )
	{
		m_opSelections[opIndex] = GetSwitchSelection( opIndex );
		MarkInput( m_compiled->switchInputs[op.firstInput + m_opSelections[opIndex]], m_opWeights[opIndex] );
	}
}

void AnimationNetworkInstance::MarkRandomSwitchInputs( uint32_t opIndex, bool needed )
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
		MarkInput( m_compiled->switchInputs[op.firstInput + state.selected], m_opWeights[opIndex] );
	}
}

// Takes the state machine transitions and marks the states that contribute to its pose. Operations are marked in
// reverse order, so a state machine decides before the state machines nested in its states.
void AnimationNetworkInstance::MarkStateMachineInputs( uint32_t opIndex, bool needed )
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
		EnterState( machineIndex, machine.startState, 0.f );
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
			EnterState( machineIndex, transition.target, transition.duration );
			break;
		}
	}

	// Each layer covers the layers below it by its progress; the bottom layer is fully visible
	float visible = m_opWeights[opIndex];
	for( uint32_t i = state.layerCount; i-- > 0; )
	{
		const float progress = i == 0 ? 1.f : Clamp01( layers[i].progress );
		MarkInput( compiled.switchInputs[op.firstInput + layers[i].state], visible * progress );
		visible *= 1.f - progress;
	}
}

void AnimationNetworkInstance::MarkBlendSpaceInputs( uint32_t opIndex, bool needed )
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
		MarkInput( op.inputs[0], weight );
		const float alpha = Clamp01( m_floats[op.floatSlot] );
		if( alpha <= 0.f )
		{
			return;
		}
		weight *= alpha;
	}
	const auto* inputs = compiled.switchInputs + op.firstInput;
	for( const auto& contributor : state.contributors )
	{
		MarkInput( inputs[contributor.entry], weight * contributor.weight );
	}
}

bool AnimationNetworkInstance::IsTransitionSatisfied( uint32_t machineIndex, uint32_t transitionIndex )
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
	}
	return false;
}

// Makes a state the current state: restarts its animations and adds a layer fading it in over the duration
void AnimationNetworkInstance::EnterState( uint32_t machineIndex, uint32_t stateIndex, float duration )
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
		layers[0] = { stateIndex, 1.f, 0.f };
		state.layerCount = 1;
		return;
	}
	if( state.layerCount == detail::MAX_STATE_MACHINE_LAYERS )
	{
		// Drop the oldest fading state
		std::copy( layers + 1, layers + state.layerCount, layers );
		--state.layerCount;
	}
	layers[state.layerCount++] = { stateIndex, 0.f, duration };
}

uint32_t AnimationNetworkInstance::GetTopLayerInput( uint32_t opIndex ) const
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	const auto& state = m_stateMachineStates[op.data];
	const auto* layers = m_stateMachineLayers + static_cast<size_t>( op.data ) * detail::MAX_STATE_MACHINE_LAYERS;
	return compiled.switchInputs[op.firstInput + layers[state.layerCount - 1].state];
}

bool AnimationNetworkInstance::InputCycles( uint32_t inputOpIndex ) const
{
	return ( m_opFlags[inputOpIndex] & OP_CYCLED ) != 0;
}

bool AnimationNetworkInstance::SampleCycles( uint32_t opIndex )
{
	return m_playheads[m_compiled->poseOps[opIndex].data].cycled;
}

bool AnimationNetworkInstance::NeverCycles( uint32_t /*opIndex*/ ) // NOLINT(readability-convert-member-functions-to-static): called through a member function pointer
{
	return false;
}

bool AnimationNetworkInstance::BlendCycles( uint32_t opIndex )
{
	const auto& op = m_compiled->poseOps[opIndex];
	// The cycle signal comes from the input with the larger contribution
	return InputCycles( Clamp01( m_floats[op.floatSlot] ) < HALF ? op.inputs[0] : op.inputs[1] );
}

bool AnimationNetworkInstance::AdditiveBlendCycles( uint32_t opIndex )
{
	return InputCycles( m_compiled->poseOps[opIndex].inputs[0] );
}

bool AnimationNetworkInstance::SelectionCycles( uint32_t opIndex )
{
	const auto& op = m_compiled->poseOps[opIndex];
	return InputCycles( m_compiled->switchInputs[op.firstInput + m_opSelections[opIndex]] );
}

bool AnimationNetworkInstance::RandomSwitchCycles( uint32_t opIndex )
{
	const bool cycled = SelectionCycles( opIndex );
	if( cycled )
	{
		// The selected input finished a cycle: pick the input for the next updates
		Reroll( m_compiled->poseOps[opIndex].data );
	}
	return cycled;
}

bool AnimationNetworkInstance::StateMachineCycles( uint32_t opIndex )
{
	return InputCycles( GetTopLayerInput( opIndex ) );
}

// Returns the index within its node of the animation with the largest contribution to a blend space; ties go to the
// later contributor
uint32_t AnimationNetworkInstance::GetBlendSpaceDominantEntry( uint32_t blendIndex ) const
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

bool AnimationNetworkInstance::BlendSpaceCycles( uint32_t opIndex )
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
bool AnimationNetworkInstance::IsBlendSpaceFinished( uint32_t blendIndex ) const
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
void AnimationNetworkInstance::ExecuteBlendSpace( uint32_t opIndex )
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
	auto* outputShapes = GetBlendShapeSlot( op.outputSlot );
	const auto first = inputs[items[0].entry];
	const auto second = inputs[items[1].entry];
	const float secondAlpha = items[1].weight / ( items[0].weight + items[1].weight );
	detail::BlendTransforms( output, GetOutputTransforms( first ), GetOutputTransforms( second ), compiled.boneCount, secondAlpha );
	detail::BlendShapeWeights( outputShapes, GetOutputBlendShapes( first ), GetOutputBlendShapes( second ), compiled.blendShapeCount, secondAlpha );
	if( contributors.count == 3 )
	{
		const auto third = inputs[items[2].entry];
		detail::BlendTransforms( output, output, GetOutputTransforms( third ), compiled.boneCount, items[2].weight );
		detail::BlendShapeWeights( outputShapes, outputShapes, GetOutputBlendShapes( third ), compiled.blendShapeCount, items[2].weight );
	}
	m_opOutputs[opIndex] = op.outputSlot;
}

// Blends the differences of the contributing animations to their base poses like ExecuteBlendSpace blends the
// animations, and adds the result to the pose input, scaled by alpha and the bone weights
void AnimationNetworkInstance::ExecuteAdditiveBlendSpace( uint32_t opIndex )
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	const float alpha = Clamp01( m_floats[op.floatSlot] );
	if( alpha <= 0.f )
	{
		PassThrough( opIndex, op.inputs[0] );
		return;
	}
	const auto& info = compiled.blendSpaces[op.data];
	const auto& contributors = m_blendSpaceStates[op.data].contributors;
	const auto* inputs = compiled.switchInputs + op.firstInput;
	// Animation pose and inverse base pose of each contributor; missing animations have no base pose and add nothing
	std::array<const Transform*, detail::MAX_BLEND_CONTRIBUTORS> poses = {};
	std::array<const Transform*, detail::MAX_BLEND_CONTRIBUTORS> inverseBases = {};
	for( uint32_t i = 0; i < contributors.count; ++i )
	{
		const auto& contributor = *( contributors.begin() + i );
		const auto inverseBase = compiled.blendSpaceEntries[info.firstEntry + contributor.entry].inverseBase;
		*( poses.data() + i ) = GetOutputTransforms( inputs[contributor.entry] );
		*( inverseBases.data() + i ) = inverseBase == can::NO_INDEX ? nullptr : compiled.additiveBases + static_cast<size_t>( inverseBase ) * compiled.boneCount;
	}
	const auto difference = [&poses, &inverseBases]( uint32_t contributor, uint32_t bone ) {
		const auto* inverseBase = *( inverseBases.data() + contributor );
		return inverseBase == nullptr ? Transform{} : Multiply( inverseBase[bone], ( *( poses.data() + contributor ) )[bone] );
	};
	const auto* items = contributors.begin();
	const float secondAlpha = contributors.count > 1 ? items[1].weight / ( items[0].weight + items[1].weight ) : 0.f;
	const float thirdAlpha = contributors.count > 2 ? items[2].weight : 0.f;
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
	ExecuteAdditiveBlendSpaceShapes( opIndex, alpha, secondAlpha, thirdAlpha );
	m_opOutputs[opIndex] = op.outputSlot;
}

// The blend shape part of ExecuteAdditiveBlendSpace: the differences of the weights of the contributing animations to
// the weights of their base poses are blended and added to the weights of the pose input
void AnimationNetworkInstance::ExecuteAdditiveBlendSpaceShapes( uint32_t opIndex, float alpha, float secondAlpha, float thirdAlpha )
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
		const auto base = compiled.blendSpaceEntries[info.firstEntry + contributor.entry].inverseBase;
		*( poses.data() + i ) = GetOutputBlendShapes( inputs[contributor.entry] );
		*( bases.data() + i ) = base == can::NO_INDEX ? nullptr : compiled.additiveBaseWeights + static_cast<size_t>( base ) * compiled.blendShapeCount;
	}
	const auto difference = [&poses, &bases]( uint32_t contributor, uint32_t shape ) {
		const auto* base = *( bases.data() + contributor );
		return base == nullptr ? 0.f : ( *( poses.data() + contributor ) )[shape] - base[shape];
	};
	const auto* pose = GetOutputBlendShapes( op.inputs[0] );
	const auto* weights = GetBoneWeights( opIndex );
	const auto* shapeWeights = weights == nullptr ? nullptr : weights + compiled.boneCount;
	auto* output = GetBlendShapeSlot( op.outputSlot );
	for( uint32_t s = 0; s < compiled.blendShapeCount; ++s )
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
		const float shapeAlpha = shapeWeights == nullptr ? alpha : shapeWeights[s] * alpha;
		output[s] = pose[s] + blended * shapeAlpha;
	}
}

bool AnimationNetworkInstance::GetBlend1DInput( uint32_t graphIndex, uint32_t nodeIndex, float& value, float& target ) const
{
	const auto index = FindBlendSpace( graphIndex, nodeIndex, 1 );
	if( index == can::NO_INDEX )
	{
		return false;
	}
	value = m_blendSpaceStates[index].x;
	target = m_blendSpaceStates[index].targetX;
	return true;
}

bool AnimationNetworkInstance::GetBlend2DInput( uint32_t graphIndex, uint32_t nodeIndex, Blend2DInput& input ) const
{
	const auto index = FindBlendSpace( graphIndex, nodeIndex, 2 );
	if( index == can::NO_INDEX )
	{
		return false;
	}
	const auto& state = m_blendSpaceStates[index];
	input = { state.x, state.y, state.targetX, state.targetY };
	return true;
}

uint32_t AnimationNetworkInstance::FindBlendSpace( uint32_t graphIndex, uint32_t nodeIndex, uint32_t dimensions ) const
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

void AnimationNetworkInstance::ExecuteStateMachine( uint32_t opIndex )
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
	auto* outputShapes = GetBlendShapeSlot( op.outputSlot );
	const auto bottom = compiled.switchInputs[op.firstInput + layers[0].state];
	const Transform* blended = GetOutputTransforms( bottom );
	const float* blendedShapes = GetOutputBlendShapes( bottom );
	for( uint32_t i = 1; i < state.layerCount; ++i )
	{
		const auto input = compiled.switchInputs[op.firstInput + layers[i].state];
		const float progress = Clamp01( layers[i].progress );
		detail::BlendTransforms( output, blended, GetOutputTransforms( input ), compiled.boneCount, progress );
		detail::BlendShapeWeights( outputShapes, blendedShapes, GetOutputBlendShapes( input ), compiled.blendShapeCount, progress );
		blended = output;
		blendedShapes = outputShapes;
	}
	m_opOutputs[opIndex] = op.outputSlot;
}

void AnimationNetworkInstance::ExecuteRestPose( uint32_t opIndex )
{
	m_opOutputs[opIndex] = detail::REST_POSE_SLOT;
}

void AnimationNetworkInstance::ExecuteSelection( uint32_t opIndex )
{
	const auto& op = m_compiled->poseOps[opIndex];
	PassThrough( opIndex, m_compiled->switchInputs[op.firstInput + m_opSelections[opIndex]] );
}

Transform* AnimationNetworkInstance::GetPoseSlot( uint32_t slot ) const
{
	return m_poseSlots + static_cast<size_t>( slot ) * m_compiled->boneCount;
}

float* AnimationNetworkInstance::GetBlendShapeSlot( uint32_t slot ) const
{
	return m_blendShapeSlots + static_cast<size_t>( slot ) * m_compiled->blendShapeCount;
}

const Transform* AnimationNetworkInstance::GetSlotTransforms( uint32_t slot ) const
{
	if( slot == detail::REST_POSE_SLOT )
	{
		return m_compiled->skeleton ? m_compiled->skeleton->restTransforms.data() : nullptr;
	}
	return GetPoseSlot( slot );
}

const float* AnimationNetworkInstance::GetSlotBlendShapes( uint32_t slot ) const
{
	return slot == detail::REST_POSE_SLOT ? m_compiled->restBlendShapeWeights : GetBlendShapeSlot( slot );
}

const Transform* AnimationNetworkInstance::GetOutputTransforms( uint32_t opIndex ) const
{
	return GetSlotTransforms( m_opOutputs[opIndex] );
}

const float* AnimationNetworkInstance::GetOutputBlendShapes( uint32_t opIndex ) const
{
	return GetSlotBlendShapes( m_opOutputs[opIndex] );
}

const float* AnimationNetworkInstance::GetBoneWeights( uint32_t opIndex ) const
{
	const auto& op = m_compiled->poseOps[opIndex];
	return op.boneWeights == can::NO_INDEX ? nullptr : m_compiled->boneWeights + op.boneWeights * m_compiled->GetWeightStride();
}

// Uses the output of an input operation as the output of an operation
void AnimationNetworkInstance::PassThrough( uint32_t opIndex, uint32_t inputOpIndex )
{
	m_opOutputs[opIndex] = m_opOutputs[inputOpIndex];
}

void AnimationNetworkInstance::ExecuteSample( uint32_t opIndex )
{
	const auto& op = m_compiled->poseOps[opIndex];
	SampleAnimation( op.data, GetPoseSlot( op.outputSlot ), GetBlendShapeSlot( op.outputSlot ) );
	m_opOutputs[opIndex] = op.outputSlot;
}

void AnimationNetworkInstance::ExecuteBlend( uint32_t opIndex )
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
	auto* outputShapes = GetBlendShapeSlot( op.outputSlot );
	const auto* poseA = GetOutputTransforms( op.inputs[0] );
	const auto* poseB = GetOutputTransforms( op.inputs[1] );
	const auto* shapesA = GetOutputBlendShapes( op.inputs[0] );
	const auto* shapesB = GetOutputBlendShapes( op.inputs[1] );
	if( weights )
	{
		detail::BlendTransformsWeighted( output, poseA, poseB, weights, compiled.boneCount, alpha );
		detail::BlendShapeWeightsWeighted( outputShapes, shapesA, shapesB, weights + compiled.boneCount, compiled.blendShapeCount, alpha );
	}
	else
	{
		detail::BlendTransforms( output, poseA, poseB, compiled.boneCount, alpha );
		detail::BlendShapeWeights( outputShapes, shapesA, shapesB, compiled.blendShapeCount, alpha );
	}
	m_opOutputs[opIndex] = op.outputSlot;
}

void AnimationNetworkInstance::ExecuteAdditiveBlend( uint32_t opIndex )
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
	auto* outputShapes = GetBlendShapeSlot( op.outputSlot );
	const auto* pose = GetOutputTransforms( op.inputs[0] );
	const auto* base = GetOutputTransforms( op.inputs[1] );
	const auto* additive = GetOutputTransforms( op.inputs[2] );
	const auto* shapePose = GetOutputBlendShapes( op.inputs[0] );
	const auto* shapeBase = GetOutputBlendShapes( op.inputs[1] );
	const auto* shapeAdditive = GetOutputBlendShapes( op.inputs[2] );
	if( const auto* weights = GetBoneWeights( opIndex ) )
	{
		detail::BlendAdditiveTransformsWeighted( output, pose, base, additive, weights, compiled.boneCount, alpha );
		detail::BlendAdditiveShapeWeightsWeighted( outputShapes, shapePose, shapeBase, shapeAdditive, weights + compiled.boneCount, compiled.blendShapeCount, alpha );
	}
	else
	{
		detail::BlendAdditiveTransforms( output, pose, base, additive, compiled.boneCount, alpha );
		detail::BlendAdditiveShapeWeights( outputShapes, shapePose, shapeBase, shapeAdditive, compiled.blendShapeCount, alpha );
	}
	m_opOutputs[opIndex] = op.outputSlot;
}

void AnimationNetworkInstance::SampleAnimation( uint32_t sampleIndex, Transform* output, float* blendShapes )
{
	const auto& compiled = *m_compiled;
	const auto& sample = compiled.samples[sampleIndex];
	if( compiled.skeleton )
	{
		std::copy( compiled.skeleton->restTransforms.begin(), compiled.skeleton->restTransforms.end(), output );
	}
	// Blend shapes the animation doesn't animate have weight 0
	std::fill( blendShapes, blendShapes + compiled.blendShapeCount, 0.f );
	const float time = GetSampleTime( sampleIndex );
	for( uint32_t i = 0; i < sample.blendShapeCurveCount; ++i )
	{
		const auto index = sample.firstBlendShapeCurve + i;
		const auto& curve = compiled.blendShapeCurves[index];
		blendShapes[curve.bone] = detail::SampleCurve( curve.knots, curve.values, curve.interpolation, time, m_blendShapeCaches[index] );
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

float AnimationNetworkInstance::GetSampleTime( uint32_t sampleIndex ) const
{
	const auto& sample = m_compiled->samples[sampleIndex];
	if( !sample.timeConnected )
	{
		return m_playheads[sampleIndex].time;
	}
	return ToLocalTime( m_floats[sample.timeSlot], sample.duration, m_floats[sample.loopSlot] != 0.f );
}

// Position of a sample in its animation, from 0 at the start to 1 at the end
float AnimationNetworkInstance::GetSamplePhase( uint32_t sampleIndex ) const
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
void AnimationNetworkInstance::ChooseSyncLeaders()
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
void AnimationNetworkInstance::SynchronizeGroups()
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
void AnimationNetworkInstance::FollowLeader( uint32_t sampleIndex, float phase, bool leaderCycled )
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

bool AnimationNetworkInstance::GetSampleState( uint32_t graphIndex, uint32_t nodeIndex, SampleState& state ) const
{
	if( !IsValid() || !m_updated )
	{
		return false;
	}
	const auto& compiled = *m_compiled;
	for( uint32_t i = 0; i < compiled.sampleCount; ++i )
	{
		const auto& sample = compiled.samples[i];
		if( sample.graph == graphIndex && sample.node == nodeIndex )
		{
			state.time = GetSampleTime( i );
			state.weight = m_opWeights[sample.poseOp];
			return true;
		}
	}
	return false;
}

bool AnimationNetworkInstance::IsSyncLeader( uint32_t graphIndex, uint32_t nodeIndex ) const
{
	if( !IsValid() )
	{
		return false;
	}
	const auto& compiled = *m_compiled;
	for( uint32_t i = 0; i < compiled.sampleCount; ++i )
	{
		const auto& sample = compiled.samples[i];
		if( sample.graph == graphIndex && sample.node == nodeIndex )
		{
			return sample.syncGroup != can::NO_INDEX && m_syncGroups[sample.syncGroup].leader == i;
		}
	}
	return false;
}

uint32_t AnimationNetworkInstance::GetSwitchSelection( uint32_t opIndex ) const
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

void AnimationNetworkInstance::Reroll( uint32_t randomSwitchIndex )
{
	const auto& info = m_compiled->randomSwitches[randomSwitchIndex];
	const float value = static_cast<float>( NextRandom() >> RANDOM_SHIFT ) * RANDOM_SCALE;
	const auto* thresholds = m_compiled->randomThresholds + info.firstThreshold;
	const auto* selected = std::upper_bound( thresholds, thresholds + info.inputCount, value );
	m_randomStates[randomSwitchIndex].selected = std::min( static_cast<uint32_t>( selected - thresholds ), info.inputCount - 1 );
}

detail::SampleEventState* AnimationNetworkInstance::GetEventState( uint32_t sampleIndex ) const
{
	if( m_sampleEvents == nullptr || m_compiled->samples[sampleIndex].markerSet == can::NO_INDEX )
	{
		return nullptr;
	}
	return m_sampleEvents + sampleIndex;
}

// Prepares the samples with markers for recording how far their playheads move in the update
void AnimationNetworkInstance::BeginEventTracking()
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

void AnimationNetworkInstance::CollectEvents()
{
	m_collectedEvents.clear();
	if( m_sampleEvents == nullptr )
	{
		return;
	}
	for( uint32_t i = 0; i < m_compiled->sampleCount; ++i )
	{
		if( GetEventState( i ) != nullptr )
		{
			CollectSampleEvents( i );
		}
	}
}

// Collects the markers a sample crossed and the ranges it entered and left in the update. Samples that don't
// contribute to the pose are outside all ranges and cross no markers.
void AnimationNetworkInstance::CollectSampleEvents( uint32_t sampleIndex )
{
	const auto& sample = m_compiled->samples[sampleIndex];
	auto& events = m_sampleEvents[sampleIndex];
	const float previous = events.time;
	const float current = GetSampleTime( sampleIndex );
	const bool loop = m_floats[sample.loopSlot] != 0.f && sample.duration > 0.f;
	const bool active = m_opWeights[sample.poseOp] > 0.f;
	const bool wasActive = ( events.flags & detail::EVENT_ACTIVE ) != 0;
	const bool restarted = ( events.flags & detail::EVENT_RESTARTED ) != 0;
	const bool restartPending = ( events.flags & detail::EVENT_RESTART_PENDING ) != 0;
	// Distance moved from the previous time to a time, unless the sample restarted
	const auto travel = [&events, previous, &sample, loop]( float to ) { return ( events.flags & detail::EVENT_EXACT_TRAVEL ) != 0 ? events.travel : EstimateTravel( previous, to, sample.duration, loop ); };
	const auto firstEvent = m_collectedEvents.size();

	if( wasActive && active )
	{
		// Ranges ended by EndAllRanges begin again
		JoinRanges( sampleIndex, previous, 0.f );
		WalkMarkers( sampleIndex, previous, travel( restarted ? events.restartTime : current ), false, 0.f, 1.f );
		if( restarted )
		{
			ReleaseRanges( sampleIndex, 1.f );
			WalkMarkers( sampleIndex, 0.f, current, true, 1.f, 0.f );
		}
	}
	else if( wasActive )
	{
		// The sample left its ranges at its time in the last update
		ReleaseRanges( sampleIndex, 0.f );
	}
	else if( active && restarted )
	{
		WalkMarkers( sampleIndex, 0.f, current, true, 1.f, 0.f );
	}
	else if( active && restartPending )
	{
		WalkMarkers( sampleIndex, previous, travel( current ), true, 0.f, 1.f );
	}
	else if( active )
	{
		JoinRanges( sampleIndex, current, 1.f );
	}
	NumberMarkerCrossings( firstEvent );

	// A restart the sample doesn't play from stays pending until the sample moves
	const bool keepPending = !active && ( restarted || ( restartPending && current == 0.f ) );
	events.time = current;
	events.flags = static_cast<uint8_t>( ( active ? detail::EVENT_ACTIVE : 0 ) | ( keepPending ? detail::EVENT_RESTART_PENDING : 0 ) );
}

// Numbers the crossings of each marker among the events collected for a sample, so that crossings of the same marker by
// different samples are merged by number
void AnimationNetworkInstance::NumberMarkerCrossings( size_t firstEvent )
{
	const auto first = m_collectedEvents.begin() + static_cast<std::ptrdiff_t>( firstEvent );
	for( auto it = first; it != m_collectedEvents.end(); ++it )
	{
		const auto index = it->index;
		const auto sameMarker = [index]( const detail::EventRecord& other ) { return other.kind == detail::EventKind::Marker && other.index == index; };
		if( it->kind == detail::EventKind::Marker )
		{
			it->occurrence = static_cast<uint32_t>( std::count_if( first, it, sameMarker ) );
		}
	}
}

// Collects the markers a sample crosses when its playhead moves by a distance from a start time, and the ranges it
// enters and leaves. Looping animations are walked in unwrapped time, where cycle k covers [k * duration, (k + 1) *
// duration]. A closed start crosses the markers and enters the ranges at the start time. Events get the fraction
// fractionOffset + fractionScale * (part of the distance moved).
void AnimationNetworkInstance::WalkMarkers( uint32_t sampleIndex, float start, float distance, bool closedStart, float fractionOffset, float fractionScale )
{
	const auto& sample = m_compiled->samples[sampleIndex];
	const bool loop = m_floats[sample.loopSlot] != 0.f && sample.duration > 0.f;
	detail::MarkerWalk walk;
	walk.start = start;
	walk.closedStart = closedStart;
	walk.fractionOffset = fractionOffset;
	walk.fractionScale = fractionScale;
	walk.distance = distance;
	if( loop )
	{
		walk.cycle = sample.duration;
		const float maxDistance = MAX_EVENT_CYCLES * walk.cycle;
		walk.distance = std::clamp( distance, -maxDistance, maxDistance );
	}
	if( !std::isfinite( walk.distance ) || ( walk.distance == 0.f && !closedStart ) )
	{
		return;
	}
	walk.end = start + walk.distance;
	walk.forward = walk.distance >= 0.f;
	if( loop )
	{
		walk.firstCycle = static_cast<int>( std::floor( std::min( start, walk.end ) / walk.cycle ) ) - 1;
		walk.lastCycle = static_cast<int>( std::floor( std::max( start, walk.end ) / walk.cycle ) );
		walk.startCycle = static_cast<int>( std::floor( start / walk.cycle ) );
	}
	CollectCrossedMarkers( sampleIndex, walk );
	CollectCrossedRanges( sampleIndex, walk );
}

void AnimationNetworkInstance::CollectCrossedMarkers( uint32_t sampleIndex, const detail::MarkerWalk& walk )
{
	const auto& compiled = *m_compiled;
	const auto& sample = compiled.samples[sampleIndex];
	const auto& set = compiled.markerSets[sample.markerSet];
	for( int step = 0; step < walk.GetCycleCount(); ++step )
	{
		const int k = walk.GetCycle( step );
		for( uint32_t m = 0; m < set.markerCount; ++m )
		{
			const auto index = set.firstMarker + ( walk.forward ? m : set.markerCount - 1 - m );
			const float position = walk.GetPosition( compiled.markers[index].time, k );
			if( walk.Reaches( position, k ) )
			{
				detail::EventRecord event;
				event.kind = detail::EventKind::Marker;
				event.index = index;
				event.set = sample.markerSet;
				event.fraction = walk.GetFraction( position );
				event.weight = m_opWeights[sample.poseOp];
				m_collectedEvents.push_back( event );
			}
		}
	}
}

void AnimationNetworkInstance::CollectCrossedRanges( uint32_t sampleIndex, const detail::MarkerWalk& walk )
{
	const auto& compiled = *m_compiled;
	const auto& sample = compiled.samples[sampleIndex];
	const auto& set = compiled.markerSets[sample.markerSet];
	for( uint32_t r = 0; r < set.rangeCount; ++r )
	{
		const auto& range = compiled.ranges[set.firstRange + r];
		if( walk.cycle > 0.f && range.beginTime <= 0.f && range.endTime >= walk.cycle )
		{
			// A range covering the whole looping animation contains every time
			SetRangeHeld( sampleIndex, r, true, walk.GetFraction( walk.start ) );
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
				SetRangeHeld( sampleIndex, r, true, walk.GetFraction( entry ) );
			}
			if( walk.PassesBeyond( exit ) )
			{
				SetRangeHeld( sampleIndex, r, false, walk.GetFraction( exit ) );
			}
		}
	}
}

// Enters the ranges of a sample that contain a time
void AnimationNetworkInstance::JoinRanges( uint32_t sampleIndex, float time, float fraction )
{
	const auto& compiled = *m_compiled;
	const auto& sample = compiled.samples[sampleIndex];
	const auto& set = compiled.markerSets[sample.markerSet];
	for( uint32_t r = 0; r < set.rangeCount; ++r )
	{
		const auto& range = compiled.ranges[set.firstRange + r];
		if( time >= range.beginTime && time <= range.endTime )
		{
			SetRangeHeld( sampleIndex, r, true, fraction );
		}
	}
}

// Leaves all ranges of a sample
void AnimationNetworkInstance::ReleaseRanges( uint32_t sampleIndex, float fraction )
{
	const auto& set = m_compiled->markerSets[m_compiled->samples[sampleIndex].markerSet];
	for( uint32_t r = 0; r < set.rangeCount; ++r )
	{
		SetRangeHeld( sampleIndex, r, false, fraction );
	}
}

// Records that a sample entered or left a range of its marker set, if that changes whether it is inside
void AnimationNetworkInstance::SetRangeHeld( uint32_t sampleIndex, uint32_t rangeIndex, bool held, float fraction )
{
	const auto& sample = m_compiled->samples[sampleIndex];
	auto& state = m_rangeStates[sample.firstRangeState + rangeIndex];
	if( ( state != 0 ) == held )
	{
		return;
	}
	state = held ? 1 : 0;
	detail::EventRecord event;
	event.kind = held ? detail::EventKind::Enter : detail::EventKind::Leave;
	event.index = m_compiled->markerSets[sample.markerSet].firstRange + rangeIndex;
	event.set = sample.markerSet;
	event.fraction = fraction;
	m_collectedEvents.push_back( event );
}

// Turns the collected events into the events listeners receive, in the order they happened: crossings of the same
// marker are merged, and a range begins when the first sample enters it and ends when the last one leaves it
void AnimationNetworkInstance::ApplyEvents()
{
	m_events.clear();
	std::stable_sort( m_collectedEvents.begin(), m_collectedEvents.end(), []( const detail::EventRecord& a, const detail::EventRecord& b ) { return a.fraction < b.fraction; } );
	for( const auto& event : m_collectedEvents )
	{
		switch( event.kind )
		{
		case detail::EventKind::Marker: {
			auto merged = std::find_if( m_events.begin(), m_events.end(), [&event]( const detail::EventRecord& other ) { return other.kind == detail::EventKind::Marker && other.index == event.index && other.occurrence == event.occurrence; } );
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
			if( m_rangeCounts[event.index]++ == 0 )
			{
				m_events.push_back( event );
				m_events.back().kind = detail::EventKind::RangeBegin;
			}
			break;
		case detail::EventKind::Leave:
			if( --m_rangeCounts[event.index] == 0 )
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
}

void AnimationNetworkInstance::DispatchEvents()
{
	if( m_events.empty() || m_listeners.empty() )
	{
		return;
	}
	const auto& compiled = *m_compiled;
	m_dispatching = true;
	for( const auto& event : m_events )
	{
		const auto& file = *compiled.markerSets[event.set].markers;
		AnimationMarkerEvent markerEvent;
		AnimationMarkerRangeEvent rangeEvent;
		if( event.kind == detail::EventKind::Marker )
		{
			const auto& info = compiled.markers[event.index];
			markerEvent.name = ToStdStringView( info.marker->name );
			markerEvent.stringArgument = ToStdStringView( info.marker->stringArgument );
			markerEvent.numericArgument = info.marker->numericArgument;
			markerEvent.time = info.time;
			markerEvent.weight = event.weight;
			markerEvent.track = ToStdStringView( file.tracks[info.track].name );
			markerEvent.animation = ToStdStringView( file.animationName );
		}
		else
		{
			const auto& info = compiled.ranges[event.index];
			rangeEvent.name = ToStdStringView( info.range->name );
			rangeEvent.stringArgument = ToStdStringView( info.range->stringArgument );
			rangeEvent.numericArgument = info.range->numericArgument;
			rangeEvent.beginTime = info.beginTime;
			rangeEvent.endTime = info.endTime;
			rangeEvent.track = ToStdStringView( file.tracks[info.track].name );
			rangeEvent.animation = ToStdStringView( file.animationName );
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

void AnimationNetworkInstance::EndAllRanges()
{
	if( !IsValid() || m_sampleEvents == nullptr || m_dispatching )
	{
		return;
	}
	m_collectedEvents.clear();
	for( uint32_t i = 0; i < m_compiled->sampleCount; ++i )
	{
		if( GetEventState( i ) != nullptr )
		{
			ReleaseRanges( i, 0.f );
		}
	}
	ApplyEvents();
	DispatchEvents();
}

AnimationNetworkInstance::ListenerId AnimationNetworkInstance::AddListener( detail::EventKind kind, MarkerListener markerListener, RangeListener rangeListener )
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

bool AnimationNetworkInstance::RemoveListener( detail::EventKind kind, ListenerId id )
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

AnimationNetworkInstance::ListenerId AnimationNetworkInstance::AddMarkerListener( MarkerListener listener )
{
	return AddListener( detail::EventKind::Marker, std::move( listener ), {} );
}

bool AnimationNetworkInstance::RemoveMarkerListener( ListenerId id )
{
	return RemoveListener( detail::EventKind::Marker, id );
}

AnimationNetworkInstance::ListenerId AnimationNetworkInstance::AddRangeBeginListener( RangeListener listener )
{
	return AddListener( detail::EventKind::RangeBegin, {}, std::move( listener ) );
}

bool AnimationNetworkInstance::RemoveRangeBeginListener( ListenerId id )
{
	return RemoveListener( detail::EventKind::RangeBegin, id );
}

AnimationNetworkInstance::ListenerId AnimationNetworkInstance::AddRangeEndListener( RangeListener listener )
{
	return AddListener( detail::EventKind::RangeEnd, {}, std::move( listener ) );
}

bool AnimationNetworkInstance::RemoveRangeEndListener( ListenerId id )
{
	return RemoveListener( detail::EventKind::RangeEnd, id );
}

uint32_t AnimationNetworkInstance::NextRandom()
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

}
