// Copyright © 2026 CCP ehf.

#pragma once

#include "cmf/can.h"
#include "cmf/cmf.h"
#include "cmf/utils.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

// Internal helpers describing the animation network node socket layouts and reading/validating CAN files. Shared by
// AnimationNetworkBuilder, AnimationNetwork and the network compiler.

namespace cmf::detail
{

/** Socket layout parameters of a node that don't depend on the graph. */
struct NodeShape
{
	can::NodeType type = can::NodeType::RestPose;
	/** Declared type of SubgraphInput and Output sockets. */
	can::SocketType interfaceType = can::SocketType::Pose;
	/** Number of pose inputs of Switch and RandomSwitch nodes. */
	uint32_t poseInputCount = 0;
	/** Number of inputs of Expression nodes. */
	uint32_t expressionInputCount = 0;
	/** Number of inputs of NetworkReference nodes. */
	uint32_t referenceInputCount = 0;
};

constexpr uint32_t SAMPLE_TIME_INPUT = 0;
constexpr uint32_t SAMPLE_LOOP_INPUT = 1;
constexpr uint32_t SAMPLE_SPEED_INPUT = 2;
constexpr uint32_t BLEND_POSE_A_INPUT = 0;
constexpr uint32_t BLEND_POSE_B_INPUT = 1;
constexpr uint32_t BLEND_ALPHA_INPUT = 2;
constexpr uint32_t BLEND_WEIGHTS_INPUT = 3;
constexpr uint32_t SWITCH_SELECTOR_INPUT = 0;
constexpr uint32_t ADDITIVE_POSE_INPUT = 0;
constexpr uint32_t ADDITIVE_BASE_INPUT = 1;
constexpr uint32_t ADDITIVE_ADDITIVE_INPUT = 2;
constexpr uint32_t ADDITIVE_ALPHA_INPUT = 3;
constexpr uint32_t ADDITIVE_WEIGHTS_INPUT = 4;
constexpr uint32_t BLEND_1D_X_INPUT = 0;
constexpr uint32_t BLEND_1D_LOOP_INPUT = 1;
constexpr uint32_t BLEND_1D_SPEED_INPUT = 2;
/** Name of the x input of Blend1D and Blend2D nodes that don't name it. */
constexpr const char* BLEND_1D_DEFAULT_INPUT_NAME = "x";
constexpr uint32_t BLEND_2D_X_INPUT = 0;
constexpr uint32_t BLEND_2D_Y_INPUT = 1;
constexpr uint32_t BLEND_2D_LOOP_INPUT = 2;
constexpr uint32_t BLEND_2D_SPEED_INPUT = 3;
/** Name of the y input of Blend2D nodes that don't name it. */
constexpr const char* BLEND_2D_DEFAULT_Y_INPUT_NAME = "y";
/** AdditiveBlend1D and AdditiveBlend2D nodes have the inputs of Blend1D and Blend2D nodes, followed by the pose, alpha
* and weights inputs. */
constexpr uint32_t ADDITIVE_BLEND_1D_POSE_INPUT = 3;
constexpr uint32_t ADDITIVE_BLEND_1D_ALPHA_INPUT = 4;
constexpr uint32_t ADDITIVE_BLEND_1D_WEIGHTS_INPUT = 5;
constexpr uint32_t ADDITIVE_BLEND_2D_POSE_INPUT = 4;
constexpr uint32_t ADDITIVE_BLEND_2D_ALPHA_INPUT = 5;
constexpr uint32_t ADDITIVE_BLEND_2D_WEIGHTS_INPUT = 6;
constexpr uint32_t RUNTIME_ANIMATION_POSE_INPUT = 0;

/** Returns 1 for Blend1D and AdditiveBlend1D nodes, 2 for Blend2D and AdditiveBlend2D nodes and 0 for other nodes. */
constexpr uint32_t GetBlendSpaceDimensions( can::NodeType type )
{
	if( type == can::NodeType::Blend1D || type == can::NodeType::AdditiveBlend1D )
	{
		return 1;
	}
	if( type == can::NodeType::Blend2D || type == can::NodeType::AdditiveBlend2D )
	{
		return 2;
	}
	return 0;
}

/** Returns true for AdditiveBlend1D and AdditiveBlend2D nodes. */
constexpr bool IsAdditiveBlendSpace( can::NodeType type )
{
	return type == can::NodeType::AdditiveBlend1D || type == can::NodeType::AdditiveBlend2D;
}

/** How the sockets of a node type are defined. */
enum class SocketLayout : uint8_t
{
	/** The inputs and the output are listed in NodeTypeInfo. */
	Fixed,
	/** SubgraphInput and Output: like Fixed, but the socket type is declared by the node. */
	Interface,
	/** Switch and RandomSwitch: the listed inputs followed by a configurable number of pose inputs. */
	Switch,
	/** Expression: one Float input per expression input name. */
	Expression,
	/** Subgraph: the sockets are the interface of the contained graph. */
	Subgraph,
	/** NetworkReference: one Float input per referenced parameter and a Pose output. */
	NetworkReference,
};

/** How the value of a Float socket is interpreted (mirrors AnimationValueKind). Not stored in files. */
enum class ValueKind : uint8_t
{
	Number,
	Boolean,
	Integer,
};

/** Description of an input socket with a fixed name and type. */
struct SocketInfo
{
	const char* name = "";
	can::SocketType type = can::SocketType::Float;
	/** Constant of the input in a newly created node. */
	float defaultValue = 0.f;
	/** Kind of value of a Float input. */
	ValueKind valueKind = ValueKind::Number;
};

/** Description of a node type: its name, sockets and data. All socket queries are derived from it. */
struct NodeTypeInfo
{
	const char* name = "";
	SocketLayout layout = SocketLayout::Fixed;
	/** Fixed inputs; for the Switch layout, the inputs preceding the pose inputs. */
	const SocketInfo* inputs = nullptr;
	uint32_t inputCount = 0;
	/** The node has an output socket (all except Output; Subgraph sockets come from its graph). */
	bool hasOutput = true;
	can::SocketType outputType = can::SocketType::Pose;
	const char* outputName = "pose";
	/** The node has type specific data in a table of the graph. */
	bool hasData = false;
};

/** Returns the description of a node type. The type must be defined (see can::IsDefinedNodeType). */
NodeTypeInfo GetNodeTypeInfo( can::NodeType type );

/** Returns the name of a node type. */
const char* GetNodeTypeName( can::NodeType type );

/** Returns true if the value is a valid SocketType. */
bool IsValidSocketType( can::SocketType type );

/** Returns the index of the first pose input of Switch and RandomSwitch nodes. */
uint32_t GetFirstSwitchPoseInput( can::NodeType type );

/** Returns the number of inputs of a node. Not valid for Subgraph nodes, whose sockets come from their graph. */
uint32_t GetInputCount( const NodeShape& shape );

/** Returns the number of outputs of a node. Not valid for Subgraph nodes. */
uint32_t GetOutputCount( can::NodeType type );

/** Returns the type of an input socket. Not valid for Subgraph nodes. */
can::SocketType GetInputType( const NodeShape& shape, uint32_t socket );

/** Returns the type of an output socket. Not valid for Subgraph nodes. */
can::SocketType GetOutputType( const NodeShape& shape );

/** Returns the fixed name of an input socket, or an empty string for sockets named by the node (Expression inputs,
* Output nodes in subgraphs). Not valid for Subgraph nodes. */
std::string GetInputName( const NodeShape& shape, uint32_t socket );

/** Returns the fixed name of the output socket, or an empty string for SubgraphInput nodes. */
std::string GetOutputName( can::NodeType type );

/** Returns the default constant of an input of a newly created node. */
float GetDefaultInputConstant( can::NodeType type, uint32_t socket );

/** Returns the kind of value of an input socket: listed in the socket table for fixed inputs, Number for the rest. */
ValueKind GetInputValueKind( const NodeShape& shape, uint32_t socket );

/** Returns true if nodes of the type have data in a per-type table of the graph. */
bool HasNodeData( can::NodeType type );

/** An AnimationSample node with a sync group, collected to validate the sync groups of a network. */
struct SyncGroupMember
{
	std::string group;
	can::SyncRole role = can::SyncRole::WeightedLeader;
	/** The time input of the node is connected, so it never follows. */
	bool timeConnected = false;
	/** Prefix of warnings about the node, for example "root: AnimationSample 'Walk': ". */
	std::string prefix;
};

/** Adds warnings about sync groups that are probably set up by mistake: Followers whose time input is connected,
* groups with a single member and groups with only Followers. */
void ValidateSyncGroups( const std::vector<SyncGroupMember>& members, std::vector<std::string>& warnings );

/** Returns the size of the graph table holding the data of nodes of the given type. */
size_t GetNodeTableSize( const can::Graph& graph, can::NodeType type );

/** Returns the graph table holding node data of type T. */
template <typename T>
const Span<T>& GetNodeTable( const can::Graph& graph )
{
	if constexpr( std::is_same_v<T, can::InterfaceNode> )
	{
		return graph.interfaceNodes;
	}
	else if constexpr( std::is_same_v<T, can::ParameterNode> )
	{
		return graph.parameterNodes;
	}
	else if constexpr( std::is_same_v<T, can::AnimationSampleNode> )
	{
		return graph.animationSampleNodes;
	}
	else if constexpr( std::is_same_v<T, can::SwitchNode> )
	{
		return graph.switchNodes;
	}
	else if constexpr( std::is_same_v<T, can::RandomSwitchNode> )
	{
		return graph.randomSwitchNodes;
	}
	else if constexpr( std::is_same_v<T, can::AdditiveBlendNode> )
	{
		return graph.additiveBlendNodes;
	}
	else if constexpr( std::is_same_v<T, can::NamedBoneWeightsNode> )
	{
		return graph.namedBoneWeightsNodes;
	}
	else if constexpr( std::is_same_v<T, can::BoneWeightsNode> )
	{
		return graph.boneWeightsNodes;
	}
	else if constexpr( std::is_same_v<T, can::SubgraphNode> )
	{
		return graph.subgraphNodes;
	}
	else if constexpr( std::is_same_v<T, can::ExpressionNode> )
	{
		return graph.expressionNodes;
	}
	else if constexpr( std::is_same_v<T, can::StateMachineNode> )
	{
		return graph.stateMachineNodes;
	}
	else if constexpr( std::is_same_v<T, can::NetworkReferenceNode> )
	{
		return graph.networkReferenceNodes;
	}
	else if constexpr( std::is_same_v<T, can::Blend1DNode> )
	{
		return graph.blend1DNodes;
	}
	else if constexpr( std::is_same_v<T, can::Blend2DNode> )
	{
		return graph.blend2DNodes;
	}
	else if constexpr( std::is_same_v<T, can::AdditiveBlend1DNode> )
	{
		return graph.additiveBlend1DNodes;
	}
	else if constexpr( std::is_same_v<T, can::AdditiveBlend2DNode> )
	{
		return graph.additiveBlend2DNodes;
	}
	else
	{
		static_assert( std::is_same_v<T, can::RuntimeAnimationNode>, "Unknown node data type" );
		return graph.runtimeAnimationNodes;
	}
}

/** Returns the type specific data of a node in a validated graph. */
template <typename T>
const T& GetNodeData( const can::Graph& graph, const can::Node& node )
{
	return GetNodeTable<T>( graph )[node.dataIndex];
}

/** Returns the shape of a node stored in a CAN file. */
NodeShape GetShape( const can::Graph& graph, const can::Node& node );

/** Returns the graph contained in a Subgraph node of a validated graph. */
const can::Graph& GetSubgraph( const can::NetworkData& data, const can::Graph& graph, const can::Node& node );

/** Returns the graph of a state of a StateMachine node of a validated graph. */
const can::Graph& GetStateGraph( const can::NetworkData& data, const can::Graph& graph, const can::Node& node, uint32_t state );

/** Name of the built-in variable of transition expressions holding the time spent in the current state. */
constexpr const char* STATE_TIME_VARIABLE = "stateTime";

/** Name of the built-in variable of Expression nodes and transition expressions holding the total time passed to the
* network instance. */
constexpr const char* NETWORK_TIME_VARIABLE = "networkTime";

/** Appends a built-in variable name to the variable names of an expression unless one of them hides it. */
inline void AddBuiltInVariable( std::vector<std::string>& names, const char* name )
{
	for( const auto& existing : names )
	{
		if( existing == name )
		{
			return;
		}
	}
	names.emplace_back( name );
}

/** Returns the variable names of an expression of a signal action (withStateTime false) or of a transition
* (withStateTime true): the argument names of the signal, then the parameter names no argument hides, then the built-in
* variables none of them hides. Names are unique, so the position of a name can be its variable index. */
inline std::vector<std::string> GetExpressionVariableNames( const std::vector<std::string>& argumentNames, const std::vector<std::string>& parameterNames, bool withStateTime )
{
	auto names = argumentNames;
	for( const auto& name : parameterNames )
	{
		if( std::find( argumentNames.begin(), argumentNames.end(), name ) == argumentNames.end() )
		{
			names.push_back( name );
		}
	}
	if( withStateTime )
	{
		AddBuiltInVariable( names, STATE_TIME_VARIABLE );
	}
	AddBuiltInVariable( names, NETWORK_TIME_VARIABLE );
	return names;
}

/** Socket queries on nodes stored in a CAN file, including Subgraph nodes. The data must be valid. */
uint32_t GetInputCount( const can::NetworkData& data, const can::Graph& graph, const can::Node& node );
uint32_t GetOutputCount( const can::NetworkData& data, const can::Graph& graph, const can::Node& node );
can::SocketType GetInputType( const can::NetworkData& data, const can::Graph& graph, const can::Node& node, uint32_t socket );
can::SocketType GetOutputType( const can::NetworkData& data, const can::Graph& graph, const can::Node& node, uint32_t socket );
std::string GetInputName( const can::NetworkData& data, const can::Graph& graph, const can::Node& node, uint32_t socket );

/** Checks that a CAN file is well formed: header, sections, CRC, span bounds, metadata, embedded skeleton and animations, all indices,
* socket types, one edge per input and no cycles, also between embedded networks. References to external networks are
* not followed. Networks that are well formed may still be incomplete (for example,
* have unconnected inputs); those problems are reported by AnimationNetwork::GetErrors. */
ValidationResult ValidateCanFile( const void* data, size_t size );

/** Returns the root network and the embedded networks of a validated CAN file. */
const can::Networks& GetNetworks( const void* file );

/** Returns the root network of a validated CAN file. */
const can::NetworkData& GetNetworkData( const void* file );

/** Returns the metadata of a validated CAN file, or nullptr if the file has no Metadata section. */
const cmf::Metadata* GetMetadata( const void* file );

/** Returns the skeleton with the given name, or the first skeleton if the name is empty. */
const cmf::Skeleton* FindSkeleton( const cmf::Data& data, std::string_view name );

/** Returns the animation with the given name, or the first animation if the name is empty. */
const cmf::Animation* FindAnimation( const cmf::Data& data, std::string_view name );

/** Returns true if an animation asset path refers to a CAM file: its extension is ".cam" in any case. */
bool IsCamPath( std::string_view path );

/** Returns the index of the bone with the given name, or can::NO_INDEX. */
uint32_t FindBone( const cmf::Skeleton& skeleton, std::string_view name );

/** Returns the bone mask with the given name, or nullptr. */
const cmf::BoneMask* FindBoneMask( const cmf::Skeleton& skeleton, std::string_view name );

/** Returns the factor a Blend1D node with speed extrapolation multiplies the playback speed by at an x value. */
float GetBlend1DSpeedScale( float x, float minX, float maxX );

/** The animations of a Blend1D node that contribute to the pose at an x value: the animation at index lower and the
* next one. */
struct Blend1DSegment
{
	uint32_t lower = 0;
	/** Weight of the animation after lower; lower has weight 1 - alpha. 0 if lower is the last animation. */
	float alpha = 0.f;
};

/** Returns the animations of a Blend1D node that contribute to the pose at an x value. positions must be sorted in
* increasing order and not empty. */
Blend1DSegment FindBlend1DSegment( const float* positions, uint32_t count, float x );

/** Largest number of animations of a Blend1D or Blend2D node that contribute to the pose at the same time. */
constexpr uint32_t MAX_BLEND_CONTRIBUTORS = 3;

/** An animation of a Blend1D or Blend2D node that contributes to the pose, by index within the node, and its weight. */
struct BlendContributor
{
	uint32_t entry = 0;
	float weight = 0.f;
};

/** The animations of a Blend1D or Blend2D node that contribute to the pose. The weights add up to 1. */
struct BlendContributors
{
	std::array<BlendContributor, MAX_BLEND_CONTRIBUTORS> items = {};
	uint32_t count = 0;

	/** Adds a contributor; animations without weight and animations beyond the maximum count are left out. */
	void Add( uint32_t entry, float weight )
	{
		if( weight > 0.f && count < MAX_BLEND_CONTRIBUTORS )
		{
			*( items.data() + count ) = { entry, weight };
			++count;
		}
	}

	[[nodiscard]] const BlendContributor* begin() const
	{
		return items.data();
	}

	[[nodiscard]] const BlendContributor* end() const
	{
		return items.data() + count;
	}
};

/** A position of a Blend2D node scaled by the ranges of the node, so that the ranges become [0, 1] on both axes. Weights
* and smoothing are computed in this space, so that they don't depend on the units of the axes. */
struct Blend2DPoint
{
	float x = 0.f;
	float y = 0.f;
};

/** Scales a position of a Blend2D node by its ranges (see Blend2DPoint). The ranges must not be empty. */
Blend2DPoint ScaleBlend2DPoint( float x, float y, float minX, float maxX, float minY, float maxY );

/** How the animations of a Blend2D node are blended: a Delaunay triangulation of their scaled positions or, when the
* positions lie on a line, their order along it. */
struct Blend2DLayout
{
	/** Scaled positions of the animations. */
	std::vector<Blend2DPoint> points;
	/** Corners of the triangles, counterclockwise. Empty if fewer than three positions don't lie on a line. */
	std::vector<std::array<uint32_t, 3>> triangles;
	/** Without triangles: the animations sorted by their position along the line through them, and those positions.
	* Empty if there are no triangles and fewer than two distinct positions. */
	std::vector<uint32_t> lineOrder;
	std::vector<float> linePositions;
	/** Point and unit direction of the line. */
	Blend2DPoint lineOrigin;
	Blend2DPoint lineDirection;
};

/** Triangulates the scaled positions of the animations of a Blend2D node. Positions equal to an earlier one get no
* triangles. */
Blend2DLayout BuildBlend2DLayout( std::vector<Blend2DPoint> points );

/** Returns the animations that contribute to the pose at a scaled position: the corners of the triangle containing it,
* weighted by its barycentric coordinates. Positions outside the triangles use the closest point of the triangles.
* Without triangles, the position is projected on the line of the animations and blended like a Blend1D node; with a
* single animation, it has full weight. */
BlendContributors FindBlend2DContributors( const Blend2DLayout& layout, Blend2DPoint point );

/** Settings of a Blend2D node checked by ValidateBlend2DSettings. */
struct Blend2DValues
{
	/** Positions of the animations, in any order. */
	std::vector<std::array<float, 2>> positions;
	float minX = 0.f;
	float maxX = 1.f;
	float minY = 0.f;
	float maxY = 1.f;
	float smoothingTimeX = 0.f;
	float smoothingTimeY = 0.f;
	bool extrapolateSpeed = false;
};

/** Adds the problems of the settings of a Blend2D node: errors for empty or invalid ranges, positions that are not
* finite or not unique and invalid smoothing times; warnings for a node without animations, positions on a line and,
* with speed extrapolation, positions outside the ranges. */
void ValidateBlend2DSettings( const Blend2DValues& values, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings );

/** Settings of a Blend1D node checked by ValidateBlend1DSettings. */
struct Blend1DValues
{
	/** Positions of the animations, in any order. */
	std::vector<float> positions;
	float minX = 0.f;
	float maxX = 1.f;
	float smoothingTime = 0.f;
	bool extrapolateSpeed = false;
};

/** Adds the problems of the settings of a Blend1D node: errors for an empty or invalid x range, positions that are not
* finite or not unique and an invalid smoothing time; warnings for a node without animations and, with speed
* extrapolation, positions outside the x range. */
void ValidateBlend1DSettings( const Blend1DValues& values, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings );

/** Adds the problems of the base pose of an animation of an AdditiveBlend1D or AdditiveBlend2D node: an error for a
* base time that is not finite and, for an AnimationFrame base pose of a loaded animation, a warning for a base time
* outside the animation. animation is nullptr if the animation is not set or not loaded. */
void ValidateAdditiveBase( can::AdditiveBasePose basePose, float baseTime, const cmf::Animation* animation, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings );
}
