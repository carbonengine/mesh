// Copyright © 2026 CCP ehf.

#include "animationnetworkformat.h"

#include "validationutils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <map>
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

static_assert( SAMPLE_INPUTS.size() == SAMPLE_SPEED_INPUT + 1 && BLEND_INPUTS.size() == BLEND_WEIGHTS_INPUT + 1 && ADDITIVE_INPUTS.size() == ADDITIVE_WEIGHTS_INPUT + 1 && BLEND_1D_INPUTS.size() == BLEND_1D_SPEED_INPUT + 1, "Socket tables must match the socket index constants" );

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

std::string ValidateStateMachine( const can::StateMachineNode& stateMachine )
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
		if( static_cast<uint8_t>( transition.condition ) > static_cast<uint8_t>( can::TransitionCondition::Timeout ) )
		{
			return "invalid transition condition";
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

std::string ValidateBlend1D( const can::NetworkData& data, const can::Blend1DNode& blend )
{
	if( !can::IsDefinedBlend1DSmoothing( blend.smoothing ) )
	{
		return "invalid smoothing mode";
	}
	for( uint32_t i = 0; i < blend.entries.size(); ++i )
	{
		const auto& entry = blend.entries[i];
		auto error = ValidateAnimationReference( data, entry.assetIndex, entry.embeddedAnimation );
		if( !error.empty() )
		{
			return "animation " + std::to_string( i ) + ": " + error;
		}
	}
	return {};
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
		auto error = ValidateStateMachine( GetNodeData<can::StateMachineNode>( graph, node ) );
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
	if( node.type == can::NodeType::Blend1D )
	{
		auto error = ValidateBlend1D( data, GetNodeData<can::Blend1DNode>( graph, node ) );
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
		for( const auto& blend : graph.blend1DNodes )
		{
			for( const auto& entry : blend.entries )
			{
				if( entry.assetIndex != can::NO_INDEX )
				{
					cmf[entry.assetIndex] = true;
				}
			}
		}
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
std::string ValidateNetworkData( const can::NetworkData& data, size_t networkCount )
{
	auto error = ValidateAssets( data );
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
		return MakeInfo( "AdditiveBlend", SocketLayout::Fixed, ADDITIVE_INPUTS, can::SocketType::Pose, "pose", false );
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
	case can::NodeType::RestPose:
	case can::NodeType::Blend:
	case can::NodeType::AdditiveBlend:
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
		if( node.type == can::NodeType::Blend1D && socket == BLEND_1D_X_INPUT )
		{
			const auto& name = GetNodeData<can::Blend1DNode>( graph, node ).inputName;
			return name.empty() ? BLEND_1D_DEFAULT_INPUT_NAME : ToStdString( name );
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

void ValidateBlend1DSettings( const Blend1DValues& values, const std::string& prefix, std::vector<std::string>& errors, std::vector<std::string>& warnings )
{
	if( !std::isfinite( values.minX ) || !std::isfinite( values.maxX ) || !( values.minX < values.maxX ) )
	{
		errors.push_back( prefix + "the minimum x must be less than the maximum x" );
	}
	if( !std::isfinite( values.smoothingSpeed ) || values.smoothingSpeed < 0.f )
	{
		errors.push_back( prefix + "the smoothing speed must not be negative" );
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
