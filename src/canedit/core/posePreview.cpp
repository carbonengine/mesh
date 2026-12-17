// Copyright © 2026 CCP ehf.

#include "posePreview.h"

#include <algorithm>
#include <string>

namespace canedit
{
namespace
{

/** Name of the subgraph interface outputs that carry the shown pose up to the root graph. */
constexpr const char* SHOWN_POSE_SOCKET_NAME = "shownPose";

cmf::ValidationResult Fail( std::string message )
{
	return { false, std::move( message ) };
}

/** Returns the graph a path step enters from a graph, or nullptr. */
template <typename Graph>
Graph* EnterStep( Graph& graph, const GraphPathStep& step )
{
	return step.state == NO_STATE ? graph.GetSubgraph( step.node ) : graph.GetStateGraph( step.node, step.state );
}

/** Adds a graph and all graphs it contains. */
void CollectGraphs( const cmf::AnimationGraphBuilder& graph, std::vector<const cmf::AnimationGraphBuilder*>& graphs ) // NOLINT(misc-no-recursion): recursion follows the finite nesting of graphs
{
	graphs.push_back( &graph );
	for( const auto node : graph.GetNodes() )
	{
		if( const auto* subgraph = graph.GetSubgraph( node ) )
		{
			CollectGraphs( *subgraph, graphs );
		}
		const auto* settings = graph.GetSettings<cmf::AnimationStateMachineSettings>( node );
		for( uint32_t state = 0; settings != nullptr && state < settings->stateNames.size(); ++state )
		{
			if( const auto* stateGraph = graph.GetStateGraph( node, state ) )
			{
				CollectGraphs( *stateGraph, graphs );
			}
		}
	}
}

/** Pairs each graph of the document network with the graph at the same place in the preview network. */
void MapGraphs( const cmf::AnimationGraphBuilder& documentGraph, const cmf::AnimationGraphBuilder& previewGraph, std::map<const cmf::AnimationGraphBuilder*, const cmf::AnimationGraphBuilder*>& graphs ) // NOLINT(misc-no-recursion): recursion follows the finite nesting of graphs
{
	graphs[&documentGraph] = &previewGraph;
	for( const auto node : documentGraph.GetNodes() )
	{
		const auto* subgraph = documentGraph.GetSubgraph( node );
		const auto* previewSubgraph = previewGraph.GetSubgraph( node );
		if( subgraph != nullptr && previewSubgraph != nullptr )
		{
			MapGraphs( *subgraph, *previewSubgraph, graphs );
		}
		const auto* settings = documentGraph.GetSettings<cmf::AnimationStateMachineSettings>( node );
		for( uint32_t state = 0; settings != nullptr && state < settings->stateNames.size(); ++state )
		{
			const auto* stateGraph = documentGraph.GetStateGraph( node, state );
			const auto* previewState = previewGraph.GetStateGraph( node, state );
			if( stateGraph != nullptr && previewState != nullptr )
			{
				MapGraphs( *stateGraph, *previewState, graphs );
			}
		}
	}
}

/** Connects an output to the Output node of a graph. In a subgraph, a new Output node replaces the outputs of the
* subgraph, because all outputs of a used subgraph are evaluated. Returns the Output node in output. */
cmf::ValidationResult ConnectToOutput( cmf::AnimationGraphBuilder& graph, cmf::AnimationSocketRef from, cmf::AnimationNodeId& output )
{
	if( graph.HasInterface() )
	{
		const auto outputs = graph.GetInterfaceOutputs();
		for( const auto other : outputs )
		{
			graph.RemoveNode( other );
		}
		output = graph.AddNode( cmf::AnimationNodeType::Output );
		auto result = graph.SetInterfaceSocket( output, SHOWN_POSE_SOCKET_NAME, cmf::AnimationSocketType::Pose );
		if( !result )
		{
			return result;
		}
	}
	else
	{
		output = graph.GetOutputNode();
		if( !output.IsSet() )
		{
			output = graph.AddNode( cmf::AnimationNodeType::Output );
		}
		graph.Disconnect( { output, 0 } );
	}
	return graph.Connect( from, { output, 0 } );
}

/** Makes a StateMachine node start in a state and stay in it, by removing its transitions. */
cmf::ValidationResult PinState( cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, uint32_t state )
{
	auto result = graph.SetStartState( node, state );
	if( !result )
	{
		return result;
	}
	while( !graph.GetSettings<cmf::AnimationStateMachineSettings>( node )->transitions.empty() )
	{
		const auto count = static_cast<uint32_t>( graph.GetSettings<cmf::AnimationStateMachineSettings>( node )->transitions.size() );
		static_cast<void>( graph.RemoveTransition( node, count - 1 ) );
	}
	return result;
}

/** Returns the graphs of the states of a StateMachine node other than one state, with the graphs they contain. */
std::vector<const cmf::AnimationGraphBuilder*> CollectOtherStateGraphs( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, uint32_t keptState )
{
	std::vector<const cmf::AnimationGraphBuilder*> graphs;
	const auto* settings = graph.GetSettings<cmf::AnimationStateMachineSettings>( node );
	for( uint32_t state = 0; settings != nullptr && state < settings->stateNames.size(); ++state )
	{
		const auto* stateGraph = graph.GetStateGraph( node, state );
		if( state != keptState && stateGraph != nullptr )
		{
			CollectGraphs( *stateGraph, graphs );
		}
	}
	return graphs;
}

}

bool IsShownPoseValid( const Document& document, const ShownPose& pose )
{
	if( document.FindStateMachine( pose.graph ).IsSet() || document.FindBlendSpace( pose.graph ).IsSet() )
	{
		return false;
	}
	const auto* graph = document.FindGraph( pose.graph );
	if( graph == nullptr || pose.output.socket >= graph->GetOutputCount( pose.output.node ) || graph->GetOutputType( pose.output ) != cmf::AnimationSocketType::Pose )
	{
		return false;
	}
	const auto& edges = graph->GetEdges();
	return std::any_of( edges.begin(), edges.end(), [&pose]( const cmf::AnimationEdge& edge ) { return edge.from == pose.output; } );
}

PosePreview::PosePreview( cmf::AnimationAssetLoader& loader ) :
	m_network( loader )
{
}

cmf::ValidationResult PosePreview::Build( const Document& document, const ShownPose& pose )
{
	Clear();
	if( !IsShownPoseValid( document, pose ) )
	{
		return Fail( "The shown output no longer exists or is not connected" );
	}
	m_network.CopyFrom( document.GetNetwork() );
	auto result = RouteToRootOutput( pose );
	if( !result )
	{
		Clear();
		return result;
	}
	FindPinnedStates( document, pose );
	MapSavedGraphs( document );
	m_built = true;
	return result;
}

cmf::ValidationResult PosePreview::RouteToRootOutput( const ShownPose& pose )
{
	// The graphs along the path, starting with the root graph; nodes have the same handles as in the document
	std::vector<cmf::AnimationGraphBuilder*> graphs = { &m_network.GetRootGraph() };
	for( const auto& step : pose.graph )
	{
		graphs.push_back( EnterStep( *graphs.back(), step ) );
	}
	// Connect the pose to the output of its graph, then the node containing the graph to the output of its graph,
	// and so on up to the root graph
	auto from = pose.output;
	for( size_t level = graphs.size(); level-- > 0; )
	{
		auto& graph = *graphs[level];
		cmf::AnimationNodeId output;
		auto result = ConnectToOutput( graph, from, output );
		if( !result || level == 0 )
		{
			return result;
		}
		const auto& step = pose.graph[level - 1];
		if( step.state == NO_STATE )
		{
			const auto& outputs = graph.GetInterfaceOutputs();
			from = { step.node, static_cast<uint32_t>( std::find( outputs.begin(), outputs.end(), output ) - outputs.begin() ) };
			continue;
		}
		result = PinState( *graphs[level - 1], step.node, step.state );
		if( !result )
		{
			return result;
		}
		from = { step.node, 0 };
	}
	return { true, {} };
}

void PosePreview::FindPinnedStates( const Document& document, const ShownPose& pose )
{
	// The StateMachine nodes along the path stay in the states of the path
	GraphPath partial;
	for( const auto& step : pose.graph )
	{
		const auto* documentGraph = document.FindGraph( partial );
		partial.push_back( step );
		if( step.state != NO_STATE && documentGraph != nullptr )
		{
			m_pinnedStates.push_back( { documentGraph, step.node, step.state } );
		}
	}
}

void PosePreview::MapSavedGraphs( const Document& document )
{
	std::map<const cmf::AnimationGraphBuilder*, const cmf::AnimationGraphBuilder*> previewGraphs;
	MapGraphs( document.GetNetwork().GetRootGraph(), m_network.GetRootGraph(), previewGraphs );
	// The other states of the pinned StateMachine nodes are saved, but never entered
	for( const auto& pinned : m_pinnedStates )
	{
		for( const auto* graph : CollectOtherStateGraphs( *pinned.graph, pinned.node, pinned.state ) )
		{
			previewGraphs.erase( graph );
		}
	}
	m_saveLayout = m_network.GetSaveLayout();
	std::map<const cmf::AnimationGraphBuilder*, uint32_t> savedPreviewGraphs;
	for( uint32_t g = 0; g < m_saveLayout.size(); ++g )
	{
		savedPreviewGraphs[m_saveLayout[g].graph] = g;
	}
	for( const auto& [documentGraph, previewGraph] : previewGraphs )
	{
		const auto it = savedPreviewGraphs.find( previewGraph );
		if( it != savedPreviewGraphs.end() )
		{
			m_savedGraphs[documentGraph] = it->second;
		}
	}
}

void PosePreview::Clear()
{
	m_network.Clear();
	m_built = false;
	m_saveLayout.clear();
	m_savedGraphs.clear();
	m_pinnedStates.clear();
}

bool PosePreview::IsBuilt() const
{
	return m_built;
}

const cmf::AnimationNetworkBuilder& PosePreview::GetNetwork() const
{
	return m_network;
}

std::optional<NodeLocation> PosePreview::LocateExported( const cmf::AnimationGraphBuilder& documentGraph, cmf::AnimationNodeId node ) const
{
	const auto it = m_savedGraphs.find( &documentGraph );
	if( it == m_savedGraphs.end() )
	{
		return std::nullopt;
	}
	// Nodes have the same handles in the preview network
	const auto& nodes = m_saveLayout[it->second].nodes;
	const auto position = std::find( nodes.begin(), nodes.end(), node );
	if( position == nodes.end() )
	{
		return std::nullopt;
	}
	return NodeLocation{ it->second, static_cast<uint32_t>( position - nodes.begin() ) };
}

bool PosePreview::IsNodeUsed( const cmf::AnimationGraphBuilder& documentGraph, cmf::AnimationNodeId node ) const
{
	return LocateExported( documentGraph, node ).has_value();
}

std::optional<uint32_t> PosePreview::GetPinnedState( const cmf::AnimationGraphBuilder& documentGraph, cmf::AnimationNodeId node ) const
{
	const auto it = std::find_if( m_pinnedStates.begin(), m_pinnedStates.end(), [&documentGraph, node]( const PinnedState& pinned ) { return pinned.graph == &documentGraph && pinned.node == node; } );
	return it != m_pinnedStates.end() ? std::optional<uint32_t>( it->state ) : std::nullopt;
}

}
