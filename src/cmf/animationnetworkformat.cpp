// Copyright © 2026 CCP ehf.

#include "animationnetworkformat.h"

#include "validationutils.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <map>
#include <numeric>
#include <set>

namespace cmf::detail
{
namespace
{

constexpr uint32_t SECTION_ALIGNMENT = 8;

// Fixed input sockets of the node types, in socket index order (see the *_INPUT constants in the header)
constexpr std::array<SocketInfo, 1> OUTPUT_INPUTS = { { { "pose", can::SocketType::Pose, 0.f } } };
constexpr std::array<SocketInfo, 3> SAMPLE_INPUTS = { {
	{ "time", can::SocketType::Float, 0.f },
	{ "loop", can::SocketType::Float, 1.f, ValueKind::Boolean },
	{ "speed", can::SocketType::Float, 1.f },
} };
constexpr std::array<SocketInfo, 4> BLEND_INPUTS = { {
	{ "poseA", can::SocketType::Pose, 0.f },
	{ "poseB", can::SocketType::Pose, 0.f },
	{ "alpha", can::SocketType::Float, 0.f },
	{ "weights", can::SocketType::BoneWeights, 0.f },
} };
constexpr std::array<SocketInfo, 5> ADDITIVE_INPUTS = { {
	{ "pose", can::SocketType::Pose, 0.f },
	{ "base", can::SocketType::Pose, 0.f },
	{ "additive", can::SocketType::Pose, 0.f },
	{ "alpha", can::SocketType::Float, 1.f },
	{ "weights", can::SocketType::BoneWeights, 0.f },
} };
constexpr std::array<SocketInfo, 1> SWITCH_INPUTS = { { { "selector", can::SocketType::Float, 0.f, ValueKind::Integer } } };
constexpr std::array<SocketInfo, 3> BLEND_1D_INPUTS = { {
	{ "x", can::SocketType::Float, 0.f },
	{ "loop", can::SocketType::Float, 1.f, ValueKind::Boolean },
	{ "speed", can::SocketType::Float, 1.f },
} };
constexpr std::array<SocketInfo, 4> BLEND_2D_INPUTS = { {
	{ "x", can::SocketType::Float, 0.f },
	{ "y", can::SocketType::Float, 0.f },
	{ "loop", can::SocketType::Float, 1.f, ValueKind::Boolean },
	{ "speed", can::SocketType::Float, 1.f },
} };
constexpr std::array<SocketInfo, 6> ADDITIVE_BLEND_1D_INPUTS = { {
	{ "x", can::SocketType::Float, 0.f },
	{ "loop", can::SocketType::Float, 1.f, ValueKind::Boolean },
	{ "speed", can::SocketType::Float, 1.f },
	{ "pose", can::SocketType::Pose, 0.f },
	{ "alpha", can::SocketType::Float, 1.f },
	{ "weights", can::SocketType::BoneWeights, 0.f },
} };
constexpr std::array<SocketInfo, 7> ADDITIVE_BLEND_2D_INPUTS = { {
	{ "x", can::SocketType::Float, 0.f },
	{ "y", can::SocketType::Float, 0.f },
	{ "loop", can::SocketType::Float, 1.f, ValueKind::Boolean },
	{ "speed", can::SocketType::Float, 1.f },
	{ "pose", can::SocketType::Pose, 0.f },
	{ "alpha", can::SocketType::Float, 1.f },
	{ "weights", can::SocketType::BoneWeights, 0.f },
} };
constexpr std::array<SocketInfo, 1> RUNTIME_ANIMATION_INPUTS = { { { "pose", can::SocketType::Pose, 0.f } } };

/** Triangles of a Blend2D layout with a smaller area, in scaled units, come from positions on a line and are dropped. */
constexpr float MIN_TRIANGLE_AREA = 1e-6f;
/** Scaled positions closer than this are the same position. */
constexpr float SAME_POSITION_DISTANCE = 1e-6f;
/** Size of the triangle enclosing all positions while triangulating, relative to the size of the positions. */
constexpr float SUPER_TRIANGLE_SCALE = 20.f;
constexpr double HALF = 0.5;

static_assert( SAMPLE_INPUTS.size() == SAMPLE_SPEED_INPUT + 1 && BLEND_INPUTS.size() == BLEND_WEIGHTS_INPUT + 1 && ADDITIVE_INPUTS.size() == ADDITIVE_WEIGHTS_INPUT + 1 && BLEND_1D_INPUTS.size() == BLEND_1D_SPEED_INPUT + 1 && BLEND_2D_INPUTS.size() == BLEND_2D_SPEED_INPUT + 1, "Socket tables must match the socket index constants" );
static_assert( ADDITIVE_BLEND_1D_INPUTS.size() == ADDITIVE_BLEND_1D_WEIGHTS_INPUT + 1 && ADDITIVE_BLEND_1D_POSE_INPUT == BLEND_1D_SPEED_INPUT + 1 && ADDITIVE_BLEND_2D_INPUTS.size() == ADDITIVE_BLEND_2D_WEIGHTS_INPUT + 1 && ADDITIVE_BLEND_2D_POSE_INPUT == BLEND_2D_SPEED_INPUT + 1, "Additive blend spaces must start with the inputs of Blend1D and Blend2D nodes" );

template <size_t Count>
NodeTypeInfo MakeInfo( const char* name, SocketLayout layout, const std::array<SocketInfo, Count>& inputs, can::SocketType outputType, const char* outputName, bool hasData )
{
	return { name, layout, inputs.data(), static_cast<uint32_t>( Count ), true, outputType, outputName, hasData };
}

NodeTypeInfo MakeInfo( const char* name, SocketLayout layout, can::SocketType outputType, const char* outputName, bool hasData )
{
	return { name, layout, nullptr, 0, true, outputType, outputName, hasData };
}

const can::Header& GetHeader( const void* file )
{
	return *static_cast<const can::Header*>( file );
}

const can::InterfaceNode& GetInterfaceNode( const can::Graph& graph, uint32_t nodeIndex )
{
	return GetNodeData<can::InterfaceNode>( graph, graph.nodes[nodeIndex] );
}

// Checks that every node has a valid type and that nodes with type specific data reference their own table entry
std::string ValidateNodeData( const can::Graph& graph )
{
	std::vector<std::vector<bool>> used( can::NODE_TYPES.size() );
	for( uint32_t n = 0; n < graph.nodes.size(); ++n )
	{
		const auto& node = graph.nodes[n];
		const auto prefix = "Node " + std::to_string( n ) + ": ";
		if( !can::IsDefinedNodeType( node.type ) )
		{
			return prefix + "invalid type";
		}
		if( !HasNodeData( node.type ) )
		{
			if( node.dataIndex != can::NO_INDEX )
			{
				return prefix + "unexpected node data";
			}
			continue;
		}
		auto& typeUsed = used[static_cast<size_t>( node.type )];
		typeUsed.resize( GetNodeTableSize( graph, node.type ), false );
		if( node.dataIndex >= typeUsed.size() || typeUsed[node.dataIndex] )
		{
			return prefix + "invalid node data index";
		}
		typeUsed[node.dataIndex] = true;
	}
	for( const auto& interfaceNode : graph.interfaceNodes )
	{
		if( !IsValidSocketType( interfaceNode.type ) )
		{
			return "Invalid interface socket type";
		}
	}
	return {};
}

std::string ValidateHeader( const uint8_t* bytes, size_t size )
{
	if( reinterpret_cast<uintptr_t>( bytes ) % alignof( can::Header ) != 0 ) // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): alignment check needs the address as an integer
	{
		return "File data is not aligned";
	}
	if( size < sizeof( can::Header ) )
	{
		return "File is too small";
	}
	const auto& header = GetHeader( bytes );
	if( header.signature != can::FILE_SIGNATURE )
	{
		return "Invalid file signature";
	}
	if( header.version != can::FILE_VERSION )
	{
		return "Unsupported file version " + std::to_string( header.version );
	}
	if( header.headerSize < sizeof( can::Header ) || header.headerSize > size )
	{
		return "Invalid header size";
	}
	constexpr size_t crcEnd = offsetof( can::Header, crc32 ) + sizeof( can::Header::crc32 );
	if( ComputeCrc32( bytes + crcEnd, size - crcEnd ) != header.crc32 )
	{
		return "CRC mismatch";
	}
	auto error = AreSpanPointersValid( header, &header, header.headerSize );
	if( !error.empty() )
	{
		return "Invalid header: " + error;
	}
	const auto& sections = header.sections;
	if( sections.empty() || sections[0].type != can::SectionType::Network )
	{
		return "The first section must be the Network section";
	}
	if( sections.size() > 2 )
	{
		return "Too many sections";
	}
	if( sections.size() == 2 && sections[1].type != can::SectionType::Metadata )
	{
		return "Invalid section type";
	}
	if( sections.size() == 2 && sections[1].size < sizeof( cmf::Metadata ) )
	{
		return "Metadata section is too small";
	}
	size_t lastEnd = header.headerSize;
	for( const auto& section : sections )
	{
		if( section.offset % SECTION_ALIGNMENT != 0 || section.offset < lastEnd || static_cast<size_t>( section.offset ) + section.size > size )
		{
			return "Invalid section bounds";
		}
		lastEnd = static_cast<size_t>( section.offset ) + section.size;
	}
	return {};
}

// Checks the skeleton reference and the contents of the embedded skeleton and animations
std::string ValidateAssets( const can::NetworkData& data )
{
	if( data.skeletonAsset != can::NO_INDEX && data.skeletonAsset >= data.assets.size() )
	{
		return "Invalid skeleton asset index";
	}
	if( data.skeleton.size() > 1 )
	{
		return "More than one embedded skeleton";
	}
	if( data.skeletonAsset != can::NO_INDEX && !data.skeleton.empty() )
	{
		return "The skeleton is both external and embedded";
	}
	for( const auto& skeleton : data.skeleton )
	{
		auto error = ValidateSkeleton( skeleton );
		if( !error.empty() )
		{
			return "Invalid embedded skeleton: " + error;
		}
	}
	for( uint32_t i = 0; i < data.animations.size(); ++i )
	{
		auto error = ValidateAnimation( data.animations[i] );
		if( !error.empty() )
		{
			return "Invalid embedded animation " + std::to_string( i ) + ": " + error;
		}
	}
	return {};
}

// Calls visitor with the index of every graph contained in a graph: the graphs of its Subgraph nodes and states
template <typename Visitor>
void ForEachChildGraph( const can::Graph& graph, const Visitor& visitor )
{
	for( const auto& subgraph : graph.subgraphNodes )
	{
		visitor( subgraph.graphIndex );
	}
	for( const auto& stateMachine : graph.stateMachineNodes )
	{
		for( const auto& state : stateMachine.states )
		{
			visitor( state.graphIndex );
		}
	}
}

// Checks that every subgraph and state graph is referenced exactly once and is reachable from the root graph
std::string ValidateGraphTree( const can::NetworkData& data )
{
	if( data.graphs.empty() )
	{
		return "The network has no root graph";
	}
	std::vector<uint32_t> referenceCounts( data.graphs.size(), 0 );
	bool invalidIndex = false;
	for( const auto& graph : data.graphs )
	{
		ForEachChildGraph( graph, [&data, &referenceCounts, &invalidIndex]( uint32_t graphIndex ) {
			if( graphIndex == 0 || graphIndex >= data.graphs.size() )
			{
				invalidIndex = true;
				return;
			}
			++referenceCounts[graphIndex];
		} );
	}
	if( invalidIndex )
	{
		return "Subgraph node or state references an invalid graph";
	}
	if( std::any_of( referenceCounts.begin() + 1, referenceCounts.end(), []( uint32_t count ) { return count != 1; } ) )
	{
		return "Every subgraph must be referenced by exactly one Subgraph node or state";
	}
	std::vector<bool> visited( data.graphs.size(), false );
	std::vector<uint32_t> stack = { 0 };
	while( !stack.empty() )
	{
		const auto index = stack.back();
		stack.pop_back();
		visited[index] = true;
		ForEachChildGraph( data.graphs[index], [&visited, &stack]( uint32_t graphIndex ) {
			if( !visited[graphIndex] )
			{
				stack.push_back( graphIndex );
			}
		} );
	}
	if( std::find( visited.begin(), visited.end(), false ) != visited.end() )
	{
		return "Subgraphs form a cycle";
	}
	return {};
}

// Checks the interface nodes of a graph; root is true for the root graph and state graphs, which output one pose
std::string ValidateInterface( const can::Graph& graph, bool root )
{
	if( root && ( !graph.interfaceInputs.empty() || graph.interfaceOutputs.size() > 1 ) )
	{
		return "The root graph and state graphs must have no SubgraphInput nodes and at most one Output node";
	}
	for( const bool input : { true, false } )
	{
		const auto expectedType = input ? can::NodeType::SubgraphInput : can::NodeType::Output;
		const auto& sockets = input ? graph.interfaceInputs : graph.interfaceOutputs;
		std::set<uint32_t> listed;
		for( const auto index : sockets )
		{
			if( index >= graph.nodes.size() || graph.nodes[index].type != expectedType || !listed.insert( index ).second )
			{
				return "Invalid interface node list";
			}
		}
		const auto count = std::count_if( graph.nodes.begin(), graph.nodes.end(), [expectedType]( const can::Node& node ) { return node.type == expectedType; } );
		if( static_cast<size_t>( count ) != listed.size() )
		{
			return "Interface node list is incomplete";
		}
	}
	if( root && !graph.interfaceOutputs.empty() && GetInterfaceNode( graph, graph.interfaceOutputs[0] ).type != can::SocketType::Pose )
	{
		return "The Output node of the root graph and state graphs must be a Pose";
	}
	return {};
}

std::string ValidateStateMachine( const can::NetworkData& data, const can::StateMachineNode& stateMachine )
{
	const auto stateCount = stateMachine.states.size();
	if( stateCount > 0 && stateMachine.startState >= stateCount )
	{
		return "invalid start state";
	}
	for( const auto& transition : stateMachine.transitions )
	{
		if( transition.fromState >= stateCount || transition.toState >= stateCount )
		{
			return "transition references an invalid state";
		}
		if( !can::IsDefinedTransitionCondition( transition.condition ) )
		{
			return "invalid transition condition";
		}
		if( transition.condition == can::TransitionCondition::Signal && transition.signalIndex >= data.signals.size() )
		{
			return "transition references an invalid signal";
		}
		if( !( transition.duration >= 0.f ) )
		{
			return "invalid transition duration";
		}
	}
	return {};
}

std::string ValidateNetworkReference( const can::NetworkData& data, const can::NetworkReferenceNode& reference, size_t networkCount )
{
	if( reference.assetIndex != can::NO_INDEX && reference.assetIndex >= data.assets.size() )
	{
		return "invalid asset index";
	}
	if( reference.embeddedNetwork != can::NO_INDEX && reference.embeddedNetwork >= networkCount )
	{
		return "invalid embedded network index";
	}
	if( reference.assetIndex != can::NO_INDEX && reference.embeddedNetwork != can::NO_INDEX )
	{
		return "the network is both external and embedded";
	}
	std::set<std::string_view> names;
	for( const auto& input : reference.inputs )
	{
		const auto name = ToStdStringView( input.name );
		if( name.empty() || !names.insert( name ).second )
		{
			return "reference input names must be unique and not empty";
		}
	}
	return {};
}

// Checks the reference of an animation: an external asset, an embedded animation or neither
std::string ValidateAnimationReference( const can::NetworkData& data, uint32_t assetIndex, uint32_t embeddedAnimation )
{
	if( assetIndex != can::NO_INDEX && assetIndex >= data.assets.size() )
	{
		return "invalid asset index";
	}
	if( embeddedAnimation != can::NO_INDEX && embeddedAnimation >= data.animations.size() )
	{
		return "invalid embedded animation index";
	}
	if( assetIndex != can::NO_INDEX && embeddedAnimation != can::NO_INDEX )
	{
		return "the animation is both external and embedded";
	}
	return {};
}

// Checks the animation references of the entries of a blend space and the base poses of additive blend spaces
template <typename Entry>
std::string ValidateBlendEntries( const can::NetworkData& data, const Span<Entry>& entries )
{
	for( uint32_t i = 0; i < entries.size(); ++i )
	{
		const auto& entry = entries[i];
		auto error = ValidateAnimationReference( data, entry.assetIndex, entry.embeddedAnimation );
		if constexpr( std::is_same_v<Entry, can::AdditiveBlend1DEntry> || std::is_same_v<Entry, can::AdditiveBlend2DEntry> )
		{
			if( error.empty() && !can::IsDefinedAdditiveBasePose( entry.basePose ) )
			{
				error = "invalid base pose";
			}
		}
		if( !error.empty() )
		{
			return "animation " + std::to_string( i ) + ": " + error;
		}
	}
	return {};
}

// Checks the additive space of an AdditiveBlend1D or AdditiveBlend2D node; Blend1D and Blend2D nodes have none
template <typename Node>
bool HasValidAdditiveSpace( const Node& blend )
{
	if constexpr( std::is_same_v<Node, can::AdditiveBlend1DNode> || std::is_same_v<Node, can::AdditiveBlend2DNode> )
	{
		return can::IsDefinedAdditiveSpace( blend.additiveSpace );
	}
	else
	{
		return true;
	}
}

// Checks a Blend1D or AdditiveBlend1D node
template <typename Node>
std::string ValidateBlend1D( const can::NetworkData& data, const Node& blend )
{
	if( !can::IsDefinedBlendSmoothing( blend.smoothing ) )
	{
		return "invalid smoothing mode";
	}
	if( !HasValidAdditiveSpace( blend ) )
	{
		return "invalid additive space";
	}
	return ValidateBlendEntries( data, blend.entries );
}

// Checks a Blend2D or AdditiveBlend2D node
template <typename Node>
std::string ValidateBlend2D( const can::NetworkData& data, const Node& blend )
{
	if( !can::IsDefinedBlendSmoothing( blend.smoothingX ) || !can::IsDefinedBlendSmoothing( blend.smoothingY ) )
	{
		return "invalid smoothing mode";
	}
	if( !can::IsDefinedBlend2DMode( blend.mode ) )
	{
		return "invalid blend mode";
	}
	if( !HasValidAdditiveSpace( blend ) )
	{
		return "invalid additive space";
	}
	return ValidateBlendEntries( data, blend.entries );
}

// Checks the type specific data of a blend space node; other nodes have no problems here
std::string ValidateBlendSpace( const can::NetworkData& data, const can::Graph& graph, const can::Node& node )
{
	switch( node.type )
	{
	case can::NodeType::Blend1D:
		return ValidateBlend1D( data, GetNodeData<can::Blend1DNode>( graph, node ) );
	case can::NodeType::Blend2D:
		return ValidateBlend2D( data, GetNodeData<can::Blend2DNode>( graph, node ) );
	case can::NodeType::AdditiveBlend1D:
		return ValidateBlend1D( data, GetNodeData<can::AdditiveBlend1DNode>( graph, node ) );
	case can::NodeType::AdditiveBlend2D:
		return ValidateBlend2D( data, GetNodeData<can::AdditiveBlend2DNode>( graph, node ) );
	default:
		return {};
	}
}

// Marks the assets of the animations of blend space nodes as CMF files
template <typename Node>
void MarkBlendSpaceAssets( const Span<Node>& nodes, std::vector<bool>& cmf )
{
	for( const auto& blend : nodes )
	{
		for( const auto& entry : blend.entries )
		{
			if( entry.assetIndex != can::NO_INDEX )
			{
				cmf[entry.assetIndex] = true;
			}
		}
	}
}

std::string ValidateNode( const can::NetworkData& data, size_t networkCount, const can::Graph& graph, const can::Node& node )
{
	if( node.type == can::NodeType::Parameter && GetNodeData<can::ParameterNode>( graph, node ).parameterIndex >= data.parameters.size() )
	{
		return "invalid parameter index";
	}
	if( node.type == can::NodeType::AnimationSample )
	{
		const auto& sample = GetNodeData<can::AnimationSampleNode>( graph, node );
		auto error = ValidateAnimationReference( data, sample.assetIndex, sample.embeddedAnimation );
		if( !error.empty() )
		{
			return error;
		}
		if( !can::IsDefinedSyncRole( sample.syncRole ) )
		{
			return "invalid sync role";
		}
	}
	if( node.type == can::NodeType::StateMachine )
	{
		auto error = ValidateStateMachine( data, GetNodeData<can::StateMachineNode>( graph, node ) );
		if( !error.empty() )
		{
			return error;
		}
	}
	if( node.type == can::NodeType::NetworkReference )
	{
		auto error = ValidateNetworkReference( data, GetNodeData<can::NetworkReferenceNode>( graph, node ), networkCount );
		if( !error.empty() )
		{
			return error;
		}
	}
	if( node.type == can::NodeType::AdditiveBlend && !can::IsDefinedAdditiveSpace( GetNodeData<can::AdditiveBlendNode>( graph, node ).additiveSpace ) )
	{
		return "invalid additive space";
	}
	if( GetBlendSpaceDimensions( node.type ) != 0 )
	{
		auto error = ValidateBlendSpace( data, graph, node );
		if( !error.empty() )
		{
			return error;
		}
	}
	if( GetNodeTypeInfo( node.type ).layout == SocketLayout::Switch && GetShape( graph, node ).poseInputCount == 0 )
	{
		return "no pose inputs";
	}
	if( node.inputConstants.size() != GetInputCount( data, graph, node ) )
	{
		return "wrong number of input constants";
	}
	return {};
}

std::string ValidateEdges( const can::NetworkData& data, const can::Graph& graph )
{
	const auto nodeCount = static_cast<uint32_t>( graph.nodes.size() );
	std::set<std::pair<uint32_t, uint32_t>> connectedInputs;
	std::vector<uint32_t> incomingEdges( nodeCount, 0 );
	for( const auto& edge : graph.edges )
	{
		if( edge.from.node >= nodeCount || edge.to.node >= nodeCount )
		{
			return "Edge references an invalid node";
		}
		const auto& from = graph.nodes[edge.from.node];
		const auto& to = graph.nodes[edge.to.node];
		if( edge.from.socket >= GetOutputCount( data, graph, from ) || edge.to.socket >= GetInputCount( data, graph, to ) )
		{
			return "Edge references an invalid socket";
		}
		if( GetOutputType( data, graph, from, edge.from.socket ) != GetInputType( data, graph, to, edge.to.socket ) )
		{
			return "Edge connects sockets of different types";
		}
		if( !connectedInputs.insert( { edge.to.node, edge.to.socket } ).second )
		{
			return "Input has more than one incoming edge";
		}
		++incomingEdges[edge.to.node];
	}

	// Kahn's algorithm: all nodes can be sorted topologically if there are no cycles
	std::vector<uint32_t> ready;
	for( uint32_t i = 0; i < nodeCount; ++i )
	{
		if( incomingEdges[i] == 0 )
		{
			ready.push_back( i );
		}
	}
	uint32_t sortedCount = 0;
	while( !ready.empty() )
	{
		const auto node = ready.back();
		ready.pop_back();
		++sortedCount;
		for( const auto& edge : graph.edges )
		{
			if( edge.from.node == node && --incomingEdges[edge.to.node] == 0 )
			{
				ready.push_back( edge.to.node );
			}
		}
	}
	if( sortedCount != nodeCount )
	{
		return "Edges form a cycle";
	}
	return {};
}

std::string LocateError( uint32_t graph, const std::string& error )
{
	return "Graph " + std::to_string( graph ) + ": " + error;
}

std::string LocateError( uint32_t graph, uint32_t node, const std::string& error )
{
	return "Graph " + std::to_string( graph ) + " node " + std::to_string( node ) + ": " + error;
}

// Checks that no asset is referenced both as a CAN file (by NetworkReference nodes) and as a CMF file
std::string ValidateAssetKinds( const can::NetworkData& data )
{
	std::vector<bool> network( data.assets.size(), false );
	std::vector<bool> cmf( data.assets.size(), false );
	if( data.skeletonAsset != can::NO_INDEX )
	{
		cmf[data.skeletonAsset] = true;
	}
	for( const auto& graph : data.graphs )
	{
		for( const auto& sample : graph.animationSampleNodes )
		{
			if( sample.assetIndex != can::NO_INDEX )
			{
				cmf[sample.assetIndex] = true;
			}
		}
		MarkBlendSpaceAssets( graph.blend1DNodes, cmf );
		MarkBlendSpaceAssets( graph.blend2DNodes, cmf );
		MarkBlendSpaceAssets( graph.additiveBlend1DNodes, cmf );
		MarkBlendSpaceAssets( graph.additiveBlend2DNodes, cmf );
		for( const auto& reference : graph.networkReferenceNodes )
		{
			if( reference.assetIndex != can::NO_INDEX )
			{
				network[reference.assetIndex] = true;
			}
		}
	}
	for( size_t i = 0; i < data.assets.size(); ++i )
	{
		if( network[i] && cmf[i] )
		{
			return "Asset " + std::to_string( i ) + " is referenced both as a network and as a CMF file";
		}
	}
	return {};
}

// Validates one network of a file; networkCount is the number of networks in the file
std::string ValidateSignals( const can::NetworkData& data )
{
	std::set<std::string_view> names;
	for( const auto& signal : data.signals )
	{
		const auto name = ToStdStringView( signal.name );
		if( name.empty() || !names.insert( name ).second )
		{
			return "signal names must be unique and not empty";
		}
		if( signal.argumentNames.size() > can::MAX_SIGNAL_ARGUMENTS )
		{
			return "signal '" + std::string( name ) + "' has too many arguments";
		}
		std::set<std::string_view> argumentNames;
		for( const auto& argument : signal.argumentNames )
		{
			if( argument.empty() || !argumentNames.insert( ToStdStringView( argument ) ).second )
			{
				return "signal '" + std::string( name ) + "': argument names must be unique and not empty";
			}
		}
		for( const auto& action : signal.actions )
		{
			if( !can::IsDefinedSignalActionType( action.type ) )
			{
				return "signal '" + std::string( name ) + "': invalid action type";
			}
			if( action.parameterIndex >= data.parameters.size() )
			{
				return "signal '" + std::string( name ) + "': invalid parameter index";
			}
		}
	}
	return {};
}

namespace
{

// Validates what the network declares besides its graphs: assets and signals
std::string ValidateDeclarations( const can::NetworkData& data )
{
	auto error = ValidateAssets( data );
	return error.empty() ? ValidateSignals( data ) : error;
}

}

std::string ValidateNetworkData( const can::NetworkData& data, size_t networkCount )
{
	auto error = ValidateDeclarations( data );
	for( uint32_t i = 0; i < data.graphs.size() && error.empty(); ++i )
	{
		error = ValidateNodeData( data.graphs[i] );
		if( !error.empty() )
		{
			error = LocateError( i, error );
		}
	}
	if( error.empty() )
	{
		error = ValidateGraphTree( data );
	}
	std::vector<bool> stateGraphs( data.graphs.size(), false );
	stateGraphs[0] = true;
	for( uint32_t i = 0; i < data.graphs.size() && error.empty(); ++i )
	{
		for( const auto& stateMachine : data.graphs[i].stateMachineNodes )
		{
			for( const auto& state : stateMachine.states )
			{
				stateGraphs[state.graphIndex] = true;
			}
		}
	}
	for( uint32_t i = 0; i < data.graphs.size() && error.empty(); ++i )
	{
		error = ValidateInterface( data.graphs[i], stateGraphs[i] );
	}
	for( uint32_t i = 0; i < data.graphs.size() && error.empty(); ++i )
	{
		const auto& graph = data.graphs[i];
		for( uint32_t n = 0; n < graph.nodes.size() && error.empty(); ++n )
		{
			error = ValidateNode( data, networkCount, graph, graph.nodes[n] );
			if( !error.empty() )
			{
				error = LocateError( i, n, error );
			}
		}
		if( error.empty() )
		{
			error = ValidateEdges( data, graph );
		}
	}
	if( error.empty() )
	{
		error = ValidateAssetKinds( data );
	}
	return error;
}

// Checks that references between the networks of a file don't form a cycle. The networks must be valid.
std::string ValidateEmbeddedReferences( const can::Networks& networks )
{
	const auto count = networks.networks.size();
	std::vector<std::vector<uint32_t>> targets( count );
	for( size_t i = 0; i < count; ++i )
	{
		for( const auto& graph : networks.networks[i].graphs )
		{
			for( const auto& reference : graph.networkReferenceNodes )
			{
				if( reference.embeddedNetwork != can::NO_INDEX )
				{
					targets[i].push_back( reference.embeddedNetwork );
				}
			}
		}
	}
	// Depth-first search; a network reached again while it is on the stack closes a cycle
	enum class Mark : uint8_t
	{
		New,
		Active,
		Done,
	};
	std::vector<Mark> marks( count, Mark::New );
	for( uint32_t start = 0; start < count; ++start )
	{
		if( marks[start] != Mark::New )
		{
			continue;
		}
		std::vector<std::pair<uint32_t, size_t>> stack = { { start, 0 } };
		marks[start] = Mark::Active;
		while( !stack.empty() )
		{
			auto& [network, next] = stack.back();
			if( next == targets[network].size() )
			{
				marks[network] = Mark::Done;
				stack.pop_back();
				continue;
			}
			const auto target = targets[network][next++];
			if( marks[target] == Mark::Active )
			{
				return "Network references form a cycle";
			}
			if( marks[target] == Mark::New )
			{
				marks[target] = Mark::Active;
				stack.emplace_back( target, 0 );
			}
		}
	}
	return {};
}

// Validates every network of a file whose span pointers are valid; returns an error message or an empty string
std::string ValidateNetworks( const can::Networks& networks )
{
	if( networks.networks.empty() )
	{
		return "The file has no network";
	}
	for( uint32_t i = 0; i < networks.networks.size(); ++i )
	{
		const auto& network = networks.networks[i];
		auto error = ValidateNetworkData( network, networks.networks.size() );
		if( error.empty() && i > 0 && !network.skeleton.empty() )
		{
			error = "Embedded networks must not embed a skeleton";
		}
		if( !error.empty() )
		{
			return i > 0 ? "Embedded network " + std::to_string( i ) + ": " + error : error;
		}
	}
	return ValidateEmbeddedReferences( networks );
}

// Validates the network section of a file with a valid header; returns an error message or an empty string
std::string ValidateNetworkSection( const uint8_t* bytes )
{
	const auto& section = GetHeader( bytes ).sections[0];
	if( section.size < sizeof( can::Networks ) )
	{
		return "Network section is too small";
	}
	const auto& networks = GetNetworks( bytes );
	const auto error = AreSpanPointersValid( networks, &networks, section.size );
	if( !error.empty() )
	{
		return "Invalid network data: " + error;
	}
	return ValidateNetworks( networks );
}
}

NodeTypeInfo GetNodeTypeInfo( can::NodeType type )
{
	// Every node type needs a case; there is deliberately no default case
	switch( type )
	{
	case can::NodeType::Output: {
		auto info = MakeInfo( "Output", SocketLayout::Interface, OUTPUT_INPUTS, can::SocketType::Pose, "", true );
		info.hasOutput = false;
		return info;
	}
	case can::NodeType::SubgraphInput:
		return MakeInfo( "SubgraphInput", SocketLayout::Interface, can::SocketType::Pose, "", true );
	case can::NodeType::Parameter:
		return MakeInfo( "Parameter", SocketLayout::Fixed, can::SocketType::Float, "value", true );
	case can::NodeType::AnimationSample:
		return MakeInfo( "AnimationSample", SocketLayout::Fixed, SAMPLE_INPUTS, can::SocketType::Pose, "pose", true );
	case can::NodeType::RestPose:
		return MakeInfo( "RestPose", SocketLayout::Fixed, can::SocketType::Pose, "pose", false );
	case can::NodeType::Blend:
		return MakeInfo( "Blend", SocketLayout::Fixed, BLEND_INPUTS, can::SocketType::Pose, "pose", false );
	case can::NodeType::Switch:
		return MakeInfo( "Switch", SocketLayout::Switch, SWITCH_INPUTS, can::SocketType::Pose, "pose", true );
	case can::NodeType::RandomSwitch:
		return MakeInfo( "RandomSwitch", SocketLayout::Switch, can::SocketType::Pose, "pose", true );
	case can::NodeType::AdditiveBlend:
		return MakeInfo( "AdditiveBlend", SocketLayout::Fixed, ADDITIVE_INPUTS, can::SocketType::Pose, "pose", true );
	case can::NodeType::NamedBoneWeights:
		return MakeInfo( "NamedBoneWeights", SocketLayout::Fixed, can::SocketType::BoneWeights, "weights", true );
	case can::NodeType::BoneWeights:
		return MakeInfo( "BoneWeights", SocketLayout::Fixed, can::SocketType::BoneWeights, "weights", true );
	case can::NodeType::Subgraph:
		return MakeInfo( "Subgraph", SocketLayout::Subgraph, can::SocketType::Pose, "", true );
	case can::NodeType::Expression:
		return MakeInfo( "Expression", SocketLayout::Expression, can::SocketType::Float, "value", true );
	case can::NodeType::StateMachine:
		return MakeInfo( "StateMachine", SocketLayout::Fixed, can::SocketType::Pose, "pose", true );
	case can::NodeType::NetworkReference:
		return MakeInfo( "NetworkReference", SocketLayout::NetworkReference, can::SocketType::Pose, "pose", true );
	case can::NodeType::Blend1D:
		return MakeInfo( "Blend1D", SocketLayout::Fixed, BLEND_1D_INPUTS, can::SocketType::Pose, "pose", true );
	case can::NodeType::Blend2D:
		return MakeInfo( "Blend2D", SocketLayout::Fixed, BLEND_2D_INPUTS, can::SocketType::Pose, "pose", true );
	case can::NodeType::AdditiveBlend1D:
		return MakeInfo( "AdditiveBlend1D", SocketLayout::Fixed, ADDITIVE_BLEND_1D_INPUTS, can::SocketType::Pose, "pose", true );
	case can::NodeType::AdditiveBlend2D:
		return MakeInfo( "AdditiveBlend2D", SocketLayout::Fixed, ADDITIVE_BLEND_2D_INPUTS, can::SocketType::Pose, "pose", true );
	case can::NodeType::RuntimeAnimation:
		return MakeInfo( "RuntimeAnimation", SocketLayout::Fixed, RUNTIME_ANIMATION_INPUTS, can::SocketType::Pose, "pose", true );
	}
	return MakeInfo( "Unknown", SocketLayout::Fixed, can::SocketType::Pose, "", false );
}

const char* GetNodeTypeName( can::NodeType type )
{
	return GetNodeTypeInfo( type ).name;
}

bool IsValidSocketType( can::SocketType type )
{
	return static_cast<uint8_t>( type ) <= static_cast<uint8_t>( can::SocketType::Float );
}

uint32_t GetFirstSwitchPoseInput( can::NodeType type )
{
	return GetNodeTypeInfo( type ).inputCount;
}

uint32_t GetInputCount( const NodeShape& shape )
{
	const auto info = GetNodeTypeInfo( shape.type );
	switch( info.layout )
	{
	case SocketLayout::Fixed:
	case SocketLayout::Interface:
		return info.inputCount;
	case SocketLayout::Switch:
		return info.inputCount + shape.poseInputCount;
	case SocketLayout::Expression:
		return shape.expressionInputCount;
	case SocketLayout::NetworkReference:
		return shape.referenceInputCount;
	case SocketLayout::Subgraph:
		return 0;
	}
	return 0;
}

uint32_t GetOutputCount( can::NodeType type )
{
	return GetNodeTypeInfo( type ).hasOutput ? 1 : 0;
}

can::SocketType GetInputType( const NodeShape& shape, uint32_t socket )
{
	const auto info = GetNodeTypeInfo( shape.type );
	switch( info.layout )
	{
	case SocketLayout::Fixed:
		return socket < info.inputCount ? info.inputs[socket].type : can::SocketType::Float;
	case SocketLayout::Interface:
		return shape.interfaceType;
	case SocketLayout::Switch:
		return socket < info.inputCount ? info.inputs[socket].type : can::SocketType::Pose;
	case SocketLayout::Expression:
	case SocketLayout::NetworkReference:
	case SocketLayout::Subgraph:
		return can::SocketType::Float;
	}
	return can::SocketType::Float;
}

can::SocketType GetOutputType( const NodeShape& shape )
{
	const auto info = GetNodeTypeInfo( shape.type );
	return info.layout == SocketLayout::Interface ? shape.interfaceType : info.outputType;
}

std::string GetInputName( const NodeShape& shape, uint32_t socket )
{
	const auto info = GetNodeTypeInfo( shape.type );
	switch( info.layout )
	{
	case SocketLayout::Fixed:
	case SocketLayout::Interface:
		return socket < info.inputCount ? info.inputs[socket].name : std::string();
	case SocketLayout::Switch:
		return socket < info.inputCount ? info.inputs[socket].name : "pose" + std::to_string( socket - info.inputCount );
	case SocketLayout::Expression:
	case SocketLayout::NetworkReference:
	case SocketLayout::Subgraph:
		return {};
	}
	return {};
}

std::string GetOutputName( can::NodeType type )
{
	return GetNodeTypeInfo( type ).outputName;
}

float GetDefaultInputConstant( can::NodeType type, uint32_t socket )
{
	const auto info = GetNodeTypeInfo( type );
	const bool listed = info.layout != SocketLayout::Interface && socket < info.inputCount;
	return listed ? info.inputs[socket].defaultValue : 0.f;
}

ValueKind GetInputValueKind( const NodeShape& shape, uint32_t socket )
{
	const auto info = GetNodeTypeInfo( shape.type );
	const bool listed = ( info.layout == SocketLayout::Fixed || info.layout == SocketLayout::Switch ) && socket < info.inputCount;
	return listed ? info.inputs[socket].valueKind : ValueKind::Number;
}

bool HasNodeData( can::NodeType type )
{
	return GetNodeTypeInfo( type ).hasData;
}

void ValidateSyncGroups( const std::vector<SyncGroupMember>& members, std::vector<std::string>& warnings )
{
	struct GroupInfo
	{
		size_t memberCount = 0;
		bool hasPotentialLeader = false;
	};
	std::map<std::string, GroupInfo> groups;
	for( const auto& member : members )
	{
		if( member.role == can::SyncRole::Follower && member.timeConnected )
		{
			warnings.push_back( member.prefix + "the time input is connected, so the Follower never follows sync group '" + member.group + "'" );
		}
		auto& group = groups[member.group];
		++group.memberCount;
		group.hasPotentialLeader = group.hasPotentialLeader || member.role != can::SyncRole::Follower;
	}
	for( const auto& [name, group] : groups )
	{
		if( group.memberCount == 1 )
		{
			warnings.push_back( "Sync group '" + name + "' has a single animation" );
		}
		else if( !group.hasPotentialLeader )
		{
			warnings.push_back( "Sync group '" + name + "' has only Followers; an active Follower leads it" );
		}
	}
}

size_t GetNodeTableSize( const can::Graph& graph, can::NodeType type )
{
	// Every node type needs a case; there is deliberately no default case
	switch( type )
	{
	case can::NodeType::Output:
	case can::NodeType::SubgraphInput:
		return graph.interfaceNodes.size();
	case can::NodeType::Parameter:
		return graph.parameterNodes.size();
	case can::NodeType::AnimationSample:
		return graph.animationSampleNodes.size();
	case can::NodeType::Switch:
		return graph.switchNodes.size();
	case can::NodeType::RandomSwitch:
		return graph.randomSwitchNodes.size();
	case can::NodeType::AdditiveBlend:
		return graph.additiveBlendNodes.size();
	case can::NodeType::NamedBoneWeights:
		return graph.namedBoneWeightsNodes.size();
	case can::NodeType::BoneWeights:
		return graph.boneWeightsNodes.size();
	case can::NodeType::Subgraph:
		return graph.subgraphNodes.size();
	case can::NodeType::Expression:
		return graph.expressionNodes.size();
	case can::NodeType::StateMachine:
		return graph.stateMachineNodes.size();
	case can::NodeType::NetworkReference:
		return graph.networkReferenceNodes.size();
	case can::NodeType::Blend1D:
		return graph.blend1DNodes.size();
	case can::NodeType::Blend2D:
		return graph.blend2DNodes.size();
	case can::NodeType::AdditiveBlend1D:
		return graph.additiveBlend1DNodes.size();
	case can::NodeType::AdditiveBlend2D:
		return graph.additiveBlend2DNodes.size();
	case can::NodeType::RuntimeAnimation:
		return graph.runtimeAnimationNodes.size();
	case can::NodeType::RestPose:
	case can::NodeType::Blend:
		return 0;
	}
	return 0;
}

NodeShape GetShape( const can::Graph& graph, const can::Node& node )
{
	NodeShape shape;
	shape.type = node.type;
	switch( GetNodeTypeInfo( node.type ).layout )
	{
	case SocketLayout::Interface:
		shape.interfaceType = GetNodeData<can::InterfaceNode>( graph, node ).type;
		break;
	case SocketLayout::Switch:
		shape.poseInputCount = node.type == can::NodeType::Switch ? GetNodeData<can::SwitchNode>( graph, node ).poseInputCount : GetNodeData<can::RandomSwitchNode>( graph, node ).poseInputCount;
		break;
	case SocketLayout::Expression:
		shape.expressionInputCount = static_cast<uint32_t>( GetNodeData<can::ExpressionNode>( graph, node ).inputNames.size() );
		break;
	case SocketLayout::NetworkReference:
		shape.referenceInputCount = static_cast<uint32_t>( GetNodeData<can::NetworkReferenceNode>( graph, node ).inputs.size() );
		break;
	case SocketLayout::Fixed:
	case SocketLayout::Subgraph:
		break;
	}
	return shape;
}

const can::Graph& GetSubgraph( const can::NetworkData& data, const can::Graph& graph, const can::Node& node )
{
	return data.graphs[GetNodeData<can::SubgraphNode>( graph, node ).graphIndex];
}

const can::Graph& GetStateGraph( const can::NetworkData& data, const can::Graph& graph, const can::Node& node, uint32_t state )
{
	return data.graphs[GetNodeData<can::StateMachineNode>( graph, node ).states[state].graphIndex];
}

uint32_t GetInputCount( const can::NetworkData& data, const can::Graph& graph, const can::Node& node )
{
	if( node.type == can::NodeType::Subgraph )
	{
		return static_cast<uint32_t>( GetSubgraph( data, graph, node ).interfaceInputs.size() );
	}
	return GetInputCount( GetShape( graph, node ) );
}

uint32_t GetOutputCount( const can::NetworkData& data, const can::Graph& graph, const can::Node& node )
{
	if( node.type == can::NodeType::Subgraph )
	{
		return static_cast<uint32_t>( GetSubgraph( data, graph, node ).interfaceOutputs.size() );
	}
	return GetOutputCount( node.type );
}

can::SocketType GetInputType( const can::NetworkData& data, const can::Graph& graph, const can::Node& node, uint32_t socket )
{
	if( node.type == can::NodeType::Subgraph )
	{
		const auto& subgraph = GetSubgraph( data, graph, node );
		return GetInterfaceNode( subgraph, subgraph.interfaceInputs[socket] ).type;
	}
	return GetInputType( GetShape( graph, node ), socket );
}

can::SocketType GetOutputType( const can::NetworkData& data, const can::Graph& graph, const can::Node& node, uint32_t socket )
{
	if( node.type == can::NodeType::Subgraph )
	{
		const auto& subgraph = GetSubgraph( data, graph, node );
		return GetInterfaceNode( subgraph, subgraph.interfaceOutputs[socket] ).type;
	}
	return GetOutputType( GetShape( graph, node ) );
}

namespace
{
// Returns the name of the x or y input of a blend space node
template <typename Node>
std::string GetBlendSpaceInputName( const Node& data, uint32_t socket )
{
	if constexpr( std::is_same_v<Node, can::Blend1DNode> || std::is_same_v<Node, can::AdditiveBlend1DNode> )
	{
		return data.inputName.empty() ? BLEND_1D_DEFAULT_INPUT_NAME : ToStdString( data.inputName );
	}
	else
	{
		const auto& name = socket == BLEND_2D_X_INPUT ? data.inputNameX : data.inputNameY;
		if( name.empty() )
		{
			return socket == BLEND_2D_X_INPUT ? BLEND_1D_DEFAULT_INPUT_NAME : BLEND_2D_DEFAULT_Y_INPUT_NAME;
		}
		return ToStdString( name );
	}
}

std::string GetBlendSpaceInputName( const can::Graph& graph, const can::Node& node, uint32_t socket )
{
	switch( node.type )
	{
	case can::NodeType::Blend1D:
		return GetBlendSpaceInputName( GetNodeData<can::Blend1DNode>( graph, node ), socket );
	case can::NodeType::Blend2D:
		return GetBlendSpaceInputName( GetNodeData<can::Blend2DNode>( graph, node ), socket );
	case can::NodeType::AdditiveBlend1D:
		return GetBlendSpaceInputName( GetNodeData<can::AdditiveBlend1DNode>( graph, node ), socket );
	case can::NodeType::AdditiveBlend2D:
		return GetBlendSpaceInputName( GetNodeData<can::AdditiveBlend2DNode>( graph, node ), socket );
	default:
		return {};
	}
}
}

std::string GetInputName( const can::NetworkData& data, const can::Graph& graph, const can::Node& node, uint32_t socket )
{
	switch( GetNodeTypeInfo( node.type ).layout )
	{
	case SocketLayout::Subgraph: {
		const auto& subgraph = GetSubgraph( data, graph, node );
		return ToStdString( GetInterfaceNode( subgraph, subgraph.interfaceInputs[socket] ).name );
	}
	case SocketLayout::Expression:
		return ToStdString( GetNodeData<can::ExpressionNode>( graph, node ).inputNames[socket] );
	case SocketLayout::NetworkReference:
		return ToStdString( GetNodeData<can::NetworkReferenceNode>( graph, node ).inputs[socket].name );
	case SocketLayout::Interface: {
		const auto& name = GetNodeData<can::InterfaceNode>( graph, node ).name;
		return name.empty() ? GetInputName( GetShape( graph, node ), socket ) : ToStdString( name );
	}
	case SocketLayout::Fixed:
		if( socket < GetBlendSpaceDimensions( node.type ) )
		{
			return GetBlendSpaceInputName( graph, node, socket );
		}
		return GetInputName( GetShape( graph, node ), socket );
	case SocketLayout::Switch:
		return GetInputName( GetShape( graph, node ), socket );
	}
	return {};
}

ValidationResult ValidateCanFile( const void* data, size_t size )
{
	const auto* bytes = static_cast<const uint8_t*>( data );
	auto error = ValidateHeader( bytes, size );
	if( error.empty() )
	{
		error = ValidateNetworkSection( bytes );
	}
	if( error.empty() )
	{
		const auto* metadata = GetMetadata( bytes );
		if( metadata != nullptr )
		{
			error = ValidateMetadata( *metadata, GetHeader( bytes ).sections[1].size );
			if( !error.empty() )
			{
				error = "Invalid metadata: " + error;
			}
		}
	}
	return { error.empty(), error };
}

const can::Networks& GetNetworks( const void* file )
{
	const auto* bytes = static_cast<const uint8_t*>( file );
	return *reinterpret_cast<const can::Networks*>( bytes + GetHeader( file ).sections[0].offset ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): the section holds a Networks structure
}

const can::NetworkData& GetNetworkData( const void* file )
{
	return GetNetworks( file ).networks[0];
}

const cmf::Metadata* GetMetadata( const void* file )
{
	const auto& sections = GetHeader( file ).sections;
	if( sections.size() < 2 )
	{
		return nullptr;
	}
	const auto* bytes = static_cast<const uint8_t*>( file );
	return reinterpret_cast<const cmf::Metadata*>( bytes + sections[1].offset ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): the section holds a Metadata structure
}

const cmf::Skeleton* FindSkeleton( const cmf::Data& data, std::string_view name )
{
	const auto* it = std::find_if( data.skeletons.begin(), data.skeletons.end(), [name]( const cmf::Skeleton& skeleton ) { return name.empty() || ToStdStringView( skeleton.name ) == name; } );
	return it == data.skeletons.end() ? nullptr : &*it;
}

const cmf::Animation* FindAnimation( const cmf::Data& data, std::string_view name )
{
	const auto* it = std::find_if( data.animations.begin(), data.animations.end(), [name]( const cmf::Animation& animation ) { return name.empty() || ToStdStringView( animation.name ) == name; } );
	return it == data.animations.end() ? nullptr : &*it;
}

bool IsCamPath( std::string_view path )
{
	constexpr std::string_view extension = ".cam";
	if( path.size() < extension.size() )
	{
		return false;
	}
	const auto suffix = path.substr( path.size() - extension.size() );
	return std::equal( suffix.begin(), suffix.end(), extension.begin(), []( char a, char b ) { return std::tolower( static_cast<unsigned char>( a ) ) == b; } );
}

uint32_t FindBone( const cmf::Skeleton& skeleton, std::string_view name )
{
	const auto* it = std::find_if( skeleton.bones.begin(), skeleton.bones.end(), [name]( const cmf::String& bone ) { return ToStdStringView( bone ) == name; } );
	return it == skeleton.bones.end() ? can::NO_INDEX : static_cast<uint32_t>( it - skeleton.bones.begin() );
}

const cmf::BoneMask* FindBoneMask( const cmf::Skeleton& skeleton, std::string_view name )
{
	const auto* it = std::find_if( skeleton.boneMasks.begin(), skeleton.boneMasks.end(), [name]( const cmf::BoneMask& mask ) { return ToStdStringView( mask.name ) == name; } );
	return it == skeleton.boneMasks.end() ? nullptr : &*it;
}

float GetBlend1DSpeedScale( float x, float minX, float maxX )
{
	// A bound of 0 disables the extrapolation on its side; the comparisons are false for NaN, which keeps the speed
	float scale = 1.f;
	if( x > maxX && maxX != 0.f )
	{
		scale = x / maxX;
	}
	else if( x < minX && minX != 0.f )
	{
		scale = x / minX;
	}
	return scale > 0.f ? scale : 0.f;
}

namespace
{
bool IsValidSmoothingTime( float time )
{
	return std::isfinite( time ) && time >= 0.f;
}
}

void ValidateBlend1DSettings( const Blend1DValues& values, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings )
{
	if( !std::isfinite( values.minX ) || !std::isfinite( values.maxX ) || !( values.minX < values.maxX ) )
	{
		errors.push_back( prefix + "the minimum x must be less than the maximum x" );
	}
	if( !IsValidSmoothingTime( values.smoothingTime ) )
	{
		errors.push_back( prefix + "the smoothing time must not be negative" );
	}
	if( values.positions.empty() )
	{
		warnings.push_back( prefix + "no animations are set" );
		return;
	}
	auto sorted = values.positions;
	if( std::any_of( sorted.begin(), sorted.end(), []( float x ) { return !std::isfinite( x ); } ) )
	{
		errors.push_back( prefix + "animation positions must be finite" );
		return;
	}
	std::sort( sorted.begin(), sorted.end() );
	const auto duplicate = std::adjacent_find( sorted.begin(), sorted.end() );
	if( duplicate != sorted.end() )
	{
		errors.push_back( prefix + "several animations are at x = " + std::to_string( *duplicate ) );
	}
	if( values.extrapolateSpeed && ( sorted.front() < values.minX || sorted.back() > values.maxX ) )
	{
		warnings.push_back( prefix + "animations outside the x range play at an extrapolated speed" );
	}
}

void ValidateAdditiveBase( can::AdditiveBasePose basePose, float baseTime, const cmf::Animation* animation, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings )
{
	if( !std::isfinite( baseTime ) )
	{
		errors.push_back( prefix + "the base time must be finite" );
		return;
	}
	if( basePose == can::AdditiveBasePose::AnimationFrame && animation != nullptr && ( baseTime < 0.f || baseTime > animation->duration ) )
	{
		warnings.push_back( prefix + "the base time " + std::to_string( baseTime ) + " is outside the animation; the base pose uses its closest frame" );
	}
}

namespace
{

float Dot( Blend2DPoint a, Blend2DPoint b )
{
	return a.x * b.x + a.y * b.y;
}

Blend2DPoint Subtract( Blend2DPoint a, Blend2DPoint b )
{
	return { a.x - b.x, a.y - b.y };
}

// Twice the signed area of the triangle o, a, b: positive when it is counterclockwise
float Cross( Blend2DPoint o, Blend2DPoint a, Blend2DPoint b )
{
	return ( a.x - o.x ) * ( b.y - o.y ) - ( a.y - o.y ) * ( b.x - o.x );
}

/** A triangle of the Bowyer-Watson triangulation with its circumcircle. */
struct DelaunayTriangle
{
	std::array<uint32_t, 3> corners = {};
	double centerX = 0.0;
	double centerY = 0.0;
	/** Squared radius; infinite for degenerate triangles, which any new point replaces. */
	double radius2 = 0.0;
};

DelaunayTriangle MakeTriangle( const std::vector<Blend2DPoint>& points, uint32_t a, uint32_t b, uint32_t c )
{
	if( Cross( points[a], points[b], points[c] ) < 0.f )
	{
		std::swap( b, c );
	}
	DelaunayTriangle triangle;
	triangle.corners = { a, b, c };
	const double ax = points[a].x;
	const double ay = points[a].y;
	const double bx = points[b].x;
	const double by = points[b].y;
	const double cx = points[c].x;
	const double cy = points[c].y;
	const double d = 2.0 * ( ax * ( by - cy ) + bx * ( cy - ay ) + cx * ( ay - by ) );
	if( d == 0.0 )
	{
		triangle.radius2 = std::numeric_limits<double>::infinity();
		return triangle;
	}
	const double a2 = ax * ax + ay * ay;
	const double b2 = bx * bx + by * by;
	const double c2 = cx * cx + cy * cy;
	triangle.centerX = ( a2 * ( by - cy ) + b2 * ( cy - ay ) + c2 * ( ay - by ) ) / d;
	triangle.centerY = ( a2 * ( cx - bx ) + b2 * ( ax - cx ) + c2 * ( bx - ax ) ) / d;
	triangle.radius2 = ( ax - triangle.centerX ) * ( ax - triangle.centerX ) + ( ay - triangle.centerY ) * ( ay - triangle.centerY );
	return triangle;
}

// Bowyer-Watson: inserts the points one by one into a triangulation of a triangle enclosing all of them, replacing the
// triangles whose circumcircle contains the new point
void Triangulate( Blend2DLayout& layout, const std::vector<uint32_t>& unique )
{
	auto points = layout.points;
	const auto count = static_cast<uint32_t>( points.size() );
	float minX = std::numeric_limits<float>::max();
	float minY = minX;
	float maxX = -minX;
	float maxY = -minX;
	for( const auto index : unique )
	{
		minX = std::min( minX, points[index].x );
		maxX = std::max( maxX, points[index].x );
		minY = std::min( minY, points[index].y );
		maxY = std::max( maxY, points[index].y );
	}
	const float size = std::max( { maxX - minX, maxY - minY, 1.f } ) * SUPER_TRIANGLE_SCALE;
	const float centerX = ( minX + maxX ) * static_cast<float>( HALF );
	const float centerY = ( minY + maxY ) * static_cast<float>( HALF );
	points.push_back( { centerX - size, centerY - size } );
	points.push_back( { centerX + size, centerY - size } );
	points.push_back( { centerX, centerY + size } );

	std::vector<DelaunayTriangle> triangles = { MakeTriangle( points, count, count + 1, count + 2 ) };
	std::vector<std::pair<uint32_t, uint32_t>> edges;
	for( const auto index : unique )
	{
		const double px = points[index].x;
		const double py = points[index].y;
		edges.clear();
		const auto contains = [px, py]( const DelaunayTriangle& triangle ) {
			const double dx = px - triangle.centerX;
			const double dy = py - triangle.centerY;
			return dx * dx + dy * dy <= triangle.radius2;
		};
		for( const auto& triangle : triangles )
		{
			if( contains( triangle ) )
			{
				const auto& [a, b, c] = triangle.corners;
				edges.emplace_back( a, b );
				edges.emplace_back( b, c );
				edges.emplace_back( c, a );
			}
		}
		triangles.erase( std::remove_if( triangles.begin(), triangles.end(), contains ), triangles.end() );
		// The edges of the hole are the edges of exactly one removed triangle
		for( const auto& [from, to] : edges )
		{
			const auto shared = std::count_if( edges.begin(), edges.end(), [from = from, to = to]( const std::pair<uint32_t, uint32_t>& edge ) { return ( edge.first == from && edge.second == to ) || ( edge.first == to && edge.second == from ); } );
			if( shared == 1 )
			{
				triangles.push_back( MakeTriangle( points, from, to, index ) );
			}
		}
	}
	for( const auto& triangle : triangles )
	{
		const auto& [a, b, c] = triangle.corners;
		if( a < count && b < count && c < count && Cross( points[a], points[b], points[c] ) * static_cast<float>( HALF ) >= MIN_TRIANGLE_AREA )
		{
			layout.triangles.push_back( triangle.corners );
		}
	}
	std::sort( layout.triangles.begin(), layout.triangles.end() );
}

// Orders the points along the line through the two that are farthest apart
void BuildLine( Blend2DLayout& layout, const std::vector<uint32_t>& unique )
{
	const auto& points = layout.points;
	uint32_t first = unique[0];
	uint32_t second = unique[1];
	float longest = 0.f;
	for( size_t i = 0; i < unique.size(); ++i )
	{
		for( size_t j = i + 1; j < unique.size(); ++j )
		{
			const auto difference = Subtract( points[unique[j]], points[unique[i]] );
			const float length = Dot( difference, difference );
			if( length > longest )
			{
				longest = length;
				first = unique[i];
				second = unique[j];
			}
		}
	}
	const auto difference = Subtract( points[second], points[first] );
	const float length = std::sqrt( Dot( difference, difference ) );
	layout.lineOrigin = points[first];
	layout.lineDirection = { difference.x / length, difference.y / length };
	std::vector<float> positions;
	positions.reserve( points.size() );
	for( const auto& point : points )
	{
		positions.push_back( Dot( Subtract( point, layout.lineOrigin ), layout.lineDirection ) );
	}
	layout.lineOrder.resize( points.size() );
	std::iota( layout.lineOrder.begin(), layout.lineOrder.end(), 0u );
	std::stable_sort( layout.lineOrder.begin(), layout.lineOrder.end(), [&positions]( uint32_t a, uint32_t b ) { return positions[a] < positions[b]; } );
	for( const auto index : layout.lineOrder )
	{
		layout.linePositions.push_back( positions[index] );
	}
}

/** Weights of the corners of a triangle at a point. */
using Barycentric = std::array<float, 3>;

// Returns the barycentric coordinates of the point of a triangle closest to p (Ericson, Real-Time Collision Detection,
// 5.1.5)
Barycentric ClosestPointOnTriangle( Blend2DPoint p, Blend2DPoint a, Blend2DPoint b, Blend2DPoint c )
{
	const auto ab = Subtract( b, a );
	const auto ac = Subtract( c, a );
	const auto ap = Subtract( p, a );
	const float d1 = Dot( ab, ap );
	const float d2 = Dot( ac, ap );
	if( d1 <= 0.f && d2 <= 0.f )
	{
		return { 1.f, 0.f, 0.f };
	}
	const auto bp = Subtract( p, b );
	const float d3 = Dot( ab, bp );
	const float d4 = Dot( ac, bp );
	if( d3 >= 0.f && d4 <= d3 )
	{
		return { 0.f, 1.f, 0.f };
	}
	const float vc = d1 * d4 - d3 * d2;
	if( vc <= 0.f && d1 >= 0.f && d3 <= 0.f )
	{
		const float v = d1 / ( d1 - d3 );
		return { 1.f - v, v, 0.f };
	}
	const auto cp = Subtract( p, c );
	const float d5 = Dot( ab, cp );
	const float d6 = Dot( ac, cp );
	if( d6 >= 0.f && d5 <= d6 )
	{
		return { 0.f, 0.f, 1.f };
	}
	const float vb = d5 * d2 - d1 * d6;
	if( vb <= 0.f && d2 >= 0.f && d6 <= 0.f )
	{
		const float w = d2 / ( d2 - d6 );
		return { 1.f - w, 0.f, w };
	}
	const float va = d3 * d6 - d5 * d4;
	if( va <= 0.f && d4 - d3 >= 0.f && d5 - d6 >= 0.f )
	{
		const float w = ( d4 - d3 ) / ( ( d4 - d3 ) + ( d5 - d6 ) );
		return { 0.f, 1.f - w, w };
	}
	const float denominator = 1.f / ( va + vb + vc );
	const float v = vb * denominator;
	const float w = vc * denominator;
	return { 1.f - v - w, v, w };
}

}

Blend2DPoint ScaleBlend2DPoint( float x, float y, float minX, float maxX, float minY, float maxY )
{
	return { ( x - minX ) / ( maxX - minX ), ( y - minY ) / ( maxY - minY ) };
}

Blend2DLayout BuildBlend2DLayout( std::vector<Blend2DPoint> points )
{
	Blend2DLayout layout;
	layout.points = std::move( points );
	std::vector<uint32_t> unique;
	for( uint32_t i = 0; i < layout.points.size(); ++i )
	{
		const auto& point = layout.points[i];
		const bool repeated = std::any_of( unique.begin(), unique.end(), [&layout, point]( uint32_t other ) {
			const auto difference = Subtract( layout.points[other], point );
			return Dot( difference, difference ) <= SAME_POSITION_DISTANCE * SAME_POSITION_DISTANCE;
		} );
		if( !repeated )
		{
			unique.push_back( i );
		}
	}
	if( unique.size() >= 3 )
	{
		Triangulate( layout, unique );
	}
	if( layout.triangles.empty() && unique.size() >= 2 )
	{
		BuildLine( layout, unique );
	}
	return layout;
}

BlendContributors FindBlend2DContributors( const Blend2DLayout& layout, Blend2DPoint point )
{
	BlendContributors contributors;
	if( layout.points.empty() )
	{
		return contributors;
	}
	if( !std::isfinite( point.x ) || !std::isfinite( point.y ) )
	{
		point = layout.points[0];
	}
	if( !layout.triangles.empty() )
	{
		// The closest point of all triangles: inside a triangle that is the point itself, outside the closest point of
		// the boundary
		Barycentric best = { 1.f, 0.f, 0.f };
		const auto* bestTriangle = &layout.triangles.front();
		float bestDistance = std::numeric_limits<float>::max();
		for( const auto& triangle : layout.triangles )
		{
			const auto& a = layout.points[triangle[0]];
			const auto& b = layout.points[triangle[1]];
			const auto& c = layout.points[triangle[2]];
			const auto weights = ClosestPointOnTriangle( point, a, b, c );
			const Blend2DPoint closest = { weights[0] * a.x + weights[1] * b.x + weights[2] * c.x, weights[0] * a.y + weights[1] * b.y + weights[2] * c.y };
			const auto difference = Subtract( closest, point );
			const float distance = Dot( difference, difference );
			if( distance < bestDistance )
			{
				bestDistance = distance;
				best = weights;
				bestTriangle = &triangle;
			}
		}
		const auto& [a, b, c] = *bestTriangle;
		contributors.Add( a, best[0] );
		contributors.Add( b, best[1] );
		contributors.Add( c, best[2] );
		return contributors;
	}
	if( layout.lineOrder.size() >= 2 )
	{
		const float position = Dot( Subtract( point, layout.lineOrigin ), layout.lineDirection );
		const auto segment = FindBlend1DSegment( layout.linePositions.data(), static_cast<uint32_t>( layout.linePositions.size() ), position );
		contributors.Add( layout.lineOrder[segment.lower], 1.f - segment.alpha );
		if( segment.alpha > 0.f )
		{
			contributors.Add( layout.lineOrder[segment.lower + 1], segment.alpha );
		}
		return contributors;
	}
	contributors.Add( 0, 1.f );
	return contributors;
}

void ValidateBlend2DSettings( const Blend2DValues& values, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings )
{
	const bool validX = std::isfinite( values.minX ) && std::isfinite( values.maxX ) && values.minX < values.maxX;
	const bool validY = std::isfinite( values.minY ) && std::isfinite( values.maxY ) && values.minY < values.maxY;
	if( !validX )
	{
		errors.push_back( prefix + "the minimum x must be less than the maximum x" );
	}
	if( !validY )
	{
		errors.push_back( prefix + "the minimum y must be less than the maximum y" );
	}
	if( !IsValidSmoothingTime( values.smoothingTimeX ) )
	{
		errors.push_back( prefix + "the smoothing time of x must not be negative" );
	}
	if( !IsValidSmoothingTime( values.smoothingTimeY ) )
	{
		errors.push_back( prefix + "the smoothing time of y must not be negative" );
	}
	if( values.positions.empty() )
	{
		warnings.push_back( prefix + "no animations are set" );
		return;
	}
	auto sorted = values.positions;
	if( std::any_of( sorted.begin(), sorted.end(), []( const std::array<float, 2>& position ) { return !std::isfinite( position[0] ) || !std::isfinite( position[1] ); } ) )
	{
		errors.push_back( prefix + "animation positions must be finite" );
		return;
	}
	std::sort( sorted.begin(), sorted.end() );
	const auto duplicate = std::adjacent_find( sorted.begin(), sorted.end() );
	if( duplicate != sorted.end() )
	{
		errors.push_back( prefix + "several animations are at x = " + std::to_string( ( *duplicate )[0] ) + ", y = " + std::to_string( ( *duplicate )[1] ) );
		return;
	}
	if( validX && validY && values.positions.size() >= 2 )
	{
		std::vector<Blend2DPoint> points;
		points.reserve( values.positions.size() );
		for( const auto& position : values.positions )
		{
			points.push_back( ScaleBlend2DPoint( position[0], position[1], values.minX, values.maxX, values.minY, values.maxY ) );
		}
		if( BuildBlend2DLayout( std::move( points ) ).triangles.empty() )
		{
			warnings.push_back( prefix + "the animations lie on a line, so the blend only changes along it" );
		}
	}
	const auto outside = []( float value, float lower, float upper ) { return value < lower || value > upper; };
	if( values.extrapolateSpeed && std::any_of( sorted.begin(), sorted.end(), [&values, &outside]( const std::array<float, 2>& position ) { return outside( position[0], values.minX, values.maxX ) || outside( position[1], values.minY, values.maxY ); } ) )
	{
		warnings.push_back( prefix + "animations outside the ranges play at an extrapolated speed" );
	}
}

Blend1DSegment FindBlend1DSegment( const float* positions, uint32_t count, float x )
{
	if( std::isnan( x ) )
	{
		return { 0, 0.f };
	}
	const auto* end = positions + count; // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic): positions points to count values
	// The first position greater than x; positions below and at x lie before it
	const auto* upper = std::upper_bound( positions, end, x );
	if( upper == positions )
	{
		return { 0, 0.f };
	}
	if( upper == end )
	{
		return { count - 1, 0.f };
	}
	const auto lower = static_cast<uint32_t>( upper - positions - 1 );
	const float from = positions[lower]; // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic): lower is below count
	return { lower, ( x - from ) / ( *upper - from ) };
}
}
