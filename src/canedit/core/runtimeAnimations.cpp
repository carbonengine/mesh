// Copyright © 2026 CCP ehf.

#include "runtimeAnimations.h"

#include <vector>

namespace canedit
{

std::map<std::string, uint32_t> CountRuntimeAnimationNames( const cmf::AnimationNetworkBuilder& network )
{
	std::map<std::string, uint32_t> names;
	std::vector<const cmf::AnimationGraphBuilder*> graphs = { &network.GetRootGraph() };
	while( !graphs.empty() )
	{
		const auto* graph = graphs.back();
		graphs.pop_back();
		for( const auto node : graph->GetNodes() )
		{
			if( const auto* runtime = graph->GetSettings<cmf::AnimationRuntimeAnimationSettings>( node ); runtime && !runtime->name.empty() )
			{
				++names[runtime->name];
			}
			if( const auto* subgraph = graph->GetSubgraph( node ) )
			{
				graphs.push_back( subgraph );
			}
			if( const auto* stateMachine = graph->GetSettings<cmf::AnimationStateMachineSettings>( node ) )
			{
				for( uint32_t state = 0; state < stateMachine->stateNames.size(); ++state )
				{
					if( const auto* stateGraph = graph->GetStateGraph( node, state ) )
					{
						graphs.push_back( stateGraph );
					}
				}
			}
		}
	}
	return names;
}

std::string MakeUniqueRuntimeAnimationName( const cmf::AnimationNetworkBuilder& network )
{
	const auto names = CountRuntimeAnimationNames( network );
	std::string name = DEFAULT_RUNTIME_ANIMATION_NAME;
	for( uint32_t number = 2; names.count( name ) != 0; ++number )
	{
		name = DEFAULT_RUNTIME_ANIMATION_NAME + std::to_string( number );
	}
	return name;
}

}
