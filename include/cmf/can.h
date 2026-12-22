// Copyright © 2026 CCP ehf.

#pragma once

#include "cmf.h"
#include "span.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

/** @file
* Data structures of the CAN (Carbon Animation Network) binary file format.
*
* A CAN file consists of a Header, a Network section holding a Networks structure and an optional Metadata section
* holding a cmf::Metadata structure. Networks holds the root network and the networks embedded in the file, each one a
* NetworkData structure. Skeletons and animations embedded in a network are stored in its NetworkData as CMF structures. Like CMF, all structures are stored as-is, with Span members encoded as self-relative offsets
* (see PointersToOffsets), so the data can be used directly from the loaded file buffer.
*/

namespace cmf::can
{

/** File signature: the bytes "canf". */
constexpr uint32_t FILE_SIGNATURE = 0x666e6163;

namespace v1
{

constexpr uint32_t FILE_VERSION = 1;

/** Value of index fields that don't reference anything. */
constexpr uint32_t NO_INDEX = 0xffffffff;

/** @brief Type of data that flows through an animation network edge. */
enum class SocketType : uint8_t
{
	/** Skeleton pose: one local transform per skeleton bone. */
	Pose,
	/** Per-bone blend weights: one weight per skeleton bone. */
	BoneWeights,
	/** Single floating point value. */
	Float,
};

/** @brief Type of an animation network node.
*
* Input and output sockets of each node type (in socket index order):
*
* | Type             | Inputs                                                            | Outputs                              |
* |------------------|-------------------------------------------------------------------|--------------------------------------|
* | Output           | pose (Pose; declared type in subgraphs)                           | -                                    |
* | SubgraphInput    | -                                                                 | value (declared type)                |
* | Parameter        | -                                                                 | value (Float)                        |
* | AnimationSample  | time (Float), loop (Float), speed (Float)                         | pose (Pose)                          |
* | RestPose         | -                                                                 | pose (Pose)                          |
* | Blend            | poseA (Pose), poseB (Pose), alpha (Float), weights (BoneWeights)  | pose (Pose)                          |
* | Switch           | selector (Float), pose0..poseN-1 (Pose)                           | pose (Pose)                          |
* | RandomSwitch     | pose0..poseN-1 (Pose)                                             | pose (Pose)                          |
* | AdditiveBlend    | pose, base, additive (Pose), alpha (Float), weights (BoneWeights) | pose (Pose)                          |
* | NamedBoneWeights | -                                                                 | weights (BoneWeights)                |
* | BoneWeights      | -                                                                 | weights (BoneWeights)                |
* | Subgraph         | one per SubgraphInput node of the subgraph                        | one per Output node of the subgraph  |
* | Expression       | one Float input per expression input name                         | value (Float)                        |
* | StateMachine     | -                                                                 | pose (Pose)                          |
* | NetworkReference | one Float input per referenced parameter (ReferenceInput)         | pose (Pose)                          |
* | Blend1D          | x (Float; named by Blend1DNode::inputName), loop (Float), speed (Float) | pose (Pose)                |
* | Blend2D          | x, y (Float; named by the Blend2DNode), loop (Float), speed (Float) | pose (Pose)                    |
* | AdditiveBlend1D  | x, loop, speed (Float, as Blend1D), pose (Pose), alpha (Float), weights (BoneWeights) | pose (Pose)  |
* | AdditiveBlend2D  | x, y, loop, speed (Float, as Blend2D), pose (Pose), alpha (Float), weights (BoneWeights) | pose (Pose) |
* | RuntimeAnimation | pose (Pose)                                                       | pose (Pose)                          |
*
* When adding a node type, the compiler reports every switch statement that needs a new case: switch statements
* over node types have no default case, and the library is built with missing enum cases reported as errors
* (MSVC C4062, clang/GCC -Wswitch). After IsDefinedNodeType is updated, a static_assert fails until the new type is
* also added to NODE_TYPES.
*
* Pose inputs must be connected. Float inputs that are not connected use a per-input constant value. BoneWeights
* inputs are optional: when not connected, the blend applies to all bones uniformly. The time input of
* AnimationSample uses the node's playhead (advanced by speed) unless an edge is connected to it. Blend1D, Blend2D,
* AdditiveBlend1D and AdditiveBlend2D nodes have no time input: their animations always use their playheads.
*/
enum class NodeType : uint8_t
{
	Output,
	SubgraphInput,
	Parameter,
	AnimationSample,
	RestPose,
	Blend,
	Switch,
	RandomSwitch,
	AdditiveBlend,
	NamedBoneWeights,
	BoneWeights,
	Subgraph,
	Expression,
	StateMachine,
	NetworkReference,
	Blend1D,
	Blend2D,
	AdditiveBlend1D,
	AdditiveBlend2D,
	RuntimeAnimation,
};

/** @brief Returns true if the value is one of the NodeType enumerators.
*
* Use it to check node types read from untrusted data.
*/
constexpr bool IsDefinedNodeType( NodeType type )
{
	// No default case: the compiler reports a node type that is missing here
	switch( type )
	{
	case NodeType::Output:
	case NodeType::SubgraphInput:
	case NodeType::Parameter:
	case NodeType::AnimationSample:
	case NodeType::RestPose:
	case NodeType::Blend:
	case NodeType::Switch:
	case NodeType::RandomSwitch:
	case NodeType::AdditiveBlend:
	case NodeType::NamedBoneWeights:
	case NodeType::BoneWeights:
	case NodeType::Subgraph:
	case NodeType::Expression:
	case NodeType::StateMachine:
	case NodeType::NetworkReference:
	case NodeType::Blend1D:
	case NodeType::Blend2D:
	case NodeType::AdditiveBlend1D:
	case NodeType::AdditiveBlend2D:
	case NodeType::RuntimeAnimation:
		return true;
	}
	return false;
}

/** @brief All node types in enum order. The value of each node type is its index in the array. */
constexpr std::array<NodeType, 20> NODE_TYPES = {
	NodeType::Output,
	NodeType::SubgraphInput,
	NodeType::Parameter,
	NodeType::AnimationSample,
	NodeType::RestPose,
	NodeType::Blend,
	NodeType::Switch,
	NodeType::RandomSwitch,
	NodeType::AdditiveBlend,
	NodeType::NamedBoneWeights,
	NodeType::BoneWeights,
	NodeType::Subgraph,
	NodeType::Expression,
	NodeType::StateMachine,
	NodeType::NetworkReference,
	NodeType::Blend1D,
	NodeType::Blend2D,
	NodeType::AdditiveBlend1D,
	NodeType::AdditiveBlend2D,
	NodeType::RuntimeAnimation,
};

namespace detail
{
// True if NODE_TYPES lists the node types in enum order and there is no defined node type after the last one
constexpr bool NodeTypesAreComplete()
{
	size_t index = 0;
	for( const auto type : NODE_TYPES )
	{
		if( static_cast<size_t>( type ) != index++ || !IsDefinedNodeType( type ) )
		{
			return false;
		}
	}
	return !IsDefinedNodeType( static_cast<NodeType>( NODE_TYPES.size() ) );
}
} // namespace detail

static_assert( detail::NodeTypesAreComplete(), "NODE_TYPES must list every NodeType in enum order" );

// NOLINTBEGIN(cppcoreguidelines-missing-std-forward): EnumerateMembers follows the CMF reflection pattern used by cmf::EnumerateMembers

/** @brief Reference to an input or output socket of a node in the same graph. */
struct SocketRef
{
	/** Index of the node in Graph::nodes. */
	uint32_t node = NO_INDEX;
	/** Socket index within the node's inputs or outputs. */
	uint32_t socket = 0;

	static constexpr std::string_view TypeName = "SocketRef";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, node, "node" );
		visitor( *this, socket, "socket" );
	}
};

/** @brief Directed edge from an output socket to an input socket. */
struct Edge
{
	SocketRef from;
	SocketRef to;

	static constexpr std::string_view TypeName = "Edge";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, from, "from" );
		visitor( *this, to, "to" );
	}
};

/** @brief Weight of a single bone, referenced by name. */
struct NamedBoneWeight
{
	String bone;
	float weight = 1.f;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint32_t reserved = 0;

	static constexpr std::string_view TypeName = "NamedBoneWeight";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, bone, "bone" );
		visitor( *this, weight, "weight" );
	}
};

/** @brief Animation network node: the data common to all node types.
*
* Node type specific data is stored in the per-type tables of the Graph (see Graph::animationSamples and the other
* tables) and referenced by dataIndex. Node types without specific data (RestPose, Blend) have dataIndex set to
* NO_INDEX.
*/
struct Node
{
	NodeType type = NodeType::RestPose;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint8_t reserved0 = 0;
	uint8_t reserved1 = 0;
	uint8_t reserved2 = 0;
	/** Index of the node data in the Graph table for the node type, or NO_INDEX. */
	uint32_t dataIndex = NO_INDEX;
	/** Optional display name. */
	String name;
	/** Constant values of the node inputs, used for Float inputs without an incoming edge. One value per input. */
	Span<float> inputConstants;

	static constexpr std::string_view TypeName = "Node";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, type, "type" );
		visitor( *this, dataIndex, "dataIndex" );
		visitor( *this, name, "name" );
		visitor( *this, inputConstants, "inputConstants" );
	}
};

/** @brief Data of SubgraphInput and Output nodes: a socket of the graph interface. */
struct InterfaceNode
{
	/** Socket type. The Output node of the root graph is always a Pose. */
	SocketType type = SocketType::Pose;
	/** Reserved, always 0. */
	uint8_t reserved0 = 0;
	uint8_t reserved1 = 0;
	uint8_t reserved2 = 0;
	uint32_t reserved3 = 0;
	/** Socket name. */
	String name;

	static constexpr std::string_view TypeName = "InterfaceNode";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, type, "type" );
		visitor( *this, name, "name" );
	}
};

/** @brief Data of Parameter nodes. */
struct ParameterNode
{
	/** Index in NetworkData::parameters. */
	uint32_t parameterIndex = NO_INDEX;

	static constexpr std::string_view TypeName = "ParameterNode";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, parameterIndex, "parameterIndex" );
	}
};

/** @brief Role of an AnimationSample node in its sync group: whether it can lead the group.
*
* The leader of a sync group is chosen among the active members (members with a weight above 0 in the pose): a Leader
* if there is one, otherwise the WeightedLeader with the largest weight, otherwise any member. All other members follow
* the playback phase of the leader.
*/
enum class SyncRole : uint8_t
{
	/** Leads the group when it has the largest weight among the WeightedLeader members and no Leader is active. */
	WeightedLeader,
	/** Leads the group whenever it is active. */
	Leader,
	/** Never leads the group while another member is active. */
	Follower,
};

/** @brief Returns true if the value is one of the SyncRole enumerators.
*
* Use it to check sync roles read from untrusted data.
*/
constexpr bool IsDefinedSyncRole( SyncRole role )
{
	// No default case: the compiler reports a role that is missing here
	switch( role )
	{
	case SyncRole::WeightedLeader:
	case SyncRole::Leader:
	case SyncRole::Follower:
		return true;
	}
	return false;
}

/** @brief Data of AnimationSample nodes. */
struct AnimationSampleNode
{
	/** Index in NetworkData::assets of the external CMF file containing the animation, or NO_INDEX. */
	uint32_t assetIndex = NO_INDEX;
	/** Index in NetworkData::animations of the embedded animation, or NO_INDEX. At most one of assetIndex and
	* embeddedAnimation is set; if neither is, the node has no animation. */
	uint32_t embeddedAnimation = NO_INDEX;
	/** Animation name in the external file; empty selects the first animation. For embedded animations, the name the
	* animation was referenced by, kept for diagnostics. */
	String animationName;
	/** Name of the sync group; empty if the node isn't synchronized. All AnimationSample nodes of an instance with the
	* same sync group, including the nodes of referenced networks, play in the same phase. */
	String syncGroup;
	/** Role of the node in its sync group. */
	SyncRole syncRole = SyncRole::WeightedLeader;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint8_t reserved0 = 0;
	uint8_t reserved1 = 0;
	uint8_t reserved2 = 0;
	uint32_t reserved3 = 0;

	static constexpr std::string_view TypeName = "AnimationSampleNode";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, assetIndex, "assetIndex" );
		visitor( *this, embeddedAnimation, "embeddedAnimation" );
		visitor( *this, animationName, "animationName" );
		visitor( *this, syncGroup, "syncGroup" );
		visitor( *this, syncRole, "syncRole" );
	}
};

/** @brief Data of Switch nodes. */
struct SwitchNode
{
	/** Number of pose inputs. */
	uint32_t poseInputCount = 0;

	static constexpr std::string_view TypeName = "SwitchNode";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, poseInputCount, "poseInputCount" );
	}
};

/** RandomSwitchNode flag: pick a new input when the node becomes active after being inactive. */
constexpr uint32_t RANDOM_SWITCH_REROLL_ON_ACTIVATE = 1;

/** @brief Data of RandomSwitch nodes. */
struct RandomSwitchNode
{
	/** Number of pose inputs. */
	uint32_t poseInputCount = 0;
	/** Combination of RANDOM_SWITCH_* flags. */
	uint32_t flags = 0;
	/** Relative probability of each pose input. Empty means uniform. */
	Span<float> weights;

	static constexpr std::string_view TypeName = "RandomSwitchNode";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, poseInputCount, "poseInputCount" );
		visitor( *this, flags, "flags" );
		visitor( *this, weights, "weights" );
	}
};

/** @brief Data of NamedBoneWeights nodes. */
struct NamedBoneWeightsNode
{
	/** Name of the skeleton bone mask. */
	String maskName;
	/** Weight of all scalar curves (MorphTarget and Other channels); skeleton bone masks only weight bones. */
	float curveWeight = 0.f;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint32_t reserved = 0;

	static constexpr std::string_view TypeName = "NamedBoneWeightsNode";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, maskName, "maskName" );
		visitor( *this, curveWeight, "curveWeight" );
	}
};

/** @brief Data of BoneWeights nodes. */
struct BoneWeightsNode
{
	/** Weight of bones not listed in weights. */
	float defaultWeight = 0.f;
	/** Weight of scalar curves not listed in curveWeights. */
	float curveDefaultWeight = 0.f;
	/** Weights of individual bones. */
	Span<NamedBoneWeight> weights;
	/** Weights of individual scalar curves; NamedBoneWeight::bone holds the name of the curve. A weight applies to the
	* MorphTarget and the Other curve with the name. */
	Span<NamedBoneWeight> curveWeights;

	static constexpr std::string_view TypeName = "BoneWeightsNode";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, defaultWeight, "defaultWeight" );
		visitor( *this, curveDefaultWeight, "curveDefaultWeight" );
		visitor( *this, weights, "weights" );
		visitor( *this, curveWeights, "curveWeights" );
	}
};

/** @brief Data of Subgraph nodes. */
struct SubgraphNode
{
	/** Index in NetworkData::graphs of the contained graph. */
	uint32_t graphIndex = NO_INDEX;

	static constexpr std::string_view TypeName = "SubgraphNode";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, graphIndex, "graphIndex" );
	}
};

/** @brief Data of Expression nodes. */
struct ExpressionNode
{
	/** Expression source text; it can also use the built-in networkTime variable unless an input has that name. */
	String expression;
	/** Input variable names; each one is a Float input socket of the node. */
	Span<String> inputNames;

	static constexpr std::string_view TypeName = "ExpressionNode";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, expression, "expression" );
		visitor( *this, inputNames, "inputNames" );
	}
};

/** @brief Kind of condition that activates a state machine transition. */
enum class TransitionCondition : uint8_t
{
	/** A numerical expression over the network parameters, stateTime and networkTime; satisfied when it is not zero. */
	Expression,
	/** Satisfied when the animation of the source state finishes. States whose Output is not fed directly by a
	* non-looping AnimationSample never finish. */
	AnimationFinished,
	/** Satisfied when the state machine has been in the source state for at least the timeout. */
	Timeout,
	/** Satisfied in the update after a signal was triggered on the instance (see Signal). An optional guard expression
	* over the network parameters, stateTime, networkTime and the arguments of the signal must not be zero for one of the
	* times the signal was triggered. */
	Signal,
};

/** @brief Returns true if the value is one of the TransitionCondition enumerators. */
constexpr bool IsDefinedTransitionCondition( TransitionCondition condition )
{
	return static_cast<uint8_t>( condition ) <= static_cast<uint8_t>( TransitionCondition::Signal );
}

/** @brief A state of a StateMachine node. */
struct StateMachineState
{
	/** Index in NetworkData::graphs of the state graph. State graphs have one Pose Output and no SubgraphInput nodes. */
	uint32_t graphIndex = NO_INDEX;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint32_t reserved = 0;
	/** State name. */
	String name;

	static constexpr std::string_view TypeName = "StateMachineState";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, graphIndex, "graphIndex" );
		visitor( *this, name, "name" );
	}
};

/** @brief A transition between two states of a StateMachine node. */
struct StateMachineTransition
{
	/** Index of the source state in StateMachineNode::states. */
	uint32_t fromState = NO_INDEX;
	/** Index of the destination state in StateMachineNode::states. */
	uint32_t toState = NO_INDEX;
	TransitionCondition condition = TransitionCondition::Expression;
	/** Reserved, always 0. */
	uint8_t reserved0 = 0;
	uint8_t reserved1 = 0;
	uint8_t reserved2 = 0;
	/** Time in seconds over which the source state fades out; 0 switches immediately. */
	float duration = 0.f;
	/** Timeout condition: time in seconds after which the transition is taken. */
	float timeout = 0.f;
	/** Signal condition: index in NetworkData::signals of the signal; NO_INDEX for the other conditions. */
	uint32_t signalIndex = NO_INDEX;
	/** Expression condition: expression source text. Signal condition: guard expression, empty if the transition has
	* no guard. */
	String expression;

	static constexpr std::string_view TypeName = "StateMachineTransition";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, fromState, "fromState" );
		visitor( *this, toState, "toState" );
		visitor( *this, condition, "condition" );
		visitor( *this, duration, "duration" );
		visitor( *this, timeout, "timeout" );
		visitor( *this, signalIndex, "signalIndex" );
		visitor( *this, expression, "expression" );
	}
};

/** StateMachineNode flag: resume the previous state instead of restarting from the start state when the node becomes
* active after being inactive. */
constexpr uint32_t STATE_MACHINE_RESUME_ON_ACTIVATE = 1;

/** @brief Data of StateMachine nodes. */
struct StateMachineNode
{
	/** Index in states of the state the machine starts in. */
	uint32_t startState = 0;
	/** Combination of STATE_MACHINE_* flags. */
	uint32_t flags = 0;
	Span<StateMachineState> states;
	Span<StateMachineTransition> transitions;

	static constexpr std::string_view TypeName = "StateMachineNode";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, startState, "startState" );
		visitor( *this, flags, "flags" );
		visitor( *this, states, "states" );
		visitor( *this, transitions, "transitions" );
	}
};

/** ReferenceInput flag: the input uses its constant in Node::inputConstants when it is not connected, instead of the
* default value of the referenced parameter. */
constexpr uint32_t REFERENCE_INPUT_OVERRIDDEN = 1;

/** @brief A Float input of a NetworkReference node: a control parameter of the referenced network. */
struct ReferenceInput
{
	/** Name of the parameter in the referenced network. Inputs are matched to parameters by name when the referenced
	* network is loaded, so the referenced network may have changed since the file was saved. */
	String name;
	/** Combination of REFERENCE_INPUT_* flags. */
	uint32_t flags = 0;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint32_t reserved = 0;

	static constexpr std::string_view TypeName = "ReferenceInput";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, name, "name" );
		visitor( *this, flags, "flags" );
	}
};

/** @brief Data of NetworkReference nodes: the node plays the root graph of another network.
*
* The referenced network is either an external CAN file, loaded through the asset loader, or a network embedded in
* the same file. Its control parameters are fed by the node inputs; its skeleton is ignored, the network is evaluated
* with the skeleton of the root network.
*/
struct NetworkReferenceNode
{
	/** Index in NetworkData::assets of the external CAN file, or NO_INDEX. */
	uint32_t assetIndex = NO_INDEX;
	/** Index in Networks::networks of the embedded network, or NO_INDEX. Indices are relative to the file that contains
	* the node. At most one of assetIndex and embeddedNetwork is set; if neither is, the node has no network. */
	uint32_t embeddedNetwork = NO_INDEX;
	/** One Float input per referenced parameter, in input socket order. */
	Span<ReferenceInput> inputs;

	static constexpr std::string_view TypeName = "NetworkReferenceNode";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, assetIndex, "assetIndex" );
		visitor( *this, embeddedNetwork, "embeddedNetwork" );
		visitor( *this, inputs, "inputs" );
	}
};

/** @brief How a Blend1D or Blend2D node smooths changes of an input.
*
* The smoothing time of the input is the time the smoothed value takes to cross the whole range of its axis; a smoothing
* time of 0 disables smoothing, and the value follows the input exactly.
*/
enum class BlendSmoothing : uint8_t
{
	/** The value moves towards the input at a constant speed: the range divided by the smoothing time. */
	Linear,
	/** The value follows the input like a critically damped spring: it accelerates and slows down smoothly and moves
	* at most at the speed of Linear smoothing. */
	EaseInOut,
};

/** @brief Returns true if the value is one of the BlendSmoothing enumerators.
*
* Use it to check smoothing modes read from untrusted data.
*/
constexpr bool IsDefinedBlendSmoothing( BlendSmoothing smoothing )
{
	// No default case: the compiler reports a mode that is missing here
	switch( smoothing )
	{
	case BlendSmoothing::Linear:
	case BlendSmoothing::EaseInOut:
		return true;
	}
	return false;
}

/** Blend1DNode flag: the animations play in the same phase, with a cycle length blended from their durations. */
constexpr uint32_t BLEND_1D_SYNCHRONIZED = 1;
/** Blend1DNode flag: x values outside [minX, maxX] change the playback speed (see Blend1DNode). */
constexpr uint32_t BLEND_1D_EXTRAPOLATE_SPEED = 2;

/** @brief An animation of a Blend1D node and its position on the x axis. */
struct Blend1DEntry
{
	/** Index in NetworkData::assets of the external CMF file containing the animation, or NO_INDEX. */
	uint32_t assetIndex = NO_INDEX;
	/** Index in NetworkData::animations of the embedded animation, or NO_INDEX. At most one of assetIndex and
	* embeddedAnimation is set; if neither is, the entry plays the rest pose. */
	uint32_t embeddedAnimation = NO_INDEX;
	/** Animation name in the external file; empty selects the first animation. For embedded animations, the name the
	* animation was referenced by, kept for diagnostics. */
	String animationName;
	/** Position of the animation on the x axis. */
	float x = 0.f;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint32_t reserved = 0;

	static constexpr std::string_view TypeName = "Blend1DEntry";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, assetIndex, "assetIndex" );
		visitor( *this, embeddedAnimation, "embeddedAnimation" );
		visitor( *this, animationName, "animationName" );
		visitor( *this, x, "x" );
	}
};

/** @brief Data of Blend1D nodes: blends animations placed on an axis by the value of the x input.
*
* An animation has full weight when x is at its position, and its weight falls linearly to 0 at the positions of its
* neighbors. Below the first position the first animation has full weight, above the last position the last one.
*
* With BLEND_1D_EXTRAPOLATE_SPEED, x values above maxX multiply the playback speed by x / maxX, and values below minX by
* x / minX; the factor is not negative and a bound of 0 disables the extrapolation on its side.
*/
struct Blend1DNode
{
	/** Lower bound of the x axis. Must be less than maxX. */
	float minX = 0.f;
	/** Upper bound of the x axis. */
	float maxX = 1.f;
	/** Time in seconds the smoothed x takes to cross [minX, maxX]; 0 disables smoothing. See BlendSmoothing. */
	float smoothingTime = 0.f;
	/** Combination of BLEND_1D_* flags. */
	uint32_t flags = 0;
	/** How changes of the x input are smoothed. */
	BlendSmoothing smoothing = BlendSmoothing::Linear;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint8_t reserved0 = 0;
	uint8_t reserved1 = 0;
	uint8_t reserved2 = 0;
	uint32_t reserved3 = 0;
	/** Name of the x input socket; empty means "x". */
	String inputName;
	/** Animations, sorted by x. Positions are unique. */
	Span<Blend1DEntry> entries;

	static constexpr std::string_view TypeName = "Blend1DNode";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, minX, "minX" );
		visitor( *this, maxX, "maxX" );
		visitor( *this, smoothingTime, "smoothingTime" );
		visitor( *this, flags, "flags" );
		visitor( *this, smoothing, "smoothing" );
		visitor( *this, inputName, "inputName" );
		visitor( *this, entries, "entries" );
	}
};

/** @brief How a Blend2D node blends its animations. */
enum class Blend2DMode : uint8_t
{
	/** The positions of the animations, scaled by the ranges of the node to [0, 1] on both axes, are split into
	* triangles (a Delaunay triangulation). Inside a triangle, its corners blend by the barycentric coordinates of the
	* input; outside all triangles, the closest point of the triangles is used. When the positions lie on a line, the
	* input is projected on it and blended like a Blend1D node. */
	Triangulation,
};

/** @brief Returns true if the value is one of the Blend2DMode enumerators.
*
* Use it to check blend modes read from untrusted data.
*/
constexpr bool IsDefinedBlend2DMode( Blend2DMode mode )
{
	// No default case: the compiler reports a mode that is missing here
	switch( mode )
	{
	case Blend2DMode::Triangulation:
		return true;
	}
	return false;
}

/** Blend2DNode flag: the animations play in the same phase, with a cycle length blended from their durations. */
constexpr uint32_t BLEND_2D_SYNCHRONIZED = 1;
/** Blend2DNode flag: x and y values outside their ranges change the playback speed (see Blend2DNode). */
constexpr uint32_t BLEND_2D_EXTRAPOLATE_SPEED = 2;

/** @brief An animation of a Blend2D node and its position in the plane of the x and y inputs. */
struct Blend2DEntry
{
	/** Index in NetworkData::assets of the external CMF file containing the animation, or NO_INDEX. */
	uint32_t assetIndex = NO_INDEX;
	/** Index in NetworkData::animations of the embedded animation, or NO_INDEX. At most one of assetIndex and
	* embeddedAnimation is set; if neither is, the entry plays the rest pose. */
	uint32_t embeddedAnimation = NO_INDEX;
	/** Animation name in the external file; empty selects the first animation. For embedded animations, the name the
	* animation was referenced by, kept for diagnostics. */
	String animationName;
	/** Position of the animation. */
	float x = 0.f;
	float y = 0.f;

	static constexpr std::string_view TypeName = "Blend2DEntry";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, assetIndex, "assetIndex" );
		visitor( *this, embeddedAnimation, "embeddedAnimation" );
		visitor( *this, animationName, "animationName" );
		visitor( *this, x, "x" );
		visitor( *this, y, "y" );
	}
};

/** @brief Data of Blend2D nodes: blends animations placed in a plane by the values of the x and y inputs (see
* Blend2DMode).
*
* The x and y inputs are smoothed independently, each with its own mode and time (see BlendSmoothing).
*
* With BLEND_2D_EXTRAPOLATE_SPEED, each axis scales the playback speed like the x input of a Blend1D node (see
* Blend1DNode), and the two factors are multiplied.
*/
struct Blend2DNode
{
	/** Range of the x axis. minX must be less than maxX. */
	float minX = 0.f;
	float maxX = 1.f;
	/** Range of the y axis. minY must be less than maxY. */
	float minY = 0.f;
	float maxY = 1.f;
	/** Times in seconds the smoothed x and y take to cross their ranges; 0 disables smoothing of the axis. */
	float smoothingTimeX = 0.f;
	float smoothingTimeY = 0.f;
	/** Combination of BLEND_2D_* flags. */
	uint32_t flags = 0;
	/** How changes of the x and y inputs are smoothed. */
	BlendSmoothing smoothingX = BlendSmoothing::Linear;
	BlendSmoothing smoothingY = BlendSmoothing::Linear;
	Blend2DMode mode = Blend2DMode::Triangulation;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint8_t reserved = 0;
	/** Names of the x and y input sockets; empty means "x" and "y". */
	String inputNameX;
	String inputNameY;
	/** Animations. Positions are unique. */
	Span<Blend2DEntry> entries;

	static constexpr std::string_view TypeName = "Blend2DNode";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, minX, "minX" );
		visitor( *this, maxX, "maxX" );
		visitor( *this, minY, "minY" );
		visitor( *this, maxY, "maxY" );
		visitor( *this, smoothingTimeX, "smoothingTimeX" );
		visitor( *this, smoothingTimeY, "smoothingTimeY" );
		visitor( *this, flags, "flags" );
		visitor( *this, smoothingX, "smoothingX" );
		visitor( *this, smoothingY, "smoothingY" );
		visitor( *this, mode, "mode" );
		visitor( *this, inputNameX, "inputNameX" );
		visitor( *this, inputNameY, "inputNameY" );
		visitor( *this, entries, "entries" );
	}
};

/** @brief The space in which AdditiveBlend, AdditiveBlend1D and AdditiveBlend2D nodes compute the differences of their
* additive poses to their base poses and apply them to their pose inputs.
*
* In the model space modes, the model space transform of a bone is its local transform composed with the transforms of
* all its parents. The rotation difference of a bone is the rotation that turns the model space rotation of the base
* pose into the one of the additive pose, and it is applied to the model space rotation of the bone in the pose input.
* The bone then gets the local transform that gives it this model space rotation under its parent in the output pose,
* so bones keep their model space orientation even when their parents change. Bone weights blend each bone between
* its local transform in the pose input and the result: a bone with weight 0 keeps its local transform and follows its
* parent.
*/
enum class AdditiveSpace : uint8_t
{
	/** Differences are computed and applied to the local transform of each bone. */
	Local,
	/** Rotation differences are computed and applied in model space; translation and scale differences are local. The
	* translation difference is added to the local position of the bone, and scales are multiplied. */
	ModelRotation,
	/** Rotation and translation differences are computed and applied in model space: the translation difference is
	* added to the model space position of the bone. Scale differences are local. */
	ModelTransform,
};

/** @brief Returns true if the value is one of the AdditiveSpace enumerators.
*
* Use it to check additive spaces read from untrusted data.
*/
constexpr bool IsDefinedAdditiveSpace( AdditiveSpace space )
{
	// No default case: the compiler reports a space that is missing here
	switch( space )
	{
	case AdditiveSpace::Local:
	case AdditiveSpace::ModelRotation:
	case AdditiveSpace::ModelTransform:
		return true;
	}
	return false;
}

/** @brief Data of AdditiveBlend nodes: adds the difference of the additive input to the base input to the pose input.
*
* The difference is scaled by the alpha input clamped to [0, 1] and, if the weights input is connected, by the weight
* of each bone (see AdditiveSpace for the model space modes).
*/
struct AdditiveBlendNode
{
	/** Space the difference is computed and applied in. */
	AdditiveSpace additiveSpace = AdditiveSpace::Local;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint8_t reserved0 = 0;
	uint8_t reserved1 = 0;
	uint8_t reserved2 = 0;

	static constexpr std::string_view TypeName = "AdditiveBlendNode";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, additiveSpace, "additiveSpace" );
	}
};

/** @brief The pose an animation of an AdditiveBlend1D or AdditiveBlend2D node is relative to. The difference between
* the animation and its base pose is what the node adds to its pose input. */
enum class AdditiveBasePose : uint8_t
{
	/** The rest pose of the skeleton. */
	RestPose,
	/** The pose of the animation itself at the base time of its entry. */
	AnimationFrame,
};

/** @brief Returns true if the value is one of the AdditiveBasePose enumerators.
*
* Use it to check base poses read from untrusted data.
*/
constexpr bool IsDefinedAdditiveBasePose( AdditiveBasePose basePose )
{
	// No default case: the compiler reports a base pose that is missing here
	switch( basePose )
	{
	case AdditiveBasePose::RestPose:
	case AdditiveBasePose::AnimationFrame:
		return true;
	}
	return false;
}

/** @brief An animation of an AdditiveBlend1D node: a Blend1DEntry with the base pose of the animation. */
struct AdditiveBlend1DEntry
{
	/** Index in NetworkData::assets of the external CMF file containing the animation, or NO_INDEX. */
	uint32_t assetIndex = NO_INDEX;
	/** Index in NetworkData::animations of the embedded animation, or NO_INDEX. At most one of assetIndex and
	* embeddedAnimation is set; if neither is, the entry adds nothing. */
	uint32_t embeddedAnimation = NO_INDEX;
	/** Animation name in the external file; empty selects the first animation. For embedded animations, the name the
	* animation was referenced by, kept for diagnostics. */
	String animationName;
	/** Position of the animation on the x axis. */
	float x = 0.f;
	/** AnimationFrame base pose: time in seconds of the frame of the animation used as the base pose, clamped to the
	* duration of the animation. */
	float baseTime = 0.f;
	/** The pose the animation is relative to. */
	AdditiveBasePose basePose = AdditiveBasePose::AnimationFrame;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint8_t reserved0 = 0;
	uint8_t reserved1 = 0;
	uint8_t reserved2 = 0;
	uint32_t reserved3 = 0;

	static constexpr std::string_view TypeName = "AdditiveBlend1DEntry";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, assetIndex, "assetIndex" );
		visitor( *this, embeddedAnimation, "embeddedAnimation" );
		visitor( *this, animationName, "animationName" );
		visitor( *this, x, "x" );
		visitor( *this, baseTime, "baseTime" );
		visitor( *this, basePose, "basePose" );
	}
};

/** @brief Data of AdditiveBlend1D nodes: blends additive animations placed on an axis by the value of the x input and
* adds the result to the pose input.
*
* The difference of each animation to its base pose (see AdditiveBasePose) is blended with the weights of a Blend1D
* node, and the blended difference is applied to the pose input, scaled by the alpha input clamped to [0, 1] and, if
* the weights input is connected, by the weight of each bone. The differences are computed, blended and applied in
* the additive space of the node (see AdditiveSpace). All settings work like the ones of Blend1DNode, and the flags
* are BLEND_1D_* flags. The node passes its pose input through when alpha is 0; the playheads of its animations still
* advance. The node finishes an animation cycle when its pose input does.
*/
struct AdditiveBlend1DNode
{
	/** Lower bound of the x axis. Must be less than maxX. */
	float minX = 0.f;
	/** Upper bound of the x axis. */
	float maxX = 1.f;
	/** Time in seconds the smoothed x takes to cross [minX, maxX]; 0 disables smoothing. See BlendSmoothing. */
	float smoothingTime = 0.f;
	/** Combination of BLEND_1D_* flags. */
	uint32_t flags = 0;
	/** How changes of the x input are smoothed. */
	BlendSmoothing smoothing = BlendSmoothing::Linear;
	/** Space the differences are computed, blended and applied in. */
	AdditiveSpace additiveSpace = AdditiveSpace::Local;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint8_t reserved1 = 0;
	uint8_t reserved2 = 0;
	uint32_t reserved3 = 0;
	/** Name of the x input socket; empty means "x". */
	String inputName;
	/** Animations, sorted by x. Positions are unique. */
	Span<AdditiveBlend1DEntry> entries;

	static constexpr std::string_view TypeName = "AdditiveBlend1DNode";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, minX, "minX" );
		visitor( *this, maxX, "maxX" );
		visitor( *this, smoothingTime, "smoothingTime" );
		visitor( *this, flags, "flags" );
		visitor( *this, smoothing, "smoothing" );
		visitor( *this, additiveSpace, "additiveSpace" );
		visitor( *this, inputName, "inputName" );
		visitor( *this, entries, "entries" );
	}
};

/** @brief An animation of an AdditiveBlend2D node: a Blend2DEntry with the base pose of the animation. */
struct AdditiveBlend2DEntry
{
	/** Index in NetworkData::assets of the external CMF file containing the animation, or NO_INDEX. */
	uint32_t assetIndex = NO_INDEX;
	/** Index in NetworkData::animations of the embedded animation, or NO_INDEX. At most one of assetIndex and
	* embeddedAnimation is set; if neither is, the entry adds nothing. */
	uint32_t embeddedAnimation = NO_INDEX;
	/** Animation name in the external file; empty selects the first animation. For embedded animations, the name the
	* animation was referenced by, kept for diagnostics. */
	String animationName;
	/** Position of the animation. */
	float x = 0.f;
	float y = 0.f;
	/** AnimationFrame base pose: time in seconds of the frame of the animation used as the base pose, clamped to the
	* duration of the animation. */
	float baseTime = 0.f;
	/** The pose the animation is relative to. */
	AdditiveBasePose basePose = AdditiveBasePose::AnimationFrame;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint8_t reserved0 = 0;
	uint8_t reserved1 = 0;
	uint8_t reserved2 = 0;

	static constexpr std::string_view TypeName = "AdditiveBlend2DEntry";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, assetIndex, "assetIndex" );
		visitor( *this, embeddedAnimation, "embeddedAnimation" );
		visitor( *this, animationName, "animationName" );
		visitor( *this, x, "x" );
		visitor( *this, y, "y" );
		visitor( *this, baseTime, "baseTime" );
		visitor( *this, basePose, "basePose" );
	}
};

/** @brief Data of AdditiveBlend2D nodes: blends additive animations placed in a plane by the values of the x and y
* inputs and adds the result to the pose input.
*
* The differences of the animations to their base poses are blended with the weights of a Blend2D node and applied
* like the ones of an AdditiveBlend1D node (see AdditiveBlend1DNode). All settings work like the ones of
* Blend2DNode, and the flags are BLEND_2D_* flags.
*/
struct AdditiveBlend2DNode
{
	/** Range of the x axis. minX must be less than maxX. */
	float minX = 0.f;
	float maxX = 1.f;
	/** Range of the y axis. minY must be less than maxY. */
	float minY = 0.f;
	float maxY = 1.f;
	/** Times in seconds the smoothed x and y take to cross their ranges; 0 disables smoothing of the axis. */
	float smoothingTimeX = 0.f;
	float smoothingTimeY = 0.f;
	/** Combination of BLEND_2D_* flags. */
	uint32_t flags = 0;
	/** How changes of the x and y inputs are smoothed. */
	BlendSmoothing smoothingX = BlendSmoothing::Linear;
	BlendSmoothing smoothingY = BlendSmoothing::Linear;
	Blend2DMode mode = Blend2DMode::Triangulation;
	/** Space the differences are computed, blended and applied in. */
	AdditiveSpace additiveSpace = AdditiveSpace::Local;
	/** Names of the x and y input sockets; empty means "x" and "y". */
	String inputNameX;
	String inputNameY;
	/** Animations. Positions are unique. */
	Span<AdditiveBlend2DEntry> entries;

	static constexpr std::string_view TypeName = "AdditiveBlend2DNode";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, minX, "minX" );
		visitor( *this, maxX, "maxX" );
		visitor( *this, minY, "minY" );
		visitor( *this, maxY, "maxY" );
		visitor( *this, smoothingTimeX, "smoothingTimeX" );
		visitor( *this, smoothingTimeY, "smoothingTimeY" );
		visitor( *this, flags, "flags" );
		visitor( *this, smoothingX, "smoothingX" );
		visitor( *this, smoothingY, "smoothingY" );
		visitor( *this, mode, "mode" );
		visitor( *this, additiveSpace, "additiveSpace" );
		visitor( *this, inputNameX, "inputNameX" );
		visitor( *this, inputNameY, "inputNameY" );
		visitor( *this, entries, "entries" );
	}
};

/** @brief Data of RuntimeAnimation nodes: play animations chosen at runtime over their pose input.
*
* The node passes its pose input through until an animation is played on it with
* AnimationNetworkInstance::PlayRuntimeAnimation, which finds the node by name. Names are not empty and are unique
* among the RuntimeAnimation nodes of all graphs of a network.
*/
struct RuntimeAnimationNode
{
	/** Name the node is played by. */
	String name;

	static constexpr std::string_view TypeName = "RuntimeAnimationNode";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, name, "name" );
	}
};

/** @brief A graph of nodes: the root graph, the contents of a Subgraph node or a state of a StateMachine node. */
struct Graph
{
	Span<Node> nodes;
	Span<Edge> edges;
	/** Indices of the SubgraphInput nodes, in interface socket order. */
	Span<uint32_t> interfaceInputs;
	/** Indices of the Output nodes, in interface socket order. The root graph has at most one. */
	Span<uint32_t> interfaceOutputs;

	/** Data of SubgraphInput and Output nodes. */
	Span<InterfaceNode> interfaceNodes;
	Span<ParameterNode> parameterNodes;
	Span<AnimationSampleNode> animationSampleNodes;
	Span<SwitchNode> switchNodes;
	Span<RandomSwitchNode> randomSwitchNodes;
	Span<AdditiveBlendNode> additiveBlendNodes;
	Span<NamedBoneWeightsNode> namedBoneWeightsNodes;
	Span<BoneWeightsNode> boneWeightsNodes;
	Span<SubgraphNode> subgraphNodes;
	Span<ExpressionNode> expressionNodes;
	Span<StateMachineNode> stateMachineNodes;
	Span<NetworkReferenceNode> networkReferenceNodes;
	Span<Blend1DNode> blend1DNodes;
	Span<Blend2DNode> blend2DNodes;
	Span<AdditiveBlend1DNode> additiveBlend1DNodes;
	Span<AdditiveBlend2DNode> additiveBlend2DNodes;
	Span<RuntimeAnimationNode> runtimeAnimationNodes;

	static constexpr std::string_view TypeName = "Graph";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, nodes, "nodes" );
		visitor( *this, edges, "edges" );
		visitor( *this, interfaceInputs, "interfaceInputs" );
		visitor( *this, interfaceOutputs, "interfaceOutputs" );
		visitor( *this, interfaceNodes, "interfaceNodes" );
		visitor( *this, parameterNodes, "parameterNodes" );
		visitor( *this, animationSampleNodes, "animationSampleNodes" );
		visitor( *this, switchNodes, "switchNodes" );
		visitor( *this, randomSwitchNodes, "randomSwitchNodes" );
		visitor( *this, additiveBlendNodes, "additiveBlendNodes" );
		visitor( *this, namedBoneWeightsNodes, "namedBoneWeightsNodes" );
		visitor( *this, boneWeightsNodes, "boneWeightsNodes" );
		visitor( *this, subgraphNodes, "subgraphNodes" );
		visitor( *this, expressionNodes, "expressionNodes" );
		visitor( *this, stateMachineNodes, "stateMachineNodes" );
		visitor( *this, networkReferenceNodes, "networkReferenceNodes" );
		visitor( *this, blend1DNodes, "blend1DNodes" );
		visitor( *this, blend2DNodes, "blend2DNodes" );
		visitor( *this, additiveBlend1DNodes, "additiveBlend1DNodes" );
		visitor( *this, additiveBlend2DNodes, "additiveBlend2DNodes" );
		visitor( *this, runtimeAnimationNodes, "runtimeAnimationNodes" );
	}
};

/** @brief Control parameter of an animation network. */
struct Parameter
{
	String name;
	float defaultValue = 0.f;
	float minValue = 0.f;
	float maxValue = 0.f;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint32_t reserved = 0;

	static constexpr std::string_view TypeName = "Parameter";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, name, "name" );
		visitor( *this, defaultValue, "defaultValue" );
		visitor( *this, minValue, "minValue" );
		visitor( *this, maxValue, "maxValue" );
	}
};

/** Maximum number of float arguments of a signal. */
constexpr uint32_t MAX_SIGNAL_ARGUMENTS = 3;

/** @brief Kind of action a signal handler executes. */
enum class SignalActionType : uint8_t
{
	/** Sets a parameter of the network to the value of an expression, clamped to the range of the parameter. */
	SetParameter,
};

/** @brief Returns true if the value is one of the SignalActionType enumerators. */
constexpr bool IsDefinedSignalActionType( SignalActionType type )
{
	return static_cast<uint8_t>( type ) <= static_cast<uint8_t>( SignalActionType::SetParameter );
}

/** @brief An action executed when a signal is triggered. */
struct SignalAction
{
	SignalActionType type = SignalActionType::SetParameter;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint8_t reserved0 = 0;
	uint8_t reserved1 = 0;
	uint8_t reserved2 = 0;
	/** SetParameter: index in NetworkData::parameters of the parameter to set. */
	uint32_t parameterIndex = NO_INDEX;
	/** SetParameter: expression computing the value over the network parameters, networkTime and the arguments of the
	* signal. A constant value is a literal, for example `0.5`. */
	String expression;

	static constexpr std::string_view TypeName = "SignalAction";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, type, "type" );
		visitor( *this, parameterIndex, "parameterIndex" );
		visitor( *this, expression, "expression" );
	}
};

/** @brief A signal the network reacts to: a named notification that code triggers on network instances, with up to
* MAX_SIGNAL_ARGUMENTS float arguments.
*
* When the signal is triggered, its actions are executed in order (its handler), and transitions with a Signal
* condition for it can be taken. Signals are identified by name: an instance passes them to the networks played by
* NetworkReference nodes that declare a signal with the same name.
*/
struct Signal
{
	/** Signal name, unique within the network. */
	String name;
	/** Names of the arguments, at most MAX_SIGNAL_ARGUMENTS; expressions of the actions and of transition guards use
	* them as variables. Arguments hide parameters and built-in variables with the same name. */
	Span<String> argumentNames;
	/** Actions executed in order when the signal is triggered. */
	Span<SignalAction> actions;

	static constexpr std::string_view TypeName = "Signal";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, name, "name" );
		visitor( *this, argumentNames, "argumentNames" );
		visitor( *this, actions, "actions" );
	}
};

/** @brief External file referenced by the network, loaded through the asset loader: a CMF file with the skeleton or
* animations, or a CAN file referenced by NetworkReference nodes. */
struct Asset
{
	/** Asset path, resolved by the asset loader. */
	String path;

	static constexpr std::string_view TypeName = "Asset";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, path, "path" );
	}
};

/** @brief An animation network: the root network of a file or a network embedded in it. */
struct NetworkData
{
	/** Index in assets of the external CMF file containing the skeleton, or NO_INDEX. At most one of skeletonAsset and
	* skeleton is set. */
	uint32_t skeletonAsset = NO_INDEX;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint32_t reserved = 0;
	/** Skeleton name in the external file; empty selects the first skeleton. For an embedded skeleton, the name it was
	* referenced by, kept for diagnostics. */
	String skeletonName;
	/** External files referenced by the network; each path appears once. */
	Span<Asset> assets;
	/** Embedded skeleton: empty, or a single skeleton. */
	Span<cmf::v1::Skeleton> skeleton;
	/** Embedded animations, referenced by AnimationSampleNode::embeddedAnimation. */
	Span<cmf::v1::Animation> animations;
	Span<Parameter> parameters;
	/** Graphs; graphs[0] is the root graph, the rest are subgraphs referenced by Subgraph nodes and state graphs
	* referenced by StateMachine nodes. */
	Span<Graph> graphs;
	/** Signals the network reacts to. */
	Span<Signal> signals;

	static constexpr std::string_view TypeName = "NetworkData";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, skeletonAsset, "skeletonAsset" );
		visitor( *this, skeletonName, "skeletonName" );
		visitor( *this, assets, "assets" );
		visitor( *this, skeleton, "skeleton" );
		visitor( *this, animations, "animations" );
		visitor( *this, parameters, "parameters" );
		visitor( *this, graphs, "graphs" );
		visitor( *this, signals, "signals" );
	}
};

/** @brief Root structure of the Network section: the root network and the networks embedded in the file. */
struct Networks
{
	/** networks[0] is the root network; the rest are embedded networks referenced by
	* NetworkReferenceNode::embeddedNetwork. Embedded networks have no embedded skeleton. */
	Span<NetworkData> networks;

	static constexpr std::string_view TypeName = "Networks";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, networks, "networks" );
	}
};

static_assert( sizeof( Node ) == offsetof( Node, inputConstants ) + sizeof( Span<float> ), "Node must not have implicit padding" );
static_assert( sizeof( AdditiveBlendNode ) == offsetof( AdditiveBlendNode, reserved2 ) + sizeof( uint8_t ), "AdditiveBlendNode must not have implicit padding" );
static_assert( sizeof( NamedBoneWeight ) == offsetof( NamedBoneWeight, reserved ) + sizeof( uint32_t ), "NamedBoneWeight must not have implicit padding" );
static_assert( sizeof( NamedBoneWeightsNode ) == offsetof( NamedBoneWeightsNode, reserved ) + sizeof( uint32_t ), "NamedBoneWeightsNode must not have implicit padding" );
static_assert( sizeof( BoneWeightsNode ) == offsetof( BoneWeightsNode, curveWeights ) + sizeof( Span<NamedBoneWeight> ), "BoneWeightsNode must not have implicit padding" );
static_assert( sizeof( AnimationSampleNode ) == offsetof( AnimationSampleNode, reserved3 ) + sizeof( uint32_t ), "AnimationSampleNode must not have implicit padding" );
static_assert( sizeof( StateMachineState ) == offsetof( StateMachineState, name ) + sizeof( String ), "StateMachineState must not have implicit padding" );
static_assert( sizeof( StateMachineTransition ) == offsetof( StateMachineTransition, expression ) + sizeof( String ), "StateMachineTransition must not have implicit padding" );
static_assert( sizeof( SignalAction ) == offsetof( SignalAction, expression ) + sizeof( String ) && offsetof( SignalAction, expression ) == offsetof( SignalAction, parameterIndex ) + sizeof( uint32_t ), "SignalAction must not have implicit padding" );
static_assert( sizeof( ReferenceInput ) == offsetof( ReferenceInput, reserved ) + sizeof( uint32_t ), "ReferenceInput must not have implicit padding" );
static_assert( sizeof( Blend1DEntry ) == offsetof( Blend1DEntry, reserved ) + sizeof( uint32_t ), "Blend1DEntry must not have implicit padding" );
static_assert( sizeof( Blend1DNode ) == offsetof( Blend1DNode, entries ) + sizeof( Span<Blend1DEntry> ) && offsetof( Blend1DNode, inputName ) == offsetof( Blend1DNode, reserved3 ) + sizeof( uint32_t ), "Blend1DNode must not have implicit padding" );
static_assert( sizeof( Blend2DEntry ) == offsetof( Blend2DEntry, y ) + sizeof( float ) && offsetof( Blend2DEntry, x ) == offsetof( Blend2DEntry, animationName ) + sizeof( String ), "Blend2DEntry must not have implicit padding" );
static_assert( sizeof( Blend2DNode ) == offsetof( Blend2DNode, entries ) + sizeof( Span<Blend2DEntry> ) && offsetof( Blend2DNode, inputNameX ) == offsetof( Blend2DNode, reserved ) + sizeof( uint8_t ), "Blend2DNode must not have implicit padding" );
static_assert( sizeof( AdditiveBlend1DEntry ) == offsetof( AdditiveBlend1DEntry, reserved3 ) + sizeof( uint32_t ) && offsetof( AdditiveBlend1DEntry, x ) == offsetof( AdditiveBlend1DEntry, animationName ) + sizeof( String ), "AdditiveBlend1DEntry must not have implicit padding" );
static_assert( sizeof( AdditiveBlend1DNode ) == offsetof( AdditiveBlend1DNode, entries ) + sizeof( Span<AdditiveBlend1DEntry> ) && offsetof( AdditiveBlend1DNode, inputName ) == offsetof( AdditiveBlend1DNode, reserved3 ) + sizeof( uint32_t ), "AdditiveBlend1DNode must not have implicit padding" );
static_assert( sizeof( AdditiveBlend2DEntry ) == offsetof( AdditiveBlend2DEntry, reserved2 ) + sizeof( uint8_t ) && offsetof( AdditiveBlend2DEntry, x ) == offsetof( AdditiveBlend2DEntry, animationName ) + sizeof( String ), "AdditiveBlend2DEntry must not have implicit padding" );
static_assert( sizeof( AdditiveBlend2DNode ) == offsetof( AdditiveBlend2DNode, entries ) + sizeof( Span<AdditiveBlend2DEntry> ) && offsetof( AdditiveBlend2DNode, inputNameX ) == offsetof( AdditiveBlend2DNode, additiveSpace ) + sizeof( AdditiveSpace ), "AdditiveBlend2DNode must not have implicit padding" );

enum class SectionType : uint8_t
{
	/** Contains Networks. Always the first section of a CAN file. */
	Network,
	/** Contains cmf::Metadata with key-value pairs that describe the file. Optional; if present, it is the last
	* section of the file. */
	Metadata,
};

struct Section
{
	/** Offset of the section from the start of the file, aligned to 8 bytes. */
	uint32_t offset = 0;
	/** Size of the section in bytes. */
	uint32_t size = 0;
	SectionType type = SectionType::Network;
	/** Reserved, always 0. Keeps the structure free of implicit padding. */
	uint8_t reserved0 = 0;
	uint8_t reserved1 = 0;
	uint8_t reserved2 = 0;

	static constexpr std::string_view TypeName = "Section";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, offset, "offset" );
		visitor( *this, size, "size" );
		visitor( *this, type, "type" );
	}
};

struct Header
{
	uint32_t signature = FILE_SIGNATURE;
	uint32_t version = FILE_VERSION;
	/** Size of the header including the section table. */
	uint32_t headerSize = 0;
	/** CRC32 of the file following this field. */
	uint32_t crc32 = 0;
	Span<Section> sections;

	static constexpr std::string_view TypeName = "Header";
	template <typename T>
	constexpr void EnumerateMembers( T&& visitor )
	{
		visitor( *this, signature, "signature" );
		visitor( *this, version, "version" );
		visitor( *this, headerSize, "headerSize" );
		visitor( *this, crc32, "crc32" );
		visitor( *this, sections, "sections" );
	}
};

// NOLINTEND(cppcoreguidelines-missing-std-forward)

}

using namespace v1;

}
