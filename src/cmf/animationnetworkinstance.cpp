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
namespace
{

constexpr uint8_t OP_NEEDED = 1;
constexpr uint8_t OP_CYCLED = 2;
constexpr uint32_t DEFAULT_SEED = 0x9e3779b9;
constexpr float HALF = 0.5f;
/** Scale converting the upper 24 bits of a random number to [0, 1). */
constexpr float RANDOM_SCALE = 1.f / 16777216.f;
constexpr uint32_t RANDOM_SHIFT = 8;
/** EaseInOut smoothing of Blend1D inputs: the smooth time of the spring, as a fraction of the time the smoothing speed
* takes to cross the x range. A critically damped spring starting at rest peaks at distance * omega / e, so with 2 / e
* a move across the whole range peaks at the smoothing speed and shorter moves stay below it. */
constexpr float EASE_IN_OUT_TIME_FRACTION = 0.7357589f;
/** Coefficients of the polynomial approximating the exponential decay of a critically damped spring. */
constexpr float DAMPING_SQUARE = 0.48f;
constexpr float DAMPING_CUBE = 0.235f;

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
	m_randomStates = detail::ConstructArray<detail::RandomSwitchState>( block, layout.randomStates, compiled.randomSwitchCount );
	m_stateMachineStates = detail::ConstructArray<detail::StateMachineState>( block, layout.stateMachineStates, compiled.stateMachineCount );
	m_stateMachineLayers = detail::ConstructArray<detail::StateMachineLayer>( block, layout.stateMachineLayers, static_cast<size_t>( compiled.stateMachineCount ) * detail::MAX_STATE_MACHINE_LAYERS );
	m_blend1DStates = detail::ConstructArray<detail::Blend1DState>( block, layout.blend1DStates, compiled.blend1DCount );
	m_opOutputs = detail::ConstructArray<const Transform*>( block, layout.opOutputs, compiled.poseOpCount );
	m_opFlags = detail::ConstructArray<uint8_t>( block, layout.opFlags, compiled.poseOpCount );
	m_opSelections = detail::ConstructArray<uint32_t>( block, layout.opSelections, compiled.poseOpCount );
	m_opWeights = detail::ConstructArray<float>( block, layout.opWeights, compiled.poseOpCount );
	m_syncGroups = detail::ConstructArray<detail::SyncGroupState>( block, layout.syncGroups, compiled.syncGroupCount );
	m_poseSlots = detail::ConstructArray<Transform>( block, layout.poseSlots, static_cast<size_t>( compiled.poseSlotCount ) * compiled.boneCount );
	m_arena = compiled.arenaSize > 0 ? block + layout.arena : nullptr;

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
	m_time += deltaTime;
	// Parameters occupy the first float slots
	std::copy( m_parameters, m_parameters + m_compiled->parameterCount, m_floats );
	EvaluateFloats();
	AdvancePlayheads( deltaTime );
	UpdateBlend1Ds( deltaTime );
	UpdateStateMachines( deltaTime );
	// Expressions may read the state times that just advanced
	EvaluateFloats();
	MarkNeededOperations();
	SynchronizeGroups();
	PropagateCycles();
	m_updated = true;
}

void AnimationNetworkInstance::AdvancePlayheads( float deltaTime )
{
	for( uint32_t i = 0; i < m_compiled->sampleCount; ++i )
	{
		const auto& sample = m_compiled->samples[i];
		auto& playhead = m_playheads[i];
		playhead.cycled = false;
		playhead.wasEnded = playhead.ended;
		// The playheads of Blend1D animations are advanced by UpdateBlend1Ds
		if( sample.timeConnected || sample.blend1D != can::NO_INDEX )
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

// Smooths the x inputs of the Blend1D nodes, finds the animations that contribute to the pose and advances their
// playheads
void AnimationNetworkInstance::UpdateBlend1Ds( float deltaTime )
{
	const auto& compiled = *m_compiled;
	for( uint32_t b = 0; b < compiled.blend1DCount; ++b )
	{
		const auto& info = compiled.blend1Ds[b];
		const auto& state = m_blend1DStates[b];
		SmoothBlend1DInput( b, deltaTime );
		UpdateBlend1DSegment( b );
		float speed = m_floats[info.speedSlot];
		if( info.extrapolateSpeed )
		{
			speed *= detail::GetBlend1DSpeedScale( state.x, info.minX, info.maxX );
		}
		const bool loop = m_floats[info.loopSlot] != 0.f;
		if( info.synchronized )
		{
			AdvanceSynchronizedBlend1D( b, deltaTime * speed, loop );
			continue;
		}
		for( uint32_t e = 0; e < info.entryCount; ++e )
		{
			const auto sample = compiled.blend1DEntries[info.firstEntry + e].sample;
			if( sample != can::NO_INDEX )
			{
				AdvancePlayhead( sample, deltaTime * speed, loop );
			}
		}
	}
}

// Moves the smoothed x value of a Blend1D node towards its input. Inactive nodes take the input value directly, so
// that a node starts from the current value when it becomes active.
void AnimationNetworkInstance::SmoothBlend1DInput( uint32_t blendIndex, float deltaTime )
{
	const auto& info = m_compiled->blend1Ds[blendIndex];
	auto& state = m_blend1DStates[blendIndex];
	const float target = m_floats[info.xSlot];
	const float previous = state.x;
	state.target = target;
	if( !state.active || info.smoothing == can::Blend1DSmoothing::None || !( info.smoothingSpeed > 0.f ) || !std::isfinite( previous ) || !std::isfinite( target ) )
	{
		state.x = target;
		state.velocity = 0.f;
		return;
	}
	if( !( deltaTime > 0.f ) )
	{
		return;
	}
	const float maxStep = info.smoothingSpeed * deltaTime;
	// Every smoothing mode needs a case; there is deliberately no default case
	switch( info.smoothing )
	{
	case can::Blend1DSmoothing::None:
		state.x = target;
		break;
	case can::Blend1DSmoothing::Linear:
		state.x = std::abs( target - previous ) <= maxStep ? target : previous + std::copysign( maxStep, target - previous );
		break;
	case can::Blend1DSmoothing::EaseInOut: {
		// Critically damped spring (Game Programming Gems 4, 1.10), limited to the smoothing speed
		const float smoothTime = EASE_IN_OUT_TIME_FRACTION * ( info.maxX - info.minX ) / info.smoothingSpeed;
		const float omega = 2.f / smoothTime;
		const float k = omega * deltaTime;
		const float decay = 1.f / ( 1.f + k + DAMPING_SQUARE * k * k + DAMPING_CUBE * k * k * k );
		const float change = previous - target;
		const float temp = ( state.velocity + omega * change ) * deltaTime;
		state.velocity = ( state.velocity - omega * temp ) * decay;
		float x = target + ( change + temp ) * decay;
		if( ( target > previous ) == ( x > target ) )
		{
			// Overshot the target
			x = target;
			state.velocity = 0.f;
		}
		if( std::abs( x - previous ) > maxStep )
		{
			x = previous + std::copysign( maxStep, x - previous );
			state.velocity = ( x - previous ) / deltaTime;
		}
		state.x = x;
		break;
	}
	}
}

void AnimationNetworkInstance::UpdateBlend1DSegment( uint32_t blendIndex )
{
	const auto& compiled = *m_compiled;
	const auto& info = compiled.blend1Ds[blendIndex];
	auto& state = m_blend1DStates[blendIndex];
	const auto segment = detail::FindBlend1DSegment( compiled.blend1DPositions + info.firstEntry, info.entryCount, state.x );
	state.lower = segment.lower;
	state.alpha = segment.alpha;
}

// Advances the shared phase of a synchronized Blend1D node. The cycle length is the duration of the contributing
// animations, weighted by their contribution; all animations play at the same phase.
void AnimationNetworkInstance::AdvanceSynchronizedBlend1D( uint32_t blendIndex, float timeDelta, bool loop )
{
	const auto& compiled = *m_compiled;
	const auto& info = compiled.blend1Ds[blendIndex];
	auto& state = m_blend1DStates[blendIndex];
	const auto* entries = compiled.blend1DEntries + info.firstEntry;
	float weightSum = 0.f;
	float durationSum = 0.f;
	const auto addContribution = [entries, &weightSum, &durationSum]( uint32_t entry, float weight ) {
		// Missing animations have no duration and don't change the cycle length
		const float duration = entries[entry].duration;
		if( weight > 0.f && duration > 0.f )
		{
			weightSum += weight;
			durationSum += weight * duration;
		}
	};
	addContribution( state.lower, 1.f - state.alpha );
	if( state.alpha > 0.f )
	{
		addContribution( state.lower + 1, state.alpha );
	}
	const bool wasEnded = state.ended;
	state.cycled = false;
	if( durationSum > 0.f )
	{
		const float phase = state.phase + timeDelta * weightSum / durationSum;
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
	}
}

// Restarts a Blend1D node: its x value takes the input value and a synchronized node starts at phase 0
void AnimationNetworkInstance::ResetBlend1D( uint32_t blendIndex )
{
	auto& state = m_blend1DStates[blendIndex];
	state = {};
	state.x = m_floats[m_compiled->blend1Ds[blendIndex].xSlot];
	state.target = state.x;
	UpdateBlend1DSegment( blendIndex );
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
	return m_output;
}

void AnimationNetworkInstance::GetPose( SkeletonPose& pose ) const
{
	if( !m_output )
	{
		return;
	}
	pose.skeleton = m_compiled->skeleton;
	pose.boneTransforms.assign( m_output, m_output + m_compiled->boneCount );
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
	case detail::PoseOpType::Blend1D:
		return { &Instance::MarkBlend1DInputs, &Instance::Blend1DCycles, &Instance::ExecuteBlend1D };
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

void AnimationNetworkInstance::MarkBlend1DInputs( uint32_t opIndex, bool needed )
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	auto& state = m_blend1DStates[op.data];
	state.active = needed;
	if( !needed )
	{
		return;
	}
	const float weight = m_opWeights[opIndex];
	const auto* inputs = compiled.switchInputs + op.firstInput;
	if( state.alpha < 1.f )
	{
		MarkInput( inputs[state.lower], weight * ( 1.f - state.alpha ) );
	}
	if( state.alpha > 0.f )
	{
		MarkInput( inputs[state.lower + 1], weight * state.alpha );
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
		if( current.finishBlend1D != can::NO_INDEX )
		{
			return IsBlend1DFinished( current.finishBlend1D );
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
	std::fill( m_playheads + info.firstSample, m_playheads + info.firstSample + info.sampleCount, detail::Playhead{} );
	for( uint32_t b = info.firstBlend1D; b < info.firstBlend1D + info.blend1DCount; ++b )
	{
		ResetBlend1D( b );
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

// Returns the input operation with the larger contribution to a Blend1D operation
uint32_t AnimationNetworkInstance::GetBlend1DDominantInput( uint32_t opIndex ) const
{
	const auto& op = m_compiled->poseOps[opIndex];
	const auto& state = m_blend1DStates[op.data];
	return m_compiled->switchInputs[op.firstInput + state.lower + ( state.alpha < HALF ? 0 : 1 )];
}

bool AnimationNetworkInstance::Blend1DCycles( uint32_t opIndex )
{
	const auto& op = m_compiled->poseOps[opIndex];
	if( m_compiled->blend1Ds[op.data].synchronized )
	{
		return m_blend1DStates[op.data].cycled;
	}
	// The cycle signal comes from the animation with the larger contribution
	return InputCycles( GetBlend1DDominantInput( opIndex ) );
}

// A synchronized node finishes when its phase reaches the end; otherwise it finishes with the animation that has the
// larger contribution
bool AnimationNetworkInstance::IsBlend1DFinished( uint32_t blendIndex ) const
{
	const auto& compiled = *m_compiled;
	const auto& info = compiled.blend1Ds[blendIndex];
	const auto& state = m_blend1DStates[blendIndex];
	if( info.synchronized )
	{
		return state.ended;
	}
	const auto entry = state.lower + ( state.alpha < HALF ? 0 : 1 );
	const auto sample = compiled.blend1DEntries[info.firstEntry + entry].sample;
	return sample != can::NO_INDEX && m_playheads[sample].ended;
}

void AnimationNetworkInstance::ExecuteBlend1D( uint32_t opIndex )
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	const auto& state = m_blend1DStates[op.data];
	const auto* inputs = compiled.switchInputs + op.firstInput;
	if( state.alpha <= 0.f )
	{
		PassThrough( opIndex, inputs[state.lower] );
		return;
	}
	if( state.alpha >= 1.f )
	{
		PassThrough( opIndex, inputs[state.lower + 1] );
		return;
	}
	auto* output = GetPoseSlot( op.outputSlot );
	detail::BlendTransforms( output, m_opOutputs[inputs[state.lower]], m_opOutputs[inputs[state.lower + 1]], compiled.boneCount, state.alpha );
	m_opOutputs[opIndex] = output;
}

bool AnimationNetworkInstance::GetBlend1DInput( uint32_t graphIndex, uint32_t nodeIndex, float& value, float& target ) const
{
	if( !IsValid() || !m_updated )
	{
		return false;
	}
	for( uint32_t b = 0; b < m_compiled->blend1DCount; ++b )
	{
		const auto& info = m_compiled->blend1Ds[b];
		if( info.graph == graphIndex && info.node == nodeIndex )
		{
			value = m_blend1DStates[b].x;
			target = m_blend1DStates[b].target;
			return true;
		}
	}
	return false;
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
	const Transform* blended = m_opOutputs[compiled.switchInputs[op.firstInput + layers[0].state]];
	for( uint32_t i = 1; i < state.layerCount; ++i )
	{
		const auto* pose = m_opOutputs[compiled.switchInputs[op.firstInput + layers[i].state]];
		detail::BlendTransforms( output, blended, pose, compiled.boneCount, Clamp01( layers[i].progress ) );
		blended = output;
	}
	m_opOutputs[opIndex] = output;
}

void AnimationNetworkInstance::ExecuteRestPose( uint32_t opIndex )
{
	m_opOutputs[opIndex] = m_compiled->skeleton->restTransforms.data();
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

// Uses the output of an input operation as the output of an operation
void AnimationNetworkInstance::PassThrough( uint32_t opIndex, uint32_t inputOpIndex )
{
	m_opOutputs[opIndex] = m_opOutputs[inputOpIndex];
}

void AnimationNetworkInstance::ExecuteSample( uint32_t opIndex )
{
	const auto& op = m_compiled->poseOps[opIndex];
	auto* output = GetPoseSlot( op.outputSlot );
	SampleAnimation( op.data, output );
	m_opOutputs[opIndex] = output;
}

void AnimationNetworkInstance::ExecuteBlend( uint32_t opIndex )
{
	const auto& compiled = *m_compiled;
	const auto& op = compiled.poseOps[opIndex];
	const float alpha = Clamp01( m_floats[op.floatSlot] );
	const auto* weights = op.boneWeights == can::NO_INDEX ? nullptr : compiled.boneWeights + static_cast<size_t>( op.boneWeights ) * compiled.boneCount;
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
	const auto* poseA = m_opOutputs[op.inputs[0]];
	const auto* poseB = m_opOutputs[op.inputs[1]];
	if( weights )
	{
		detail::BlendTransformsWeighted( output, poseA, poseB, weights, compiled.boneCount, alpha );
	}
	else
	{
		detail::BlendTransforms( output, poseA, poseB, compiled.boneCount, alpha );
	}
	m_opOutputs[opIndex] = output;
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
	const auto* pose = m_opOutputs[op.inputs[0]];
	const auto* base = m_opOutputs[op.inputs[1]];
	const auto* additive = m_opOutputs[op.inputs[2]];
	if( op.boneWeights != can::NO_INDEX )
	{
		const auto* weights = compiled.boneWeights + static_cast<size_t>( op.boneWeights ) * compiled.boneCount;
		detail::BlendAdditiveTransformsWeighted( output, pose, base, additive, weights, compiled.boneCount, alpha );
	}
	else
	{
		detail::BlendAdditiveTransforms( output, pose, base, additive, compiled.boneCount, alpha );
	}
	m_opOutputs[opIndex] = output;
}

void AnimationNetworkInstance::SampleAnimation( uint32_t sampleIndex, Transform* output )
{
	const auto& compiled = *m_compiled;
	const auto& sample = compiled.samples[sampleIndex];
	std::copy( compiled.skeleton->restTransforms.begin(), compiled.skeleton->restTransforms.end(), output );
	const float time = GetSampleTime( sampleIndex );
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
