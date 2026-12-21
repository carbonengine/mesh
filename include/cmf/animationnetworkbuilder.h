// Copyright © 2026 CCP ehf.

#pragma once

#include "animationnetwork.h"

#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace cmf
{

namespace detail
{
struct SyncGroupMember;
}

class AnimationNetworkBuilder;

/** @brief Stable handle of a node within an AnimationGraphBuilder. Handles of removed nodes are never reused. */
struct AnimationNodeId
{
	static constexpr uint32_t INVALID_INDEX = 0xffffffff;

	/** Slot index of the node in its graph. */
	uint32_t index = INVALID_INDEX;
	/** Generation of the slot; distinguishes nodes that reuse the same slot. */
	uint32_t generation = 0;

	/** @brief Returns true if the handle refers to a node (it may still be stale). */
	[[nodiscard]] bool IsSet() const
	{
		return index != INVALID_INDEX;
	}

	bool operator==( const AnimationNodeId& other ) const
	{
		return index == other.index && generation == other.generation;
	}

	bool operator!=( const AnimationNodeId& other ) const
	{
		return !( *this == other );
	}
};

/** @brief Reference to an input or output socket of a node. */
struct AnimationSocketRef
{
	/** Node that owns the socket. */
	AnimationNodeId node;
	/** Socket index within the node's inputs or outputs. */
	uint32_t socket = 0;

	bool operator==( const AnimationSocketRef& other ) const
	{
		return node == other.node && socket == other.socket;
	}

	bool operator!=( const AnimationSocketRef& other ) const
	{
		return !( *this == other );
	}
};

/** @brief Directed edge from an output socket to an input socket. */
struct AnimationEdge
{
	/** Output socket the data comes from. */
	AnimationSocketRef from;
	/** Input socket the data goes to. */
	AnimationSocketRef to;
};

/** @brief Weight of a single bone or scalar curve, referenced by name. */
struct AnimationNamedBoneWeight
{
	/** Bone name in the network skeleton, or scalar curve name (see AnimationBoneWeightsSettings::curveWeights). */
	std::string bone;
	/** Bone weight. */
	float weight = 1.f;
};

/** @brief Control parameter of an animation network. */
struct AnimationParameter
{
	/** Unique parameter name. */
	std::string name;
	/** Value the parameter has when an instance is created. */
	float defaultValue = 0.f;
	/** Smallest allowed value; values set on instances are clamped to [minValue, maxValue]. */
	float minValue = -std::numeric_limits<float>::infinity();
	/** Largest allowed value. */
	float maxValue = std::numeric_limits<float>::infinity();
};

/** @brief Settings of SubgraphInput and Output nodes: a socket of the graph interface. */
struct AnimationInterfaceSettings
{
	/** Socket name. */
	std::string name;
	/** Socket type. The Output node of the root graph is always a Pose. */
	AnimationSocketType type = AnimationSocketType::Pose;
};

/** @brief Settings of Parameter nodes. */
struct AnimationParameterSettings
{
	/** Index of the network parameter. */
	uint32_t parameterIndex = 0;
};

/** @brief Settings of AnimationSample nodes. */
struct AnimationSampleSettings
{
	/** Asset path of the CMF file containing the animation. */
	std::string assetPath;
	/** Animation name; empty selects the first animation. */
	std::string animationName;
	/** Name of the sync group; empty if the node isn't synchronized. */
	std::string syncGroup;
	/** Role of the node in its sync group. */
	AnimationSyncRole syncRole = AnimationSyncRole::WeightedLeader;
};

/** @brief Settings of Switch nodes. */
struct AnimationSwitchSettings
{
	/** Number of pose inputs. */
	uint32_t poseInputCount = 2;
};

/** @brief Settings of RandomSwitch nodes. */
struct AnimationRandomSwitchSettings
{
	/** Number of pose inputs. */
	uint32_t poseInputCount = 2;
	/** Relative probability of each pose input. Empty means uniform. */
	std::vector<float> weights;
	/** Pick a new input when the node becomes active after being inactive. */
	bool rerollOnActivate = false;
};

/** @brief Settings of NamedBoneWeights nodes. */
struct AnimationNamedBoneWeightsSettings
{
	/** Name of the skeleton bone mask. */
	std::string maskName;
	/** Weight of all scalar curves (see AnimationNetwork::GetScalarCurveCount); skeleton bone masks only weight
	* bones. */
	float curveWeight = 0.f;
};

/** @brief Settings of BoneWeights nodes. */
struct AnimationBoneWeightsSettings
{
	/** Weights of individual bones. */
	std::vector<AnimationNamedBoneWeight> weights;
	/** Weight of bones not listed in weights. */
	float defaultWeight = 0.f;
	/** Weights of individual scalar curves (see AnimationNetwork::GetScalarCurveCount), by name. A weight applies to
	* the scalar curves of all types with its name. Scalar curves the network doesn't animate are ignored. */
	std::vector<AnimationNamedBoneWeight> curveWeights;
	/** Weight of scalar curves not listed in curveWeights. */
	float curveDefaultWeight = 0.f;
};

/** @brief Settings of Expression nodes. */
struct AnimationExpressionSettings
{
	/** Expression source text. Besides the inputs it can use the built-in networkTime variable, the total time
	* passed to the network instance in seconds. */
	std::string expression;
	/** Input variable names; each one is a Float input socket of the node. An input named networkTime hides the
	* built-in variable. */
	std::vector<std::string> inputNames;
};

/** @brief A Float input of a NetworkReference node, feeding a control parameter of the referenced network. */
struct AnimationReferenceInput
{
	/** Name of the parameter in the referenced network. */
	std::string name;
	/** When the input is not connected, use its constant instead of the default value of the parameter. */
	bool overridden = false;

	bool operator==( const AnimationReferenceInput& other ) const
	{
		return name == other.name && overridden == other.overridden;
	}
};

/** @brief Settings of NetworkReference nodes. */
struct AnimationNetworkReferenceSettings
{
	/** Asset path of the CAN file with the referenced network, resolved by the network's asset loader or the
	* embedded assets. */
	std::string networkPath;
	/** One Float input per parameter of the referenced network, in input socket order. */
	std::vector<AnimationReferenceInput> inputs;
};

/** @brief An animation of a Blend1D node and its position on the x axis. */
struct AnimationBlend1DEntry
{
	/** Asset path of the CMF file containing the animation, resolved by the network's asset loader or the embedded
	* assets; empty plays the rest pose. */
	std::string assetPath;
	/** Animation name; empty selects the first animation. */
	std::string animationName;
	/** Position of the animation on the x axis. Positions must be unique within a node. */
	float x = 0.f;

	bool operator==( const AnimationBlend1DEntry& other ) const
	{
		return assetPath == other.assetPath && animationName == other.animationName && x == other.x;
	}
};

/** @brief An animation of an AdditiveBlend1D node: its position on the x axis and its base pose. */
struct AnimationAdditiveBlend1DEntry : AnimationBlend1DEntry
{
	/** The pose the animation is relative to. */
	AnimationAdditiveBasePose basePose = AnimationAdditiveBasePose::AnimationFrame;
	/** AnimationFrame base pose: time in seconds of the frame of the animation used as the base pose. Must be finite;
	* times outside the animation use its closest frame. */
	float baseTime = 0.f;

	bool operator==( const AnimationAdditiveBlend1DEntry& other ) const
	{
		return AnimationBlend1DEntry::operator==( other ) && basePose == other.basePose && baseTime == other.baseTime;
	}
};

/** @brief Settings of Blend1D nodes (AnimationBlend1DSettings) and AdditiveBlend1D nodes
* (AnimationAdditiveBlend1DSettings), which differ in their animations. See can::v1::Blend1DNode and
* can::v1::AdditiveBlend1DNode for how the animations are blended.
* @tparam Entry AnimationBlend1DEntry or AnimationAdditiveBlend1DEntry. */
template <typename Entry>
struct AnimationBlend1DSettingsOf
{
	/** Animations, in any order; Save stores them sorted by position. */
	std::vector<Entry> entries;
	/** Name of the x input socket; empty means "x". */
	std::string inputName = "x";
	/** Lower bound of the x axis. Editors show the axis between the bounds; with extrapolateSpeed, the bounds also
	* define where the playback speed starts to change. */
	float minX = 0.f;
	/** Upper bound of the x axis. Must be greater than minX. */
	float maxX = 1.f;
	/** Play all animations in the same phase, with a cycle length blended from their durations by their weights. */
	bool synchronized = false;
	/** Change the playback speed when x is outside [minX, maxX], see GetBlend1DSpeedScale. */
	bool extrapolateSpeed = false;
	/** How changes of the x input are smoothed. */
	AnimationBlendSmoothing smoothing = AnimationBlendSmoothing::Linear;
	/** Time in seconds the smoothed x takes to cross [minX, maxX]; 0 disables smoothing. Must not be negative. */
	float smoothingTime = 0.f;
};

/** @brief Settings of Blend1D nodes. See AnimationBlend1DSettingsOf. */
using AnimationBlend1DSettings = AnimationBlend1DSettingsOf<AnimationBlend1DEntry>;

/** @brief Settings of AdditiveBlend1D nodes. See AnimationBlend1DSettingsOf. */
using AnimationAdditiveBlend1DSettings = AnimationBlend1DSettingsOf<AnimationAdditiveBlend1DEntry>;

/** @brief An animation of a Blend2D node and its position in the plane of the x and y inputs. */
struct AnimationBlend2DEntry
{
	/** Asset path of the CMF file containing the animation, resolved by the network's asset loader or the embedded
	* assets; empty plays the rest pose. */
	std::string assetPath;
	/** Animation name; empty selects the first animation. */
	std::string animationName;
	/** Position of the animation. Positions must be unique within a node. */
	float x = 0.f;
	float y = 0.f;

	bool operator==( const AnimationBlend2DEntry& other ) const
	{
		return assetPath == other.assetPath && animationName == other.animationName && x == other.x && y == other.y;
	}
};

/** @brief An animation of an AdditiveBlend2D node: its position and its base pose. */
struct AnimationAdditiveBlend2DEntry : AnimationBlend2DEntry
{
	/** The pose the animation is relative to. */
	AnimationAdditiveBasePose basePose = AnimationAdditiveBasePose::AnimationFrame;
	/** AnimationFrame base pose: time in seconds of the frame of the animation used as the base pose. Must be finite;
	* times outside the animation use its closest frame. */
	float baseTime = 0.f;

	bool operator==( const AnimationAdditiveBlend2DEntry& other ) const
	{
		return AnimationBlend2DEntry::operator==( other ) && basePose == other.basePose && baseTime == other.baseTime;
	}
};

/** @brief Settings of Blend2D nodes (AnimationBlend2DSettings) and AdditiveBlend2D nodes
* (AnimationAdditiveBlend2DSettings), which differ in their animations. See can::v1::Blend2DNode,
* can::v1::AdditiveBlend2DNode and can::v1::Blend2DMode for how the animations are blended.
* @tparam Entry AnimationBlend2DEntry or AnimationAdditiveBlend2DEntry. */
template <typename Entry>
struct AnimationBlend2DSettingsOf
{
	/** Animations, in any order. */
	std::vector<Entry> entries;
	/** Names of the x and y input sockets; empty means "x" and "y". */
	std::string inputNameX = "x";
	std::string inputNameY = "y";
	/** Ranges of the axes. The positions are scaled by them before they are triangulated, so they change the weights,
	* and editors show the plane within them. Each minimum must be less than its maximum. */
	float minX = 0.f;
	float maxX = 1.f;
	float minY = 0.f;
	float maxY = 1.f;
	/** Play all animations in the same phase, with a cycle length blended from their durations by their weights. */
	bool synchronized = false;
	/** Change the playback speed when x or y is outside its range, see GetBlend1DSpeedScale; the factors of the two
	* axes are multiplied. */
	bool extrapolateSpeed = false;
	/** How changes of the x and y inputs are smoothed; the axes are smoothed independently. */
	AnimationBlendSmoothing smoothingX = AnimationBlendSmoothing::Linear;
	AnimationBlendSmoothing smoothingY = AnimationBlendSmoothing::Linear;
	/** Times in seconds the smoothed x and y take to cross their ranges; 0 disables smoothing of the axis. Must not be
	* negative. */
	float smoothingTimeX = 0.f;
	float smoothingTimeY = 0.f;
	/** How the animations are blended. */
	AnimationBlend2DMode mode = AnimationBlend2DMode::Triangulation;
};

/** @brief Settings of Blend2D nodes. See AnimationBlend2DSettingsOf. */
using AnimationBlend2DSettings = AnimationBlend2DSettingsOf<AnimationBlend2DEntry>;

/** @brief Settings of AdditiveBlend2D nodes. See AnimationBlend2DSettingsOf. */
using AnimationAdditiveBlend2DSettings = AnimationBlend2DSettingsOf<AnimationAdditiveBlend2DEntry>;

/** @brief Kind of condition that activates a state machine transition. */
using AnimationTransitionCondition = can::TransitionCondition;

/** @brief A transition between two states of a StateMachine node. */
struct AnimationTransition
{
	/** Index of the source state. */
	uint32_t fromState = 0;
	/** Index of the destination state. */
	uint32_t toState = 0;
	/** Kind of condition that activates the transition. */
	AnimationTransitionCondition condition = AnimationTransitionCondition::Expression;
	/** Expression condition: expression over the network parameters and the built-in stateTime variable (seconds
	* spent in the source state) and networkTime variable (total time passed to the network instance in seconds). The
	* transition is taken when it is not zero. A parameter with the name of a built-in variable hides it.
	*
	* Signal condition: optional guard expression; it can also use the arguments of the signal, which hide parameters
	* and built-in variables with the same name. The transition is taken if the signal was triggered since the last
	* update and the guard is empty or not zero for one of the times it was triggered. */
	std::string expression;
	/** Timeout condition: time in seconds the machine stays in the source state before taking the transition. */
	float timeout = 0.f;
	/** Time in seconds over which the source state fades out; 0 switches immediately. */
	float duration = 0.f;
	/** Signal condition: index of the signal in AnimationNetworkBuilder::GetSignals, or can::NO_INDEX if it is not
	* set (GetErrors reports it). */
	uint32_t signal = can::NO_INDEX;
};

/** @brief Kind of action a signal handler executes. */
using AnimationSignalActionType = can::SignalActionType;

/** @brief An action executed when a signal is triggered. */
struct AnimationSignalAction
{
	/** Kind of action. */
	AnimationSignalActionType type = AnimationSignalActionType::SetParameter;
	/** SetParameter: index of the network parameter to set, or can::NO_INDEX if it is not set (GetErrors reports
	* it). */
	uint32_t parameterIndex = can::NO_INDEX;
	/** SetParameter: expression computing the new value over the network parameters, the built-in networkTime variable
	* and the arguments of the signal. Arguments hide parameters and built-in variables with the same name, and a
	* parameter with the name of a built-in variable hides it. A constant value is a literal, for example `0.5`. The
	* value is clamped to the range of the parameter. */
	std::string expression;
};

/** @brief A signal the network reacts to, see can::v1::Signal. */
struct AnimationSignal
{
	/** Unique signal name. */
	std::string name;
	/** Names of the float arguments, at most can::MAX_SIGNAL_ARGUMENTS; they must be unique and not empty. */
	std::vector<std::string> argumentNames;
	/** Actions executed in order when the signal is triggered: the handler of the signal. */
	std::vector<AnimationSignalAction> actions;
};

/** @brief Settings of StateMachine nodes. The graph of each state is accessed with AnimationGraphBuilder::GetStateGraph. */
struct AnimationStateMachineSettings
{
	/** Names of the states, in state index order. */
	std::vector<std::string> stateNames;
	/** Transitions between the states. */
	std::vector<AnimationTransition> transitions;
	/** Index of the state the machine starts in. */
	uint32_t startState = 0;
	/** When the node becomes active after being inactive, continue in the previous state instead of restarting from
	* the start state. */
	bool resumeOnActivate = false;
};

/** @brief Settings of RuntimeAnimation nodes. */
struct AnimationRuntimeAnimationSettings
{
	/** Name AnimationNetworkInstance::PlayRuntimeAnimation finds the node by. It must not be empty and must be unique
	* among the RuntimeAnimation nodes of the network; GetErrors reports names that are not. */
	std::string name;
};

/** @brief Type specific node settings. Node types without settings (RestPose, Blend, AdditiveBlend, Subgraph) hold
* std::monostate; the graph of a Subgraph node is accessed with AnimationGraphBuilder::GetSubgraph and the state graphs
* of a StateMachine node with AnimationGraphBuilder::GetStateGraph. */
using AnimationNodeSettings = std::variant<std::monostate, AnimationInterfaceSettings, AnimationParameterSettings, AnimationSampleSettings, AnimationSwitchSettings, AnimationRandomSwitchSettings, AnimationNamedBoneWeightsSettings, AnimationBoneWeightsSettings, AnimationExpressionSettings, AnimationStateMachineSettings, AnimationNetworkReferenceSettings, AnimationBlend1DSettings, AnimationBlend2DSettings, AnimationAdditiveBlend1DSettings, AnimationAdditiveBlend2DSettings, AnimationRuntimeAnimationSettings>;

/** @brief An animation network node. */
struct AnimationNode
{
	/** Node type. */
	AnimationNodeType type = AnimationNodeType::RestPose;
	/** Optional display name. */
	std::string name;
	/** Constant values of the node inputs, used for Float inputs that have no incoming edge. One value per input. */
	std::vector<float> inputConstants;
	/** Type specific settings; use AnimationGraphBuilder::GetSettings to access them. */
	AnimationNodeSettings settings;
};

/** @brief A graph of animation nodes: the root graph of an AnimationNetworkBuilder, the contents of a Subgraph node or
* a state of a StateMachine node. State graphs are like the root graph: they have one Pose Output node and no
* SubgraphInput nodes.
*
* Graphs are owned by their network builder and can't be created directly. All modifications change the builder's
* generation (see AnimationNetworkBuilder::GetGeneration).
*/
class AnimationGraphBuilder
{
public:
	/** Value returned by AddState and AddTransition on failure. */
	static constexpr uint32_t INVALID_INDEX = 0xffffffff;

	AnimationGraphBuilder( const AnimationGraphBuilder& ) = delete;
	AnimationGraphBuilder( AnimationGraphBuilder&& ) = delete;
	AnimationGraphBuilder& operator=( const AnimationGraphBuilder& ) = delete;
	AnimationGraphBuilder& operator=( AnimationGraphBuilder&& ) = delete;
	CARBON_MESH_EXPORT ~AnimationGraphBuilder();

	/** @brief Adds a node with default settings.
	* @return Handle of the new node, or an unset handle if the node can't be added (a second Output node or a
	* SubgraphInput node in the root graph or a state graph).
	*/
	CARBON_MESH_EXPORT AnimationNodeId AddNode( AnimationNodeType type );

	/** @brief Removes a node together with all edges connected to it.
	* @return false if the handle is invalid.
	*/
	CARBON_MESH_EXPORT bool RemoveNode( AnimationNodeId node );

	/** @brief Returns true if the handle refers to a node in this graph. */
	[[nodiscard]] CARBON_MESH_EXPORT bool IsValid( AnimationNodeId node ) const;

	/** @brief Returns handles of all nodes in the graph, in slot order. */
	[[nodiscard]] CARBON_MESH_EXPORT std::vector<AnimationNodeId> GetNodes() const;

	/** @brief Returns the node, or nullptr if the handle is invalid. */
	[[nodiscard]] CARBON_MESH_EXPORT const AnimationNode* GetNode( AnimationNodeId node ) const;

	/** @brief Returns the type specific settings of a node, or nullptr if the handle is invalid or the node has
	* settings of a different type. For example: `graph.GetSettings<AnimationSampleSettings>( node )`. */
	template <typename T>
	[[nodiscard]] const T* GetSettings( AnimationNodeId node ) const
	{
		const auto* data = GetNode( node );
		return data ? std::get_if<T>( &data->settings ) : nullptr;
	}

	/** @brief Returns the Output node of the graph (the first one for subgraphs), or an unset handle. */
	[[nodiscard]] CARBON_MESH_EXPORT AnimationNodeId GetOutputNode() const;

	/** @brief Returns the SubgraphInput nodes in interface order. */
	[[nodiscard]] CARBON_MESH_EXPORT const std::vector<AnimationNodeId>& GetInterfaceInputs() const;

	/** @brief Returns the Output nodes in interface order. */
	[[nodiscard]] CARBON_MESH_EXPORT const std::vector<AnimationNodeId>& GetInterfaceOutputs() const;

	/** @brief Returns the parent graph for a subgraph or state graph, nullptr for the root graph. */
	[[nodiscard]] CARBON_MESH_EXPORT const AnimationGraphBuilder* GetParent() const;

	/** @brief Returns true for subgraphs, whose SubgraphInput and Output nodes are the sockets of their Subgraph node.
	* Returns false for the root graph and state graphs, which have no SubgraphInput nodes and one Pose Output node. */
	[[nodiscard]] CARBON_MESH_EXPORT bool HasInterface() const;

	/** @brief Returns the network the graph belongs to. */
	[[nodiscard]] CARBON_MESH_EXPORT const AnimationNetworkBuilder& GetNetwork() const;

	/** @brief Sets the display name of a node. */
	CARBON_MESH_EXPORT ValidationResult SetNodeName( AnimationNodeId node, std::string_view name );

	/** @brief Returns the number of input sockets of a node, 0 for invalid handles. */
	[[nodiscard]] CARBON_MESH_EXPORT uint32_t GetInputCount( AnimationNodeId node ) const;
	/** @brief Returns the number of output sockets of a node, 0 for invalid handles. */
	[[nodiscard]] CARBON_MESH_EXPORT uint32_t GetOutputCount( AnimationNodeId node ) const;
	/** @brief Returns the type of an input socket. The socket must exist. */
	[[nodiscard]] CARBON_MESH_EXPORT AnimationSocketType GetInputType( AnimationSocketRef input ) const;
	/** @brief Returns the type of an output socket. The socket must exist. */
	[[nodiscard]] CARBON_MESH_EXPORT AnimationSocketType GetOutputType( AnimationSocketRef output ) const;
	/** @brief Returns the name of an input socket, or an empty string if it doesn't exist. */
	[[nodiscard]] CARBON_MESH_EXPORT std::string GetInputName( AnimationSocketRef input ) const;
	/** @brief Returns the kind of value of a Float input socket. Inputs that are not listed in AnimationNodeTypeInfo
	* (Expression and NetworkReference inputs, Subgraph and Output interface sockets) and missing sockets are Number. */
	[[nodiscard]] CARBON_MESH_EXPORT AnimationValueKind GetInputValueKind( AnimationSocketRef input ) const;
	/** @brief Returns the name of an output socket, or an empty string if it doesn't exist. */
	[[nodiscard]] CARBON_MESH_EXPORT std::string GetOutputName( AnimationSocketRef output ) const;

	/** @brief Connects an output socket to an input socket.
	* Fails if the sockets don't exist, the types differ, the input already has an incoming edge, or the edge would
	* create a cycle.
	*/
	CARBON_MESH_EXPORT ValidationResult Connect( AnimationSocketRef from, AnimationSocketRef to );

	/** @brief Removes the edge connected to an input socket.
	* @return false if the input has no incoming edge.
	*/
	CARBON_MESH_EXPORT bool Disconnect( AnimationSocketRef to );

	/** @brief Returns the output socket connected to an input socket, if any. */
	[[nodiscard]] CARBON_MESH_EXPORT std::optional<AnimationSocketRef> GetConnection( AnimationSocketRef to ) const;

	/** @brief Returns all edges in the graph. */
	[[nodiscard]] CARBON_MESH_EXPORT const std::vector<AnimationEdge>& GetEdges() const;

	/** @brief Sets the constant used by a Float input without an incoming edge. Any value is accepted, whatever the
	* kind of the input (see GetInputValueKind). */
	CARBON_MESH_EXPORT ValidationResult SetInputConstant( AnimationSocketRef input, float value );

	/** @brief Sets the animation sampled by an AnimationSample node.
	* @param assetPath Path of the CMF or CAM file, resolved by the network's asset loader or the embedded assets. For a
	* CAM file, the animation is played from the CMF file it references, with the markers the CAM file has for it.
	* @param animationName Name of the animation in the file; empty selects the first animation.
	*/
	CARBON_MESH_EXPORT ValidationResult SetAnimation( AnimationNodeId node, std::string_view assetPath, std::string_view animationName );

	/** @brief Sets the sync group of an AnimationSample node. All AnimationSample nodes of an instance with the same
	* sync group play in the same phase, see AnimationSyncRole.
	* @param syncGroup Name of the group; empty removes the node from its group.
	*/
	CARBON_MESH_EXPORT ValidationResult SetSyncGroup( AnimationNodeId node, std::string_view syncGroup );

	/** @brief Sets the role of an AnimationSample node in its sync group. Fails for values that are not enumerators. */
	CARBON_MESH_EXPORT ValidationResult SetSyncRole( AnimationNodeId node, AnimationSyncRole role );

	/** @brief Sets the network played by a NetworkReference node. The inputs of the node are left unchanged; call
	* RefreshReferenceInputs once the network is loaded to match them to its parameters.
	* @param networkPath Path of the CAN file, resolved by the network's asset loader or the embedded assets.
	*/
	CARBON_MESH_EXPORT ValidationResult SetNetworkReference( AnimationNodeId node, std::string_view networkPath );

	/** @brief Sets the inputs of a NetworkReference node. Edges and constants of inputs that keep their name move with
	* them; edges to inputs that are no longer listed are removed. New inputs get the default value of the referenced
	* parameter as constant, if the network is loaded. Fails if the names are not unique or empty.
	*/
	CARBON_MESH_EXPORT ValidationResult SetReferenceInputs( AnimationNodeId node, std::vector<AnimationReferenceInput> inputs );

	/** @brief Matches the inputs of a NetworkReference node to the parameters of the referenced network: one input per
	* parameter, in parameter order (see SetReferenceInputs). Inputs keep their overridden flag by name. Fails if the
	* network is not loaded.
	*/
	CARBON_MESH_EXPORT ValidationResult RefreshReferenceInputs( AnimationNodeId node );

	/** @brief Sets whether an input of a NetworkReference node uses its constant instead of the default value of the
	* referenced parameter when it is not connected. */
	CARBON_MESH_EXPORT ValidationResult SetReferenceInputOverridden( AnimationSocketRef input, bool overridden );

	/** @brief Returns true if the referenced network of a NetworkReference node is loaded and the inputs of the node
	* don't match its parameters (see RefreshReferenceInputs). */
	[[nodiscard]] CARBON_MESH_EXPORT bool AreReferenceInputsOutOfDate( AnimationNodeId node ) const;

	/** @brief Sets all settings of a Blend1D node. Fails if the smoothing mode is not an enumerator.
	*
	* Settings that can't be evaluated, such as an empty x range or animations at the same position, are accepted so
	* that editors can pass through them while the user edits; GetErrors reports them.
	*/
	CARBON_MESH_EXPORT ValidationResult SetBlend1D( AnimationNodeId node, AnimationBlend1DSettings settings );

	/** @brief Sets all settings of a Blend2D node. Fails if the smoothing or blend mode is not an enumerator.
	*
	* Like SetBlend1D, it accepts settings that can't be evaluated, such as empty ranges or animations at the same
	* position; GetErrors reports them.
	*/
	CARBON_MESH_EXPORT ValidationResult SetBlend2D( AnimationNodeId node, AnimationBlend2DSettings settings );

	/** @brief Sets all settings of an AdditiveBlend1D node. Fails if the smoothing mode or a base pose is not an
	* enumerator. Like SetBlend1D, it accepts settings that can't be evaluated; GetErrors reports them. */
	CARBON_MESH_EXPORT ValidationResult SetAdditiveBlend1D( AnimationNodeId node, AnimationAdditiveBlend1DSettings settings );

	/** @brief Sets all settings of an AdditiveBlend2D node. Fails if the smoothing or blend mode or a base pose is not
	* an enumerator. Like SetBlend2D, it accepts settings that can't be evaluated; GetErrors reports them. */
	CARBON_MESH_EXPORT ValidationResult SetAdditiveBlend2D( AnimationNodeId node, AnimationAdditiveBlend2DSettings settings );

	/** @brief Sets the name of a RuntimeAnimation node, which AnimationNetworkInstance::PlayRuntimeAnimation finds the
	* node by. Empty names and names used by other RuntimeAnimation nodes are accepted so that editors can pass through
	* them while the user edits; GetErrors reports them. */
	CARBON_MESH_EXPORT ValidationResult SetRuntimeAnimationName( AnimationNodeId node, std::string_view name );

	/** @brief Sets the number of pose inputs of a Switch or RandomSwitch node. Edges to removed inputs are removed. */
	CARBON_MESH_EXPORT ValidationResult SetPoseInputCount( AnimationNodeId node, uint32_t count );

	/** @brief Sets the relative probabilities of the pose inputs of a RandomSwitch node; empty means uniform. */
	CARBON_MESH_EXPORT ValidationResult SetRandomWeights( AnimationNodeId node, std::vector<float> weights );

	/** @brief Sets whether a RandomSwitch node picks a new input when it becomes active after being inactive. */
	CARBON_MESH_EXPORT ValidationResult SetRerollOnActivate( AnimationNodeId node, bool reroll );

	/** @brief Sets the skeleton bone mask name used by a NamedBoneWeights node. */
	CARBON_MESH_EXPORT ValidationResult SetBoneMask( AnimationNodeId node, std::string_view maskName );

	/** @brief Sets the weight a NamedBoneWeights node gives all scalar curves. */
	CARBON_MESH_EXPORT ValidationResult SetMaskCurveWeight( AnimationNodeId node, float weight );

	/** @brief Sets the per-bone weights of a BoneWeights node. */
	CARBON_MESH_EXPORT ValidationResult SetBoneWeights( AnimationNodeId node, std::vector<AnimationNamedBoneWeight> weights, float defaultWeight );

	/** @brief Sets the per-scalar curve weights of a BoneWeights node and the weight of the scalar curves not listed. */
	CARBON_MESH_EXPORT ValidationResult SetCurveWeights( AnimationNodeId node, std::vector<AnimationNamedBoneWeight> weights, float defaultWeight );

	/** @brief Sets the expression of an Expression node.
	* The expression is parsed immediately; parse errors are returned and leave the node unchanged.
	* @param expression Expression text, for example `clamp01( speed / 4 )`.
	* @param inputNames Names of the variables used in the expression; each becomes a Float input socket. The
	* expression can also use the built-in networkTime variable unless an input has that name.
	*/
	CARBON_MESH_EXPORT ValidationResult SetExpression( AnimationNodeId node, std::string_view expression, std::vector<std::string> inputNames );

	/** @brief Sets the network parameter output by a Parameter node. */
	CARBON_MESH_EXPORT ValidationResult SetParameter( AnimationNodeId node, uint32_t parameterIndex );

	/** @brief Sets the name and type of a subgraph interface socket (a SubgraphInput or subgraph Output node).
	* The Output node of the root graph is always a Pose. Edges to the changed socket in the parent graph are removed
	* if the type changes.
	*/
	CARBON_MESH_EXPORT ValidationResult SetInterfaceSocket( AnimationNodeId node, std::string_view name, AnimationSocketType type );

	/** @brief Returns the graph contained in a Subgraph node, or nullptr. */
	[[nodiscard]] CARBON_MESH_EXPORT AnimationGraphBuilder* GetSubgraph( AnimationNodeId node );
	/** @brief Returns the graph contained in a Subgraph node, or nullptr. */
	[[nodiscard]] CARBON_MESH_EXPORT const AnimationGraphBuilder* GetSubgraph( AnimationNodeId node ) const;

	/** @brief Adds a state with an empty graph to a StateMachine node.
	* @return Index of the new state, or INVALID_INDEX if the node is not a StateMachine node.
	*/
	CARBON_MESH_EXPORT uint32_t AddState( AnimationNodeId node, std::string_view name );

	/** @brief Removes a state of a StateMachine node together with its graph and the transitions from and to it.
	* Later states shift down by one. If the start state is removed, the first state becomes the start state.
	*/
	CARBON_MESH_EXPORT ValidationResult RemoveState( AnimationNodeId node, uint32_t state );

	/** @brief Sets the name of a state of a StateMachine node. */
	CARBON_MESH_EXPORT ValidationResult SetStateName( AnimationNodeId node, uint32_t state, std::string_view name );

	/** @brief Sets the state a StateMachine node starts in. */
	CARBON_MESH_EXPORT ValidationResult SetStartState( AnimationNodeId node, uint32_t state );

	/** @brief Sets whether a StateMachine node continues in its previous state, instead of restarting from the start
	* state, when it becomes active after being inactive. */
	CARBON_MESH_EXPORT ValidationResult SetResumeOnActivate( AnimationNodeId node, bool resume );

	/** @brief Adds a transition to a StateMachine node.
	* @return Index of the new transition, or INVALID_INDEX if the node is not a StateMachine node or the transition
	* is invalid (see SetTransition).
	*/
	CARBON_MESH_EXPORT uint32_t AddTransition( AnimationNodeId node, const AnimationTransition& transition );

	/** @brief Changes a transition of a StateMachine node.
	* Fails if a state index, the condition or the signal is invalid, or the duration or timeout is negative. The
	* transition is left unchanged in that case. A Signal condition may have no signal (can::NO_INDEX). Expressions
	* that don't parse are accepted, because an expression can also stop parsing when a parameter is renamed;
	* GetErrors reports them, and ValidateTransition checks them beforehand.
	*/
	CARBON_MESH_EXPORT ValidationResult SetTransition( AnimationNodeId node, uint32_t index, const AnimationTransition& transition );

	/** @brief Removes a transition of a StateMachine node. Later transitions shift down by one. */
	CARBON_MESH_EXPORT ValidationResult RemoveTransition( AnimationNodeId node, uint32_t index );

	/** @brief Returns the graph of a state of a StateMachine node, or nullptr. */
	[[nodiscard]] CARBON_MESH_EXPORT AnimationGraphBuilder* GetStateGraph( AnimationNodeId node, uint32_t state );
	/** @brief Returns the graph of a state of a StateMachine node, or nullptr. */
	[[nodiscard]] CARBON_MESH_EXPORT const AnimationGraphBuilder* GetStateGraph( AnimationNodeId node, uint32_t state ) const;

	/** @brief Checks a transition of a StateMachine node without changing anything: everything SetTransition checks,
	* and whether the expression of an Expression condition or the guard of a Signal condition parses. An empty
	* expression passes, but GetErrors reports it for Expression conditions. Editors can use it to report problems
	* while the user types. */
	[[nodiscard]] CARBON_MESH_EXPORT ValidationResult ValidateTransition( AnimationNodeId node, const AnimationTransition& transition ) const;

private:
	friend class AnimationNetworkBuilder;

	struct Slot
	{
		uint32_t generation = 0;
		bool alive = false;
		AnimationNode node;
		std::unique_ptr<AnimationGraphBuilder> subgraph;
		/** Graphs of the states of a StateMachine node, in state index order. */
		std::vector<std::unique_ptr<AnimationGraphBuilder>> states;
	};

	AnimationGraphBuilder( AnimationNetworkBuilder& network, AnimationGraphBuilder* parent, AnimationNodeId ownerNode, bool hasInterface );

	/** Calls visitor for each graph contained in a slot: its subgraph and its state graphs. */
	template <typename Visitor>
	static void ForEachChildGraph( const Slot& slot, const Visitor& visitor )
	{
		if( slot.subgraph )
		{
			visitor( *slot.subgraph );
		}
		for( const auto& state : slot.states )
		{
			visitor( *state );
		}
	}
	/** Replaces the contents of this empty graph with a copy of another graph, keeping node handles, and acquires the
	* assets and networks the copied nodes reference. */
	void CopyFrom( const AnimationGraphBuilder& source );
	/** Checks the parts of a transition that SetTransition requires to be valid: everything except the expression. */
	[[nodiscard]] ValidationResult CheckTransition( AnimationNodeId node, const AnimationTransition& transition ) const;

	Slot* FindSlot( AnimationNodeId node );
	[[nodiscard]] const Slot* FindSlot( AnimationNodeId node ) const;
	Slot* FindSlot( AnimationNodeId node, AnimationNodeType type, ValidationResult& result );
	template <typename Settings>
	ValidationResult SetBlendSpace( AnimationNodeId node, AnimationNodeType type, Settings settings );
	[[nodiscard]] bool IsReachable( AnimationNodeId from, AnimationNodeId to ) const;
	[[nodiscard]] static AnimationSocketType GetSocketType( const Slot& slot, uint32_t socket, bool input );
	void RemoveEdgesIf( const std::function<bool( const AnimationEdge& )>& predicate );
	void OnInterfaceSocketRemoved( bool input, uint32_t socket );
	void OnInterfaceSocketChanged( bool input, uint32_t socket );
	void ReleaseAssets();
	void MarkModified();

	AnimationNetworkBuilder* m_network = nullptr;
	AnimationGraphBuilder* m_parent = nullptr;
	AnimationNodeId m_ownerNode;
	/** True for subgraphs, whose SubgraphInput and Output nodes are the sockets of their Subgraph node. False for the
	* root graph and state graphs. */
	bool m_hasInterface = false;
	std::vector<Slot> m_slots;
	std::vector<AnimationEdge> m_edges;
	std::vector<AnimationNodeId> m_interfaceInputs;
	std::vector<AnimationNodeId> m_interfaceOutputs;
};

/** @brief A graph of a network and its nodes in a fixed order (see AnimationNetworkBuilder::GetSaveLayout and
* AnimationNetworkBuilder::GetLayout). */
struct AnimationGraphLayout
{
	/** The graph. */
	const AnimationGraphBuilder* graph = nullptr;
	/** Nodes of the graph; the position of a node is its index in the layout's numbering of the graph. */
	std::vector<AnimationNodeId> nodes;
};

/** @brief Editable animation network: a graph of nodes that combines skeleton poses, a set of control parameters
* and references to the skeleton and animations it uses.
*
* The builder is meant for tools. It favors simple data structures over memory efficiency and saves networks in the
* CAN format (Save), which AnimationNetwork loads for playback. CAN files can't be loaded back into a builder: they
* only keep the parts of embedded assets the network uses, so tools store the network in their own format.
*
* Assets referenced by path are loaded through the AnimationAssetLoader passed to the constructor unless an
* embedded asset with the same path exists (see EmbedAsset); they are needed to validate the network against the
* skeleton and animations. Networks referenced by NetworkReference nodes are loaded the same way, together with the
* networks they reference, to find their parameters and reference cycles. Loading may complete asynchronously; IsReady
* returns true once all referenced assets are loaded and the network has no errors.
*/
class AnimationNetworkBuilder
{
public:
	static constexpr uint32_t INVALID_PARAMETER = 0xffffffff;
	/** Value returned by AddSignal and FindSignal on failure. */
	static constexpr uint32_t INVALID_SIGNAL = 0xffffffff;

	/** @brief Creates an empty network. The loader must outlive the network. */
	CARBON_MESH_EXPORT explicit AnimationNetworkBuilder( AnimationAssetLoader& loader );
	CARBON_MESH_EXPORT ~AnimationNetworkBuilder();

	AnimationNetworkBuilder( const AnimationNetworkBuilder& ) = delete;
	AnimationNetworkBuilder( AnimationNetworkBuilder&& ) = delete;
	AnimationNetworkBuilder& operator=( const AnimationNetworkBuilder& ) = delete;
	AnimationNetworkBuilder& operator=( AnimationNetworkBuilder&& ) = delete;

	/** @brief Sets the skeleton the network animates.
	* @param assetPath Path of the CMF file containing the skeleton.
	* @param skeletonName Name of the skeleton in the file; empty selects the first skeleton.
	*/
	CARBON_MESH_EXPORT void SetSkeleton( std::string_view assetPath, std::string_view skeletonName );
	/** @brief Returns the asset path of the skeleton. */
	[[nodiscard]] CARBON_MESH_EXPORT const std::string& GetSkeletonPath() const;
	/** @brief Returns the skeleton name. */
	[[nodiscard]] CARBON_MESH_EXPORT const std::string& GetSkeletonName() const;
	/** @brief Returns the skeleton if it is loaded and found, otherwise nullptr. */
	[[nodiscard]] CARBON_MESH_EXPORT const Skeleton* GetSkeleton() const;

	/** @brief Embeds a CMF or CAN file into the network. References to the path resolve to the embedded data instead of
	* going through the asset loader.
	*
	* For CMF files, Save stores only the skeleton and the animations the network references from the file; meshes and
	* the other skeletons and animations are left out. For CAN files, Save stores the networks of the file. References
	* of embedded networks to other CAN files are embedded too if those files are embedded under their path.
	* @param assetPath Path under which the asset is referenced.
	* @param file Contents of a CMF or CAN file. The file is validated. CAM files can't be embedded.
	*/
	CARBON_MESH_EXPORT ValidationResult EmbedAsset( std::string_view assetPath, std::vector<uint8_t> file );
	/** @brief Removes an embedded asset; references to its path go through the asset loader afterwards.
	* @return false if no asset is embedded under the path.
	*/
	CARBON_MESH_EXPORT bool RemoveEmbeddedAsset( std::string_view assetPath );
	/** @brief Returns the paths of all embedded assets. */
	[[nodiscard]] CARBON_MESH_EXPORT std::vector<std::string> GetEmbeddedAssetPaths() const;
	/** @brief Returns the contents of an embedded CMF or CAN file, or nullptr. */
	[[nodiscard]] CARBON_MESH_EXPORT const std::vector<uint8_t>* GetEmbeddedAsset( std::string_view assetPath ) const;

	/** @brief Sets the asset path the network is saved under, so that references to it from the networks it references
	* are reported as cycles. Empty by default. */
	CARBON_MESH_EXPORT void SetOwnPath( std::string_view assetPath );
	/** @brief Returns the asset path set with SetOwnPath. */
	[[nodiscard]] CARBON_MESH_EXPORT const std::string& GetOwnPath() const;

	/** @brief Adds a control parameter.
	* @return Index of the new parameter, or INVALID_PARAMETER if the name is empty or already used.
	*/
	CARBON_MESH_EXPORT uint32_t AddParameter( const AnimationParameter& parameter );
	/** @brief Changes a control parameter. Fails if the index is invalid or the new name is used by another parameter. */
	CARBON_MESH_EXPORT ValidationResult SetParameter( uint32_t index, const AnimationParameter& parameter );
	/** @brief Removes a control parameter. Fails if a Parameter node references it. Parameters after it shift down by
	* one. Signal actions that set the parameter keep no parameter (can::NO_INDEX); GetErrors reports them. */
	CARBON_MESH_EXPORT ValidationResult RemoveParameter( uint32_t index );
	/** @brief Returns the index of the parameter with the given name, or INVALID_PARAMETER. */
	[[nodiscard]] CARBON_MESH_EXPORT uint32_t FindParameter( std::string_view name ) const;
	/** @brief Returns all control parameters. */
	[[nodiscard]] CARBON_MESH_EXPORT const std::vector<AnimationParameter>& GetParameters() const;

	/** @brief Adds a signal.
	* @return Index of the new signal, or INVALID_SIGNAL if the signal is invalid (see SetSignal).
	*/
	CARBON_MESH_EXPORT uint32_t AddSignal( const AnimationSignal& signal );
	/** @brief Changes a signal. Fails if the index is invalid, the name is empty or used by another signal, the
	* argument names are not unique, empty or more than can::MAX_SIGNAL_ARGUMENTS, or an action has an invalid type or
	* parameter index. Actions without a parameter (can::NO_INDEX) and expressions that don't parse are accepted;
	* GetErrors reports them, and ValidateSignalExpression checks expressions beforehand. */
	CARBON_MESH_EXPORT ValidationResult SetSignal( uint32_t index, const AnimationSignal& signal );
	/** @brief Removes a signal. Signals after it shift down by one. Transitions with a Signal condition for it keep no
	* signal (can::NO_INDEX); GetErrors reports them. */
	CARBON_MESH_EXPORT ValidationResult RemoveSignal( uint32_t index );
	/** @brief Returns the index of the signal with the given name, or INVALID_SIGNAL. */
	[[nodiscard]] CARBON_MESH_EXPORT uint32_t FindSignal( std::string_view name ) const;
	/** @brief Returns all signals. */
	[[nodiscard]] CARBON_MESH_EXPORT const std::vector<AnimationSignal>& GetSignals() const;
	/** @brief Checks whether an expression of a signal action parses: an expression over the network parameters, the
	* built-in networkTime variable and the arguments. Editors can use it to report problems while the user types.
	* @param argumentNames Names of the arguments of the signal.
	* @param expression Expression text. */
	[[nodiscard]] CARBON_MESH_EXPORT ValidationResult ValidateSignalExpression( const std::vector<std::string>& argumentNames, std::string_view expression ) const;

	/** @brief Sets a metadata entry, replacing the value if the key already exists. Save stores the entries in the
	* Metadata section of the file, sorted by key.
	* @return false if the key is empty.
	*/
	CARBON_MESH_EXPORT bool SetMetadata( std::string_view key, std::string_view value );
	/** @brief Removes a metadata entry.
	* @return false if there is no entry with the key.
	*/
	CARBON_MESH_EXPORT bool RemoveMetadata( std::string_view key );
	/** @brief Returns all metadata entries, sorted by key. */
	[[nodiscard]] CARBON_MESH_EXPORT const std::map<std::string, std::string, std::less<>>& GetMetadata() const;

	/** @brief Returns the root graph. */
	[[nodiscard]] CARBON_MESH_EXPORT AnimationGraphBuilder& GetRootGraph();
	/** @brief Returns the root graph. */
	[[nodiscard]] CARBON_MESH_EXPORT const AnimationGraphBuilder& GetRootGraph() const;

	/** @brief Returns true if some referenced assets are still loading. */
	[[nodiscard]] CARBON_MESH_EXPORT bool HasPendingAssets() const;
	/** @brief Returns descriptions of all problems that prevent the network from being evaluated. Assets that are
	* still loading are not reported as errors, and neither are problems of nodes that are not used (see Save). */
	[[nodiscard]] CARBON_MESH_EXPORT std::vector<std::string> GetErrors() const;
	/** @brief Returns descriptions of problems the network works around when it is evaluated: animations that are
	* not set, failed to load or are missing play the rest pose, missing bone masks weight all bones fully and weights
	* of unknown bones are ignored. Problems of nodes that are not used (see Save) are not reported. */
	[[nodiscard]] CARBON_MESH_EXPORT std::vector<std::string> GetWarnings() const;
	/** @brief Returns true if all assets are loaded and the network has no errors. It may have warnings. */
	[[nodiscard]] CARBON_MESH_EXPORT bool IsReady() const;

	/** @brief Returns the loaded data of a referenced asset, or nullptr if it isn't referenced, loaded or failed. For a
	* CAM asset, it is the CMF file the CAM file references. */
	[[nodiscard]] CARBON_MESH_EXPORT const cmf::Data* GetAssetData( std::string_view assetPath ) const;

	/** @brief Returns the contents of a referenced CAM asset, or nullptr if it isn't referenced, loaded, failed or isn't
	* a CAM file. cam::FindAnimationMarkers returns the markers of one of its animations. */
	[[nodiscard]] CARBON_MESH_EXPORT const cam::MarkerFile* GetAssetMarkers( std::string_view assetPath ) const;

	/** @brief Returns the animation an AnimationSample node or a blend space entry with the given asset and animation
	* name plays, or nullptr if the asset isn't referenced, loaded or failed, or the animation isn't found. For a CAM
	* asset, the animation is looked up in the CMF file the CAM file references. */
	[[nodiscard]] CARBON_MESH_EXPORT const Animation* GetAnimation( std::string_view assetPath, std::string_view animationName ) const;

	/** @brief Returns the root network of a CAN file referenced by a NetworkReference node (directly or through other
	* referenced networks), or nullptr if it isn't referenced, loaded or failed to load. */
	[[nodiscard]] CARBON_MESH_EXPORT const can::NetworkData* GetReferencedNetwork( std::string_view networkPath ) const;

	/** @brief Saves the network in the CAN format.
	*
	* Only used nodes are stored: nodes connected, directly or through other nodes, to the Output node of the root
	* graph, the Output nodes of the state graphs of used StateMachine nodes or the interface nodes of the subgraphs
	* of used Subgraph nodes. Other nodes, together with their subgraphs, state graphs and assets, are left out. They
	* are not validated either, so GetErrors and GetWarnings don't report their problems.
	*
	* Node handles are not stored: nodes are numbered in slot order without removed and unused nodes (see
	* GetSaveLayout). References to embedded assets are resolved when saving, and the referenced skeleton and
	* animations are stored in the file. Saving fails if one of them is not found in its embedded asset.
	* @param file Receives the contents of the CAN file. It is left unchanged if saving fails.
	*/
	[[nodiscard]] CARBON_MESH_EXPORT ValidationResult Save( std::vector<uint8_t>& file ) const;

	/** @brief Returns the graphs Save stores, in stored order starting with the root graph, with the nodes it stores
	* in stored order. Use it to associate data with nodes of a saved file. Nodes that are not listed are not used
	* (see Save). */
	[[nodiscard]] CARBON_MESH_EXPORT std::vector<AnimationGraphLayout> GetSaveLayout() const;

	/** @brief Returns all graphs, starting with the root graph, with all their nodes in slot order, including the
	* nodes and graphs Save leaves out. Graphs are numbered like in GetSaveLayout, but the graphs of unused nodes get
	* numbers too. Use it to refer to nodes by position, for example to find them again after the network is built
	* again from the same description. */
	[[nodiscard]] CARBON_MESH_EXPORT std::vector<AnimationGraphLayout> GetLayout() const;

	/** @brief Removes all nodes, parameters, signals, metadata, embedded assets and the skeleton reference. */
	CARBON_MESH_EXPORT void Clear();

	/** @brief Replaces the contents of the network with a copy of another network: its nodes and graphs, parameters,
	* signals, metadata, embedded assets, skeleton reference and own path (see SetOwnPath).
	*
	* Node handles are kept, so a node of the source has the same handle in the copy, and graphs are at the same
	* places: GetSubgraph and GetStateGraph return the corresponding graphs for the same handles. Editors can use the
	* copy to change a network, for example for a preview, without changing the original.
	*
	* Referenced assets are requested through this network's loader, which may differ from the source's. With a
	* loader that keeps loaded files, they are available immediately. Copying a network onto itself does nothing.
	*/
	CARBON_MESH_EXPORT void CopyFrom( const AnimationNetworkBuilder& source );

	/** @brief Returns a counter that changes whenever the network or one of its assets changes, for example to
	* track unsaved changes in an editor. */
	[[nodiscard]] CARBON_MESH_EXPORT uint64_t GetGeneration() const;

private:
	friend class AnimationGraphBuilder;
	class Serializer;

	enum class AssetState : uint8_t
	{
		Pending,
		Loaded,
		Failed,
	};

	struct AssetEntry
	{
		AssetState state = AssetState::Pending;
		const cmf::Data* data = nullptr;
		/** Contents of a loaded CAM file, or nullptr. Once it is set, the CMF file it references is requested too. */
		const cam::MarkerFile* markers = nullptr;
		uint32_t referenceCount = 0;
		uint32_t requestId = 0;
		bool embedded = false;
	};

	struct EmbeddedAsset
	{
		/** Original file contents, returned by GetEmbeddedAsset. */
		std::vector<uint8_t> file;
		/** Copy of the file with offsets converted to pointers; data or networks points into it. */
		std::vector<uint8_t> loaded;
		/** Contents of a CMF file, or nullptr. */
		const cmf::Data* data = nullptr;
		/** Contents of a CAN file, or nullptr. */
		const can::Networks* networks = nullptr;
	};

	/** A CAN file referenced by a NetworkReference node, or by a network referenced by one. */
	struct NetworkEntry
	{
		AssetState state = AssetState::Pending;
		const can::Networks* networks = nullptr;
		/** Why loading failed, if the builder knows it; the loader reports why it couldn't load a file. */
		std::string error;
		/** Number of NetworkReference nodes of this network referencing the file. */
		uint32_t referenceCount = 0;
		uint32_t requestId = 0;
		bool embedded = false;
		/** The file was requested from the loader and must be released. */
		bool requested = false;
	};

	void AcquireAsset( const std::string& assetPath );
	void ReleaseAsset( const std::string& assetPath );
	void RequestFromLoader( const std::string& assetPath, AssetEntry& entry );
	void ReleaseFromLoader( const std::string& assetPath, const AssetEntry& entry );
	void RequestCmf( std::string_view path, uint32_t requestId );
	[[nodiscard]] AssetEntry* FindRequest( uint32_t requestId );
	void OnMarkersLoaded( uint32_t requestId, const cam::MarkerFile* markers );
	void OnAssetLoaded( uint32_t requestId, const cmf::Data* data );
	ValidationResult EmbedNetwork( const std::string& assetPath, std::vector<uint8_t> file );
	void AcquireNetwork( const std::string& networkPath );
	void ReleaseNetwork( const std::string& networkPath );
	void LoadNetwork( const std::string& networkPath, NetworkEntry& entry );
	void OnNetworkLoaded( uint32_t requestId, const can::Networks* networks );
	void UpdateReferencedNetworks();
	[[nodiscard]] std::vector<std::string> FindReferenceCycle( const std::string& networkPath ) const;
	void ValidateNetworkReference( const AnimationGraphBuilder& graph, AnimationNodeId id, const AnimationNetworkReferenceSettings& settings, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings ) const;
	void CollectProblems( std::vector<std::string>* errors, std::vector<std::string>* warnings ) const;
	void ValidateNode( const AnimationGraphBuilder& graph, AnimationNodeId id, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings ) const;
	void ValidateStateMachine( const AnimationGraphBuilder& graph, AnimationNodeId id, const AnimationStateMachineSettings& settings, const std::string& prefix, std::vector<std::string>& errors ) const;
	[[nodiscard]] ValidationResult ParseTransitionExpression( const std::string& expression, const std::vector<std::string>* argumentNames ) const;
	[[nodiscard]] ValidationResult CheckSignal( uint32_t index, const AnimationSignal& signal ) const;
	void ValidateSignals( std::vector<std::string>& errors ) const;
	void ValidateAnimationAsset( const std::string& assetPath, const std::string& animationName, const std::string& prefix, std::vector<std::string>& warnings ) const;
	template <typename Entry>
	void ValidateBlendEntries( const std::vector<Entry>& entries, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings ) const;
	template <typename Entry>
	void ValidateBlend1D( const AnimationBlend1DSettingsOf<Entry>& settings, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings ) const;
	template <typename Entry>
	void ValidateBlend2D( const AnimationBlend2DSettingsOf<Entry>& settings, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings ) const;
	/** Adds the sync group members of a node: an AnimationSample node with a sync group, or the members in the loaded
	* network played by a NetworkReference node. */
	void CollectSyncGroupMembers( const AnimationGraphBuilder& graph, AnimationNodeId id, const std::string& prefix, std::vector<detail::SyncGroupMember>& members ) const;
	[[nodiscard]] bool IsParameterReferenced( uint32_t index ) const;
	void ShiftParameterReferences( uint32_t removedIndex );
	void ShiftSignalReferences( uint32_t removedIndex );
	void MarkModified();

	AnimationAssetLoader* m_loader = nullptr;
	std::shared_ptr<bool> m_aliveToken;
	std::map<std::string, AssetEntry, std::less<>> m_assets;
	std::map<std::string, EmbeddedAsset, std::less<>> m_embeddedAssets;
	/** CAN files referenced directly by NetworkReference nodes, or indirectly by the networks they reference. */
	std::map<std::string, NetworkEntry, std::less<>> m_networks;
	/** True while UpdateReferencedNetworks runs, so that loader callbacks don't start it again. */
	bool m_updatingNetworks = false;
	std::string m_ownPath;
	uint32_t m_nextRequestId = 1;
	std::string m_skeletonPath;
	std::string m_skeletonName;
	std::vector<AnimationParameter> m_parameters;
	std::vector<AnimationSignal> m_signals;
	std::map<std::string, std::string, std::less<>> m_metadata;
	uint64_t m_generation = 1;
	std::unique_ptr<AnimationGraphBuilder> m_rootGraph;
};

}
