// Copyright © 2026 CCP ehf.

#include "transitionActivity.h"

#include <iterator>

namespace canedit
{

void TransitionActivity::Update( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, uint64_t replayCount, const cmf::AnimationNetworkDebugView::StateMachineState* state, double time )
{
	if( state == nullptr || !( state->weight > 0.f ) )
	{
		Clear();
		return;
	}
	using View = cmf::AnimationNetworkDebugView;
	// The layers above the first one fade in by the transitions that entered their states; a layer covering the ones
	// below it completely has finished blending
	std::map<uint32_t, float> blending;
	for( uint32_t i = 1; i < state->layerCount; ++i )
	{
		const auto& layer = *( state->layers.data() + i );
		if( layer.transition != View::INVALID_TRANSITION && layer.progress < 1.f )
		{
			blending[layer.transition] = layer.progress;
		}
	}
	const bool restart = !m_tracking || &graph != m_graph || node != m_node || replayCount != m_replayCount;
	if( restart )
	{
		m_fadeStarts.clear();
	}
	else
	{
		for( const auto& [transition, progress] : m_blending )
		{
			if( blending.find( transition ) == blending.end() )
			{
				m_fadeStarts[transition] = time;
			}
		}
		// A transition that finished between two updates, for example one without a duration, leaves only its record
		if( state->transitionCount != m_transitionCount && state->lastTransition != View::INVALID_TRANSITION && blending.find( state->lastTransition ) == blending.end() )
		{
			m_fadeStarts[state->lastTransition] = time;
		}
	}
	for( auto it = m_fadeStarts.begin(); it != m_fadeStarts.end(); )
	{
		const bool expired = time - it->second >= FADE_TIME;
		it = blending.find( it->first ) != blending.end() || expired ? m_fadeStarts.erase( it ) : std::next( it );
	}
	m_blending = std::move( blending );
	m_graph = &graph;
	m_node = node;
	m_replayCount = replayCount;
	m_transitionCount = state->transitionCount;
	m_tracking = true;
}

void TransitionActivity::Clear()
{
	m_tracking = false;
	m_blending.clear();
	m_fadeStarts.clear();
}

TransitionActivity::Highlight TransitionActivity::Get( uint32_t transition, double time ) const
{
	Highlight highlight;
	if( const auto it = m_blending.find( transition ); it != m_blending.end() )
	{
		highlight.blending = true;
		highlight.progress = it->second;
		return highlight;
	}
	if( const auto it = m_fadeStarts.find( transition ); it != m_fadeStarts.end() )
	{
		const double remaining = 1.0 - ( time - it->second ) / FADE_TIME;
		highlight.fade = remaining > 0.0 ? static_cast<float>( remaining ) : 0.f;
	}
	return highlight;
}

}
