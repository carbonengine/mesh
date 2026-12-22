// Copyright © 2026 CCP ehf.

#pragma once

#include "cmf/animation.h"
#include "cmf/animationmarkers.h"
#include "cmf/animationnetwork.h"
#include "cmf/bufferstreams.h"

#include "animationnetworkformat.h"

#include <ccpparser.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <vector>

// Internal representation of an animation network prepared for evaluation. A CompiledNetwork is built once per
// AnimationNetwork and shared by all AnimationNetworkInstance objects. Subgraphs are inlined, nodes are sorted in
// evaluation order and all data used during evaluation is stored in a single memory block.

namespace cmf::detail
{

/** Computes the layout of several arrays stored in one memory block. */
class BlockLayout
{
public:
	/** Reserves space for count elements of type T and returns their byte offset in the block. */
	template <typename T>
	size_t Add( size_t count )
	{
		static_assert( std::is_trivially_destructible_v<T>, "Block arrays are never destroyed" );
		static_assert( alignof( T ) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__, "Block memory is aligned to the default new alignment" );
		const size_t offset = ( m_size + alignof( T ) - 1 ) / alignof( T ) * alignof( T );
		m_size = offset + count * sizeof( T );
		return offset;
	}

	[[nodiscard]] size_t GetSize() const
	{
		return m_size;
	}

private:
	size_t m_size = 0;
};

/** Value-initializes count elements of type T at a byte offset of a block and returns a pointer to the first one. */
template <typename T>
T* ConstructArray( std::byte* block, size_t offset, size_t count )
{
	auto* first = reinterpret_cast<T*>( block + offset ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): the layout reserved properly aligned space for the array
	for( size_t i = 0; i < count; ++i )
	{
		new( static_cast<void*>( first + i ) ) T();
	}
	return first;
}

/** Index of the pose slot that refers to the skeleton rest pose instead of instance memory. */
constexpr uint32_t REST_POSE_SLOT = 0xfffffffe;

enum class PoseOpType : uint8_t
{
	Sample,
	RestPose,
	Blend,
	AdditiveBlend,
	Switch,
	RandomSwitch,
	StateMachine,
	BlendSpace,
	/** A RuntimeAnimation node: the animations played on the node over its pose input. */
	RuntimeAnimation,
	/** Number of operation types; not a valid operation type. */
	Count,
};

/** Properties of a pose operation type used when assigning pose slots. */
struct PoseOpTraits
{
	/** The operation writes its result to its own pose slot. */
	bool ownsSlot = false;
	/** The operation may output one of its inputs without copying it, which extends the lifetime of the input. */
	bool mayPassThrough = false;
};

/** Returns the properties of a pose operation type. */
inline PoseOpTraits GetPoseOpTraits( PoseOpType type )
{
	// Every operation type needs a case; there is deliberately no default case
	switch( type )
	{
	case PoseOpType::Sample:
		return { true, false };
	case PoseOpType::RestPose:
		return { false, false };
	case PoseOpType::Blend:
	case PoseOpType::AdditiveBlend:
	case PoseOpType::StateMachine:
	case PoseOpType::BlendSpace:
	case PoseOpType::RuntimeAnimation:
		return { true, true };
	case PoseOpType::Switch:
	case PoseOpType::RandomSwitch:
		return { false, true };
	case PoseOpType::Count:
		break;
	}
	return {};
}

/** Number of fixed pose inputs of an operation, see PoseOp::inputs. */
constexpr uint32_t POSE_OP_INPUT_COUNT = 3;

/** One pose producing operation. Pose inputs reference other operations by index. */
struct PoseOp
{
	PoseOpType type = PoseOpType::RestPose;
	/** Pose slot receiving the result; REST_POSE_SLOT or can::NO_INDEX for operations that pass an input through. */
	uint32_t outputSlot = can::NO_INDEX;
	/** Blend: poseA, poseB; AdditiveBlend: pose, base, additive; additive BlendSpace, RuntimeAnimation: pose. */
	std::array<uint32_t, POSE_OP_INPUT_COUNT> inputs = { can::NO_INDEX, can::NO_INDEX, can::NO_INDEX };
	/** Blend, AdditiveBlend, additive BlendSpace: alpha; Switch: selector. Float slot index. */
	uint32_t floatSlot = can::NO_INDEX;
	/** Blend, AdditiveBlend, additive BlendSpace: index of the bone weight array, or NO_INDEX. */
	uint32_t boneWeights = can::NO_INDEX;
	/** Sample: sample index; RandomSwitch: random switch index; StateMachine: state machine index; BlendSpace: blend
	* space index; RuntimeAnimation: runtime node index. */
	uint32_t data = can::NO_INDEX;
	/** Switch, RandomSwitch, StateMachine, BlendSpace: number of pose inputs (one per state for StateMachine, one per
	* animation for BlendSpace); their operation indices are in CompiledNetwork::switchInputs. */
	uint32_t inputCount = 0;
	/** Switch, RandomSwitch, StateMachine, BlendSpace: first entry in CompiledNetwork::switchInputs. */
	uint32_t firstInput = 0;
	/** AdditiveBlend, additive BlendSpace: space the differences are computed and applied in. */
	can::AdditiveSpace additiveSpace = can::AdditiveSpace::Local;
};

/** Debugging: an edge of the root network that carries a pose, identified by the input socket it connects to. */
struct DebugEdge
{
	uint32_t graph = can::NO_INDEX;
	uint32_t node = can::NO_INDEX;
	uint32_t socket = can::NO_INDEX;

	bool operator<( const DebugEdge& other ) const
	{
		return std::tie( graph, node, socket ) < std::tie( other.graph, other.node, other.socket );
	}

	bool operator==( const DebugEdge& other ) const
	{
		return graph == other.graph && node == other.node && socket == other.socket;
	}
};

/** Debugging: a pose input of an operation (or the output of the network) and the edges of the root network it
* follows to the operation producing the pose. */
struct DebugLink
{
	/** Range in CompiledNetwork::debugLinkEdges. */
	uint32_t firstEdge = 0;
	uint32_t edgeCount = 0;
};

/** Expression evaluation writing to a float slot, or a copy of a float slot. */
struct FloatOp
{
	/** Index in CompiledNetwork::programs, or NO_INDEX for a copy of the source slot. */
	uint32_t program = can::NO_INDEX;
	/** Float slot receiving the result. */
	uint32_t outputSlot = 0;
	/** Copies: float slot to copy. */
	uint32_t source = can::NO_INDEX;
	/** Copies: index of the override flag of the instance; the copy is skipped while a signal handler overrides the
	* value in the current update. */
	uint32_t override = can::NO_INDEX;
};

/** A signal the network reacts to: the signals of the root network followed by the signals with other names of the
* networks played by NetworkReference nodes. */
struct SignalInfo
{
	/** Name and argument names of the first declaration of the signal; they point into the loaded files. */
	std::string_view name;
	std::array<std::string_view, can::MAX_SIGNAL_ARGUMENTS> argumentNames;
	uint32_t argumentCount = 0;
	/** Range in CompiledNetwork::signalActions of the actions executed when the signal is triggered: the actions of
	* the root network followed by those of the referenced networks. */
	uint32_t firstAction = 0;
	uint32_t actionCount = 0;
};

/** A signal triggered on an instance, with its arguments. */
struct TriggeredSignal
{
	/** Index in CompiledNetwork::signals. */
	uint32_t signal = 0;
	std::array<float, can::MAX_SIGNAL_ARGUMENTS> arguments = {};
};

/** A SetParameter action of a signal. */
struct SignalActionInfo
{
	/** Index in CompiledNetwork::programs of the value expression. */
	uint32_t program = 0;
	/** Float slot receiving the value. */
	uint32_t slot = 0;
	/** Index of the parameter of the root network, which also keeps the value, or NO_INDEX for a parameter of a
	* referenced network. */
	uint32_t parameter = can::NO_INDEX;
	/** Parameters of referenced networks: index of the override flag that keeps the copy of the parameter input from
	* replacing the value in the current update. */
	uint32_t override = can::NO_INDEX;
	/** Range of the parameter; the value is clamped to it. */
	float minValue = 0.f;
	float maxValue = 0.f;
};

/** Identity of a scalar curve, which refers to its name without owning it: the target type of its animation channels
* (AnimationChannelTargetType::MorphTarget or Other) and their target name. Scalar curves of different types are
* different curves even if they have the same name. */
struct ScalarCurveId
{
	AnimationChannelTargetType type = AnimationChannelTargetType::MorphTarget;
	std::string_view name;
};

/** Scalar curves are ordered by type, then by name. */
inline bool operator<( const ScalarCurveId& a, const ScalarCurveId& b )
{
	return a.type != b.type ? a.type < b.type : a.name < b.name;
}

inline bool operator==( const ScalarCurveId& a, const ScalarCurveId& b )
{
	return a.type == b.type && a.name == b.name;
}

/** Identity of a scalar curve that owns its name, see ScalarCurveId. */
struct ScalarCurveKey
{
	AnimationChannelTargetType type = AnimationChannelTargetType::MorphTarget;
	std::string name;

	[[nodiscard]] ScalarCurveId Id() const
	{
		return { type, name };
	}
};

/** Curve of an animation bound to a bone or, for float curves, to a scalar curve. */
template <typename T>
struct CurveBinding
{
	ConstBufferElementStream<float> knots;
	ConstBufferElementStream<T> values;
	Interpolation interpolation = Interpolation::Linear;
	/** Vector3 curves: true for scale, false for position. */
	bool scale = false;
	/** Index of the bone, or of the scalar curve for float curves. */
	uint32_t bone = 0;
};

/** Animation sampled by a Sample operation. */
struct SampleInfo
{
	float duration = 0.f;
	/** Float slots of the time, loop and speed inputs. */
	uint32_t timeSlot = 0;
	uint32_t loopSlot = 0;
	uint32_t speedSlot = 0;
	/** The time input is connected: the sample uses it instead of its playhead. */
	bool timeConnected = false;
	can::SyncRole syncRole = can::SyncRole::WeightedLeader;
	/** Index of the sync group, or NO_INDEX if the sample isn't synchronized. */
	uint32_t syncGroup = can::NO_INDEX;
	/** Index of the blend space the sample plays an animation of, or NO_INDEX for AnimationSample nodes. The playheads
	* of blend space animations are advanced by their blend space. */
	uint32_t blendSpace = can::NO_INDEX;
	/** Index of the Sample operation of the sample. */
	uint32_t poseOp = can::NO_INDEX;
	/** Graph and node index of the AnimationSample node in the CAN file, or NO_INDEX if the node is in a referenced
	* network. */
	uint32_t graph = can::NO_INDEX;
	uint32_t node = can::NO_INDEX;
	/** Ranges in CompiledNetwork::vectorCurves and quaternionCurves. */
	uint32_t firstVectorCurve = 0;
	uint32_t vectorCurveCount = 0;
	uint32_t firstQuaternionCurve = 0;
	uint32_t quaternionCurveCount = 0;
	/** Range in CompiledNetwork::floatCurves. */
	uint32_t firstFloatCurve = 0;
	uint32_t floatCurveCount = 0;
	/** Index in CompiledNetwork::markerSets of the markers of the animation, or NO_INDEX if it isn't played with a CAM
	* file. */
	uint32_t markerSet = can::NO_INDEX;
	/** First entry of the sample in the range states of an instance: one per range of its marker set. */
	uint32_t firstRangeState = 0;
};

/** A marker of an animation played with a CAM file. */
struct MarkerInfo
{
	/** Time of the marker, clamped to the duration of the animation. */
	float time = 0.f;
	const cam::Marker* marker = nullptr;
};

/** A marker range of an animation played with a CAM file. */
struct RangeInfo
{
	/** Times of the range, clamped to the duration of the animation. */
	float beginTime = 0.f;
	float endTime = 0.f;
	const cam::MarkerRange* range = nullptr;
};

/** The markers and ranges of an animation of a CAM file. Samples playing the same animation of the same CAM file share
* its marker set, so the index of a marker or range in CompiledNetwork::markers or ranges identifies it in the whole
* network. */
struct MarkerSetInfo
{
	const cam::AnimationMarkers* markers = nullptr;
	/** Range in CompiledNetwork::markers, sorted by time; markers at the same time are in track order and then in file
	* order. */
	uint32_t firstMarker = 0;
	uint32_t markerCount = 0;
	/** Range in CompiledNetwork::ranges, in track order and then in file order. */
	uint32_t firstRange = 0;
	uint32_t rangeCount = 0;
};

/** Event tracking state of a sample with markers. */
struct SampleEventState
{
	/** Local time of the sample at the end of the last update. */
	float time = 0.f;
	/** Distance the playhead moved in the current update, unwrapped; valid if EVENT_EXACT_TRAVEL is set. For a
	* restarted sample, the distance it moved before the restart. */
	float travel = 0.f;
	/** Local time at which the sample restarted in the current update. */
	float restartTime = 0.f;
	/** EVENT_* flags. */
	uint8_t flags = 0;
};

/** The sample contributed to the pose in the last update. */
constexpr uint8_t EVENT_ACTIVE = 1;
/** SampleEventState::travel holds the exact distance the playhead moved; otherwise it is estimated from the times. */
constexpr uint8_t EVENT_EXACT_TRAVEL = 2;
/** The playhead restarted at 0 in the current update. */
constexpr uint8_t EVENT_RESTARTED = 4;
/** The playhead restarted while the sample didn't contribute to the pose and hasn't moved since; the markers at its
* start fire when it becomes active. */
constexpr uint8_t EVENT_RESTART_PENDING = 8;

struct RandomSwitchInfo
{
	/** First entry in CompiledNetwork::randomThresholds: cumulative, normalized input probabilities. */
	uint32_t firstThreshold = 0;
	/** Number of pose inputs. */
	uint32_t inputCount = 0;
	bool rerollOnActivate = false;
};

/** Playback state of a Sample operation. */
struct Playhead
{
	/** Local time in the animation. */
	float time = 0.f;
	/** The animation looped or reached its end during the last update. */
	bool cycled = false;
	/** A non-looping animation reached its end. */
	bool ended = false;
	/** Value of ended before the last update advanced the playhead. */
	bool wasEnded = false;
	/** The sample followed the leader of its sync group in the last update. */
	bool following = false;
};

/** State of a sync group. */
struct SyncGroupState
{
	/** Sample leading the group in the last update, or NO_INDEX if no member was active. */
	uint32_t leader = can::NO_INDEX;
	/** Phase of the leader in the last update, in [0, 1]. */
	float phase = 0.f;
	/** The group had a leader in the last update. */
	bool active = false;
	/** The leader finished a cycle in the last update. */
	bool cycled = false;
};

/** State of a RandomSwitch operation. */
struct RandomSwitchState
{
	/** Index of the selected input. */
	uint32_t selected = 0;
	/** The operation contributed to the pose in the last update. */
	bool active = false;
};

/** A blend space: a Blend1D, Blend2D, AdditiveBlend1D or AdditiveBlend2D node. The animations of one-dimensional
* blend spaces are sorted by position. */
struct BlendSpaceInfo
{
	/** Graph and node index of the node in the CAN file, or NO_INDEX if the node is in a referenced network. */
	uint32_t graph = can::NO_INDEX;
	uint32_t node = can::NO_INDEX;
	/** 1 for Blend1D and AdditiveBlend1D nodes, 2 for Blend2D and AdditiveBlend2D nodes. */
	uint32_t dimensions = 1;
	/** Range in CompiledNetwork::blendSpaceEntries and blendSpacePositions of the animations. */
	uint32_t firstEntry = 0;
	uint32_t entryCount = 0;
	/** Float slots of the x, y, loop and speed inputs; Blend1D nodes have no y input. */
	uint32_t xSlot = 0;
	uint32_t ySlot = can::NO_INDEX;
	uint32_t loopSlot = 0;
	uint32_t speedSlot = 0;
	float minX = 0.f;
	float maxX = 1.f;
	float minY = 0.f;
	float maxY = 1.f;
	/** Smoothing of the x and y inputs; Blend1D nodes don't smooth y. */
	float smoothingTimeX = 0.f;
	float smoothingTimeY = 0.f;
	can::BlendSmoothing smoothingX = can::BlendSmoothing::Linear;
	can::BlendSmoothing smoothingY = can::BlendSmoothing::Linear;
	bool synchronized = false;
	bool extrapolateSpeed = false;
	/** AdditiveBlend1D and AdditiveBlend2D nodes: the blended differences of the animations to their base poses are
	* added to the pose input of the BlendSpace operation. */
	bool additive = false;
	/** Blend2D nodes: index in CompiledNetwork::blend2DLayouts. */
	uint32_t layout = can::NO_INDEX;
};

/** An animation of a blend space. */
struct BlendSpaceEntryInfo
{
	/** Index of the Sample operation's sample, or NO_INDEX if the animation is missing and the entry plays the rest
	* pose. */
	uint32_t sample = can::NO_INDEX;
	/** Duration of the animation, 0 if it is missing. */
	float duration = 0.f;
	/** Additive blend spaces: index in CompiledNetwork::additiveBases of the base pose of the animation, prepared for
	* the additive space of the node (and in CompiledNetwork::additiveBaseCurves of its scalar curve values), or
	* NO_INDEX if the animation is missing and the entry adds nothing. */
	uint32_t base = can::NO_INDEX;
};

/** State of a blend space. */
struct BlendSpaceState
{
	/** Values of the inputs after smoothing; y is unused by Blend1D nodes. */
	float x = 0.f;
	float y = 0.f;
	/** Values of the inputs before smoothing, used by the last update. */
	float targetX = 0.f;
	float targetY = 0.f;
	/** Rate of change of the smoothed values in units per second, for EaseInOut smoothing. */
	float velocityX = 0.f;
	float velocityY = 0.f;
	/** Synchronized nodes: playback position of all animations, from 0 at the start to 1 at the end. */
	float phase = 0.f;
	/** The animations that contribute to the pose, by index within the node. */
	BlendContributors contributors;
	/** The node contributed to the pose in the last update. */
	bool active = false;
	/** Synchronized nodes: the animations finished a cycle in the last update. */
	bool cycled = false;
	/** Synchronized nodes: non-looping animations reached their end. */
	bool ended = false;
};

/** A RuntimeAnimation node of the root network. RuntimeAnimation nodes of referenced networks can't be played and pass
* their pose input through. */
struct RuntimeNodeInfo
{
	/** Name of the node; it points into the loaded file. A String can't be copied into the compiled block, because the
	* file may store it relative to its own address. */
	std::string_view name;
	/** Graph and node index of the node in the CAN file. */
	uint32_t graph = can::NO_INDEX;
	uint32_t node = can::NO_INDEX;
	/** Index of the RuntimeAnimation operation of the node. */
	uint32_t poseOp = can::NO_INDEX;
};

/** Maximum number of states a state machine blends at the same time; when a transition with a duration is taken while
* the stack is full, the oldest fading state is dropped. */
constexpr uint32_t MAX_STATE_MACHINE_LAYERS = 8;

struct StateMachineInfo
{
	/** Graph and node index of the StateMachine node in the CAN file. */
	uint32_t graph = can::NO_INDEX;
	uint32_t node = can::NO_INDEX;
	/** First entry in CompiledNetwork::states. */
	uint32_t firstState = 0;
	uint32_t stateCount = 0;
	uint32_t startState = 0;
	/** Float slot holding the time spent in the current state, read by transition expressions. */
	uint32_t stateTimeSlot = 0;
	/** Index of the StateMachine operation. */
	uint32_t poseOp = can::NO_INDEX;
	bool resumeOnActivate = false;
};

struct StateInfo
{
	/** Pose operation producing the pose of the state. */
	uint32_t poseOp = can::NO_INDEX;
	/** Range in CompiledNetwork::samples of the samples inside the state; their playheads restart when the state is
	* entered. */
	uint32_t firstSample = 0;
	uint32_t sampleCount = 0;
	/** Range in CompiledNetwork::blendSpaces of the blend spaces inside the state; they restart when the state is
	* entered. */
	uint32_t firstBlendSpace = 0;
	uint32_t blendSpaceCount = 0;
	/** Sample whose end finishes the state, or NO_INDEX. */
	uint32_t finishSample = can::NO_INDEX;
	/** Blend space whose end finishes the state, or NO_INDEX. If neither this nor finishSample is set, the state never
	* finishes. */
	uint32_t finishBlendSpace = can::NO_INDEX;
	/** Range in CompiledNetwork::transitions of the transitions leaving the state. */
	uint32_t firstTransition = 0;
	uint32_t transitionCount = 0;
};

struct TransitionInfo
{
	/** Index of the destination state within the state machine. */
	uint32_t target = 0;
	can::TransitionCondition condition = can::TransitionCondition::Expression;
	float duration = 0.f;
	float timeout = 0.f;
	/** Expression condition: index in CompiledNetwork::programs. Signal condition: index of the guard, or NO_INDEX
	* without guard. */
	uint32_t program = can::NO_INDEX;
	/** Signal condition: index in CompiledNetwork::signals. */
	uint32_t signal = can::NO_INDEX;
	/** Index of the transition in can::StateMachineNode::transitions. */
	uint32_t fileIndex = 0;
};

/** A state of a state machine being blended. */
struct StateMachineLayer
{
	/** Index of the state within the state machine. */
	uint32_t state = 0;
	/** Fade-in progress in [0, 1]; the layer fully covers the layers below it at 1. */
	float progress = 1.f;
	/** Fade-in duration in seconds. */
	float duration = 0.f;
	/** Index in CompiledNetwork::transitions of the transition that entered the state, or NO_INDEX for the start
	* state. */
	uint32_t transition = can::NO_INDEX;
};

/** State of a StateMachine operation. Its layers are in a separate array, MAX_STATE_MACHINE_LAYERS per machine. */
struct StateMachineState
{
	/** Time spent in the current state. */
	float stateTime = 0.f;
	/** Number of layers; the last one is the current state. */
	uint32_t layerCount = 0;
	/** The operation contributed to the pose in the last update. */
	bool active = false;
	/** The machine has entered its start state at least once. */
	bool started = false;
};

/** Byte offsets of the arrays in the memory block of an instance. */
struct InstanceLayout
{
	size_t size = 0;
	size_t parameters = 0;
	size_t floatSlots = 0;
	size_t playheads = 0;
	size_t vectorCaches = 0;
	size_t quaternionCaches = 0;
	size_t floatCurveCaches = 0;
	size_t randomStates = 0;
	size_t stateMachineStates = 0;
	size_t stateMachineLayers = 0;
	size_t blendSpaceStates = 0;
	size_t opOutputs = 0;
	size_t opFlags = 0;
	size_t opSelections = 0;
	size_t opWeights = 0;
	size_t syncGroups = 0;
	size_t poseSlots = 0;
	size_t sampleEventStates = 0;
	size_t rangeStates = 0;
	size_t rangeCounts = 0;
	size_t overrides = 0;
	size_t arena = 0;
};

/** Evaluation data of an animation network. All arrays are stored in one memory block. */
struct CompiledNetwork // NOLINT(clang-analyzer-optin.performance.Padding): one object per network; fields are grouped by meaning
{
	std::unique_ptr<std::byte[]> block; // NOLINT(cppcoreguidelines-avoid-c-arrays,modernize-avoid-c-arrays): owner of the raw memory block

	/** The network skeleton, or nullptr for networks without one; they have no bones and only animate scalar curves. */
	const Skeleton* skeleton = nullptr;
	uint32_t boneCount = 0;
	/** Scalar curves animated by the network, sorted (see ScalarCurveId). Every pose holds one value per scalar curve
	* after its bone transforms (see AnimationNetwork::GetScalarCurveName). */
	std::vector<ScalarCurveKey> scalarCurveKeys;
	uint32_t scalarCurveCount = 0;
	const can::Parameter* parameters = nullptr;

	/** Float slots: parameters, then constants, then expression results and copies, then the state time of each state
	* machine, then the network time, then the MAX_SIGNAL_ARGUMENTS arguments of the signal being handled. */
	uint32_t parameterCount = 0;
	uint32_t constantCount = 0;
	uint32_t floatSlotCount = 0;
	/** Float slot holding the total time passed to the instance, read by expressions. */
	uint32_t networkTimeSlot = 0;
	/** First of the float slots holding the arguments of the signal being handled, read by the expressions of signal
	* actions and transition guards. */
	uint32_t signalArgumentSlot = 0;
	/** Number of parameters of referenced networks that signal actions set; each has an override flag. */
	uint32_t overrideCount = 0;
	const float* constants = nullptr;

	const FloatOp* floatOps = nullptr;
	uint32_t floatOpCount = 0;
	/** Expressions of Expression nodes (evaluated by floatOps) followed by transition conditions and signal actions;
	* the bytecode of each program is a separate allocation of the parser. */
	std::vector<CcpParser::Program> programs;

	std::vector<SignalInfo> signals;
	std::vector<SignalActionInfo> signalActions;
	size_t arenaSize = 0;

	/** Pose operations in evaluation order; the last one produces the output pose. */
	const PoseOp* poseOps = nullptr;
	uint32_t poseOpCount = 0;
	const uint32_t* switchInputs = nullptr;
	uint32_t poseSlotCount = 0;

	const SampleInfo* samples = nullptr;
	uint32_t sampleCount = 0;
	/** Number of sync groups used by the samples. */
	uint32_t syncGroupCount = 0;
	const CurveBinding<Vector3>* vectorCurves = nullptr;
	uint32_t vectorCurveCount = 0;
	const CurveBinding<Vector4>* quaternionCurves = nullptr;
	uint32_t quaternionCurveCount = 0;
	const CurveBinding<float>* floatCurves = nullptr;
	uint32_t floatCurveCount = 0;

	const MarkerSetInfo* markerSets = nullptr;
	uint32_t markerSetCount = 0;
	const MarkerInfo* markers = nullptr;
	uint32_t markerCount = 0;
	const RangeInfo* ranges = nullptr;
	uint32_t rangeCount = 0;
	/** Number of range states of an instance: the sum of the range counts of the marker sets of all samples. */
	uint32_t rangeStateCount = 0;

	const RandomSwitchInfo* randomSwitches = nullptr;
	uint32_t randomSwitchCount = 0;
	const float* randomThresholds = nullptr;

	const StateMachineInfo* stateMachines = nullptr;
	uint32_t stateMachineCount = 0;
	const StateInfo* states = nullptr;
	const TransitionInfo* transitions = nullptr;

	const RuntimeNodeInfo* runtimeNodes = nullptr;
	uint32_t runtimeNodeCount = 0;

	const BlendSpaceInfo* blendSpaces = nullptr;
	uint32_t blendSpaceCount = 0;
	const BlendSpaceEntryInfo* blendSpaceEntries = nullptr;
	/** Positions of the animations of Blend1D nodes, sorted within each node; 0 for Blend2D nodes. */
	const float* blendSpacePositions = nullptr;
	/** Triangulations of the Blend2D nodes. */
	std::vector<Blend2DLayout> blend2DLayouts;
	/** Base poses of the animations of additive blend spaces, boneCount transforms each, prepared for the additive
	* space of their node: the inverses of the base poses for AdditiveSpace::Local, otherwise the result of
	* MakeModelAdditiveBases. */
	const Transform* additiveBases = nullptr;
	/** Scalar curve values of the base poses in additiveBases, scalarCurveCount values each. */
	const float* additiveBaseCurves = nullptr;

	/** True if an operation computes additive differences in model space; instances then need scratch memory for
	* model space transforms. */
	bool modelSpaceAdditive = false;

	/** Bone weight arrays, GetWeightStride() values each: the weights of the bones followed by the weights of the
	* scalar curves. */
	const float* boneWeights = nullptr;
	/** Weight of each bone weight array for scalar curves the network doesn't animate, which runtime animations add to
	* instances: the weight the array gives to scalar curves it doesn't list. */
	std::vector<float> curveDefaultWeights;

	InstanceLayout instanceLayout;

	/** Debugging (see AnimationNetworkDebugView): the edges of the root network that carry poses, sorted. */
	std::vector<DebugEdge> debugEdges;
	/** Pose inputs and the edges they follow; the edges are indices in debugEdges. */
	std::vector<DebugLink> debugLinks;
	std::vector<uint32_t> debugLinkEdges;
	/** Index in debugLinks of each fixed pose input of each operation, POSE_OP_INPUT_COUNT per operation, or NO_INDEX
	* if the input follows no edge of the root network. */
	std::vector<uint32_t> debugOpInputLinks;
	/** Index in debugLinks of each entry of switchInputs, or NO_INDEX. */
	std::vector<uint32_t> debugSwitchInputLinks;
	/** Index in debugLinks of the output of the network, or NO_INDEX. */
	uint32_t debugOutputLink = can::NO_INDEX;

	/** Number of values in each bone weight array. */
	[[nodiscard]] size_t GetWeightStride() const
	{
		return static_cast<size_t>( boneCount ) + scalarCurveCount;
	}
};

/** An animation prepared for the RuntimeAnimation nodes of a network (see AnimationNetwork::PrepareRuntimeAnimation):
* its curves bound to the bones and scalar curves of the network and its markers. */
struct RuntimeAnimationData
{
	/** The network the animation was prepared for, and its load; the bindings are only valid for it. */
	const AnimationNetwork* network = nullptr;
	uint32_t loadId = 0;
	std::string_view name;
	float duration = 0.f;
	std::vector<CurveBinding<Vector3>> vectorCurves;
	std::vector<CurveBinding<Vector4>> quaternionCurves;
	std::vector<CurveBinding<float>> floatCurves;
	/** Scalar curves the animation animates that the network doesn't; instances that play the animation add them. The
	* names point into the animation. */
	std::vector<ScalarCurveId> extraCurveKeys;
	/** Curves of the scalar curves in extraCurveKeys; their bone is an index in extraCurveKeys. */
	std::vector<CurveBinding<float>> extraFloatCurves;
	/** The animation animates every bone and every scalar curve of the network. It hides its pose input completely at
	* full weight if it also animates every scalar curve that runtime animations added to the instance. */
	bool coversPose = false;
	/** Markers of the animation, or nullptr if it is played without markers. */
	const cam::AnimationMarkers* markers = nullptr;
	/** Index in CompiledNetwork::markerSets of a marker set with the same markers and times, or can::NO_INDEX. When it
	* is set, the animation reports the markers and ranges of the network, so that crossings of the same marker and
	* ranges held by animations of the network and runtime animations are merged; markerInfos and rangeInfos are empty
	* then. */
	uint32_t compiledMarkerSet = can::NO_INDEX;
	/** Markers sorted by time and ranges, like the ones of a MarkerSetInfo. */
	std::vector<MarkerInfo> markerInfos;
	std::vector<RangeInfo> rangeInfos;
};

/** Returns the index of a scalar curve in sorted scalar curves, or can::NO_INDEX. */
uint32_t FindScalarCurve( const std::vector<ScalarCurveKey>& scalarCurveKeys, const ScalarCurveId& id );

/** Returns the scalar curve an animation channel animates; the channel must be a scalar curve channel (see
* IsScalarCurveChannel). The name points into the animation. */
ScalarCurveId GetScalarCurveId( const AnimationChannel& channel );

/** A float curve of an animation that isn't bound to a scalar curve, with its scalar curve. */
struct UnboundFloatCurve
{
	ScalarCurveId id;
	CurveBinding<float> curve;
};

/** Binds the curves of an animation played with the markers of a CAM file (which may be nullptr) to the bones of a
* skeleton (which may be nullptr) and to the sorted scalar curves, appending them to the curve arrays. The scalar
* curves are those of ForEachScalarCurve. Channels of bones that are not found are ignored, and so are scalar curves
* that are not found unless unboundFloatCurves is given: they are appended to it, with bone set to 0. */
void BindAnimationCurves( const Animation& animation, const cam::AnimationMarkers* markers, const Skeleton* skeleton, const std::vector<ScalarCurveKey>& scalarCurveKeys, std::vector<CurveBinding<Vector3>>& vectorCurves, std::vector<CurveBinding<Vector4>>& quaternionCurves, std::vector<CurveBinding<float>>& floatCurves, std::vector<UnboundFloatCurve>* unboundFloatCurves = nullptr );

/** Returns true for channels animating a scalar curve: MorphTarget and Other channels with a target name and a curve
* with one value per key. */
bool IsScalarCurveChannel( const Animation& animation, const AnimationChannel& channel );

/** Calls visit( id, curve ) for each scalar curve of an animation played with the markers of a CAM file (which may be
* nullptr): the scalar curve channels of the animation, except the Other channels replaced by a curve of the markers
* with the same name, then the curves of the markers as Other curves. The names point into the animation and the CAM
* file. */
template <typename Visit>
void ForEachScalarCurve( const Animation& animation, const cam::AnimationMarkers* markers, const Visit& visit )
{
	for( const auto& channel : animation.channels )
	{
		if( !IsScalarCurveChannel( animation, channel ) )
		{
			continue;
		}
		const bool replaced = markers != nullptr && channel.targetType == AnimationChannelTargetType::Other && cam::FindCurve( *markers, ToStdStringView( channel.target ) ) != nullptr;
		if( !replaced )
		{
			visit( GetScalarCurveId( channel ), animation.curves[channel.curveIndex] );
		}
	}
	if( markers == nullptr )
	{
		return;
	}
	for( const auto& track : markers->tracks )
	{
		for( const auto& curve : track.curves )
		{
			visit( ScalarCurveId{ AnimationChannelTargetType::Other, ToStdStringView( curve.name ) }, curve.curve );
		}
	}
}

/** Appends the markers and ranges of an animation of a CAM file, with times clamped to the duration of the animation:
* the markers sorted by time (markers at the same time in track order and then in file order), the ranges in track
* order and then in file order. */
void AppendMarkerInfos( const cam::AnimationMarkers& file, float duration, std::vector<MarkerInfo>& markers, std::vector<RangeInfo>& ranges );

/** State of an asset requested by an AnimationNetwork. */
enum class LoadState : uint8_t
{
	/** Not requested: the asset is not used, or not used by this network (for example, the skeleton of a referenced
	* network). */
	Unused,
	Pending,
	Loaded,
	Failed,
};

/** A network loaded by an AnimationNetwork: a network of the loaded file or of a referenced CAN file. */
struct LoadedNetwork
{
	const can::NetworkData* data = nullptr;
	/** Index in AnimationNetwork::Impl::m_files of the file containing the network. */
	uint32_t file = 0;
	/** Loaded CMF data and state of each entry in NetworkData::assets; CAN files have the Unused state. For a CAM file,
	* the data is the CMF file it references, and the asset is loaded when both files are. */
	std::vector<const cmf::Data*> assetData;
	std::vector<LoadState> assetStates;
	/** Contents of each entry in NetworkData::assets that is a loaded CAM file, otherwise nullptr. The CMF file it
	* references is requested once the CAM file is loaded, so it must be released if this is set. */
	std::vector<const cam::MarkerFile*> assetMarkers;
	/** For each entry in NetworkData::assets that is a CAN file, its index in AnimationNetwork::Impl::m_files, otherwise
	* can::NO_INDEX. */
	std::vector<uint32_t> assetFiles;
};

/** A CAN file loaded by an AnimationNetwork: the loaded file or a file referenced by a NetworkReference node. */
struct LoadedNetworkFile
{
	/** Asset path; empty for the file passed to AnimationNetwork::Load. */
	std::string path;
	LoadState state = LoadState::Pending;
	/** Index in AnimationNetwork::Impl::m_networks of the root network of the file once it is loaded, or can::NO_INDEX. */
	uint32_t firstNetwork = can::NO_INDEX;
};

/** Gives the network compiler and instances access to the networks loaded by an AnimationNetwork. Networks are identified by their
* index in the loaded networks; 0 is the root network. */
struct NetworkAccess
{
	static const can::NetworkData& GetData( const AnimationNetwork& network, uint32_t networkIndex );
	/** Returns the animation of a sample node of a network, or nullptr. */
	static const Animation* GetAnimation( const AnimationNetwork& network, uint32_t networkIndex, const can::AnimationSampleNode& node );
	/** Returns the animation of a Blend1D entry of a network, or nullptr. */
	static const Animation* GetAnimation( const AnimationNetwork& network, uint32_t networkIndex, const can::Blend1DEntry& entry );
	/** Returns the animation of a Blend2D entry of a network, or nullptr. */
	static const Animation* GetAnimation( const AnimationNetwork& network, uint32_t networkIndex, const can::Blend2DEntry& entry );
	/** Returns the animation of an AdditiveBlend1D entry of a network, or nullptr. */
	static const Animation* GetAnimation( const AnimationNetwork& network, uint32_t networkIndex, const can::AdditiveBlend1DEntry& entry );
	/** Returns the animation of an AdditiveBlend2D entry of a network, or nullptr. */
	static const Animation* GetAnimation( const AnimationNetwork& network, uint32_t networkIndex, const can::AdditiveBlend2DEntry& entry );
	/** Returns the contents of an asset of a network if it is a loaded CAM file, otherwise nullptr. */
	static const cam::MarkerFile* GetMarkers( const AnimationNetwork& network, uint32_t networkIndex, uint32_t assetIndex );
	/** Returns the path of an asset of a network. */
	static std::string_view GetAssetPath( const AnimationNetwork& network, uint32_t networkIndex, uint32_t assetIndex );
	/** Returns the network played by a NetworkReference node, or can::NO_INDEX if it is not set, not loaded or can't be
	* played because it has errors. */
	static uint32_t GetPlayedNetwork( const AnimationNetwork& network, uint32_t networkIndex, const can::NetworkReferenceNode& node );
	/** Returns the evaluation data shared by the instances of a network, or nullptr if it isn't ready. */
	static const CompiledNetwork* GetCompiled( const AnimationNetwork& network );
	/** Returns the identifier of the current Load call of a network; instances and runtime animations created before
	* the network was loaded again are invalid. */
	static uint32_t GetLoadId( const AnimationNetwork& network );
	/** Returns the data of a prepared runtime animation. */
	static const RuntimeAnimationData& GetRuntimeData( const RuntimeAnimation& animation );
};

/** Checks the syntax of the expressions of a network: Expression nodes, transition expressions and guards and signal
* actions. Used for referenced networks, which are only compiled as part of the root network. */
void CollectExpressionErrors( const can::NetworkData& data, const std::string& prefix, std::vector<std::string>& errors );

/** Builds the evaluation data of a network whose assets are loaded and that has no errors.
* @param errors Receives descriptions of problems found while compiling, such as invalid expressions.
* @return The compiled network, or nullptr if errors were found. */
std::unique_ptr<CompiledNetwork> CompileNetwork( const AnimationNetwork& network, std::vector<std::string>& errors );

/** Returns the memory layout of instances of a compiled network. */
InstanceLayout ComputeInstanceLayout( const CompiledNetwork& compiled );

}
