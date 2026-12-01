// Copyright © 2026 CCP ehf.

#include "syncGroups.h"

#include <algorithm>
#include <vector>

namespace canedit
{
namespace
{

// Adds the sync groups of the AnimationSample nodes of a loaded network and of the networks it references; visited
// ends the recursion at reference cycles
void AddNetworkDataSyncGroups( const cmf::AnimationNetworkBuilder& network, const cmf::can::NetworkData& data, std::vector<const cmf::can::NetworkData*>& visited, std::set<std::string>& groups ) // NOLINT(misc-no-recursion): bounded by the visited list
{
	if( std::find( visited.begin(), visited.end(), &data ) != visited.end() )
	{
		return;
	}
	visited.push_back( &data );
	for( const auto& graph : data.graphs )
	{
		for( const auto& sample : graph.animationSampleNodes )
		{
			if( !sample.syncGroup.empty() )
			{
				groups.insert( cmf::ToStdString( sample.syncGroup ) );
			}
		}
		for( const auto& reference : graph.networkReferenceNodes )
		{
			if( reference.assetIndex >= data.assets.size() )
			{
				continue;
			}
			if( const auto* referenced = network.GetReferencedNetwork( cmf::ToStdStringView( data.assets[reference.assetIndex].path ) ) )
			{
				AddNetworkDataSyncGroups( network, *referenced, visited, groups );
			}
		}
	}
}

void AddNodeSyncGroups( const cmf::AnimationNetworkBuilder& network, const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, std::set<std::string>& groups ); // NOLINT(misc-no-recursion): recursion follows the finite nesting of graphs

void AddGraphSyncGroups( const cmf::AnimationNetworkBuilder& network, const cmf::AnimationGraphBuilder& graph, std::set<std::string>& groups ) // NOLINT(misc-no-recursion): recursion follows the finite nesting of graphs
{
	for( const auto node : graph.GetNodes() )
	{
		if( const auto* sample = graph.GetSettings<cmf::AnimationSampleSettings>( node ) )
		{
			if( !sample->syncGroup.empty() )
			{
				groups.insert( sample->syncGroup );
			}
		}
		else
		{
			AddNodeSyncGroups( network, graph, node, groups );
		}
	}
}

void AddNodeSyncGroups( const cmf::AnimationNetworkBuilder& network, const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, std::set<std::string>& groups ) // NOLINT(misc-no-recursion): recursion follows the finite nesting of graphs
{
	if( const auto* subgraph = graph.GetSubgraph( node ) )
	{
		AddGraphSyncGroups( network, *subgraph, groups );
	}
	else if( const auto* stateMachine = graph.GetSettings<cmf::AnimationStateMachineSettings>( node ) )
	{
		for( uint32_t state = 0; state < stateMachine->stateNames.size(); ++state )
		{
			if( const auto* stateGraph = graph.GetStateGraph( node, state ) )
			{
				AddGraphSyncGroups( network, *stateGraph, groups );
			}
		}
	}
	else if( const auto* reference = graph.GetSettings<cmf::AnimationNetworkReferenceSettings>( node ) )
	{
		if( const auto* data = network.GetReferencedNetwork( reference->networkPath ) )
		{
			std::vector<const cmf::can::NetworkData*> visited;
			AddNetworkDataSyncGroups( network, *data, visited, groups );
		}
	}
}

}

const char* GetSyncRoleName( cmf::AnimationSyncRole role )
{
	switch( role )
	{
	case cmf::AnimationSyncRole::WeightedLeader:
		return "WeightedLeader";
	case cmf::AnimationSyncRole::Leader:
		return "Leader";
	case cmf::AnimationSyncRole::Follower:
		return "Follower";
	}
	return "WeightedLeader";
}

std::optional<cmf::AnimationSyncRole> FindSyncRole( std::string_view name )
{
	for( const auto role : SYNC_ROLES )
	{
		if( name == GetSyncRoleName( role ) )
		{
			return role;
		}
	}
	return std::nullopt;
}

std::set<std::string> CollectSyncGroups( const cmf::AnimationNetworkBuilder& network )
{
	return CollectGraphSyncGroups( network, network.GetRootGraph() );
}

std::set<std::string> CollectContainedSyncGroups( const cmf::AnimationNetworkBuilder& network, const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node )
{
	std::set<std::string> groups;
	AddNodeSyncGroups( network, graph, node, groups );
	return groups;
}

std::set<std::string> CollectGraphSyncGroups( const cmf::AnimationNetworkBuilder& network, const cmf::AnimationGraphBuilder& graph )
{
	std::set<std::string> groups;
	AddGraphSyncGroups( network, graph, groups );
	return groups;
}

uint32_t GetSyncGroupColorIndex( std::string_view group, uint32_t colorCount )
{
	// FNV-1a: std::hash may differ between standard libraries and versions
	constexpr uint32_t offsetBasis = 2166136261u;
	constexpr uint32_t prime = 16777619u;
	uint32_t hash = offsetBasis;
	for( const char c : group )
	{
		hash = ( hash ^ static_cast<uint8_t>( c ) ) * prime;
	}
	return colorCount == 0 ? 0 : hash % colorCount;
}

}
