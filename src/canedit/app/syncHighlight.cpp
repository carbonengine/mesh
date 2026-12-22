// Copyright © 2026 CCP ehf.

#include "syncHighlight.h"

#include "nodeInfo.h"
#include "preview.h"
#include "syncGroups.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <vector>

namespace canedit
{
namespace
{

/** Colors of sync groups; distinct from each other and readable as header backgrounds with light text. */
constexpr std::array<ImU32, 10> GROUP_COLORS = {
	IM_COL32( 214, 96, 77, 255 ),
	IM_COL32( 77, 146, 214, 255 ),
	IM_COL32( 92, 170, 92, 255 ),
	IM_COL32( 196, 150, 46, 255 ),
	IM_COL32( 160, 100, 200, 255 ),
	IM_COL32( 46, 168, 168, 255 ),
	IM_COL32( 214, 96, 160, 255 ),
	IM_COL32( 130, 150, 60, 255 ),
	IM_COL32( 120, 120, 220, 255 ),
	IM_COL32( 200, 120, 60, 255 ),
};
constexpr ImU32 LEGEND_BACKGROUND = IM_COL32( 20, 20, 24, 220 );
constexpr ImU32 LEGEND_TEXT = IM_COL32( 230, 230, 230, 255 );
constexpr ImU32 LEGEND_DIM_TEXT = IM_COL32( 150, 150, 150, 255 );
constexpr ImU32 DOT_BORDER = IM_COL32( 15, 15, 15, 255 );
constexpr float HALF = 0.5f;
/** Points of the crown outline, in units of its size, relative to its center. */
constexpr std::array<ImVec2, 7> CROWN_POINTS = { {
	{ -0.5f, 0.35f },
	{ -0.5f, -0.35f },
	{ -0.22f, 0.f },
	{ 0.f, -0.45f },
	{ 0.22f, 0.f },
	{ 0.5f, -0.35f },
	{ 0.5f, 0.35f },
} };
/** Distance between legend rows and from the legend to the canvas border, in font sizes. */
constexpr float LEGEND_MARGIN = 0.5f;
/** Distance between the centers of dots, in dot radii. */
constexpr float DOT_SPACING = 2.6f;

}

void SyncHighlight::Update( const Document& document, const PreviewController& preview )
{
	m_groups.clear();
	m_leaders.clear();
	m_leaderContainers.clear();
	for( const auto& group : CollectSyncGroups( document.GetNetwork() ) )
	{
		m_groups[group].color = GetColor( group );
	}
	std::vector<NodeKey> ancestors;
	AddGraph( document, preview, document.GetNetwork().GetRootGraph(), ancestors );
}

// Finds the leaders in a graph and its nested graphs; ancestors are the containers of the graph
void SyncHighlight::AddGraph( const Document& document, const PreviewController& preview, const cmf::AnimationGraphBuilder& graph, std::vector<NodeKey>& ancestors ) // NOLINT(misc-no-recursion): recursion follows the finite nesting of graphs
{
	for( const auto node : graph.GetNodes() )
	{
		if( const auto* sample = graph.GetSettings<cmf::AnimationSampleSettings>( node ) )
		{
			if( sample->syncGroup.empty() )
			{
				continue;
			}
			const auto location = preview.Locate( document, graph, node );
			if( location && preview.IsSyncLeader( document.GetNetwork(), *location ) )
			{
				m_leaders.insert( MakeKey( graph, node, NO_STATE ) );
				m_leaderContainers.insert( ancestors.begin(), ancestors.end() );
				m_groups[sample->syncGroup].leader = GetNodeTitle( graph, node );
			}
		}
		else if( const auto* subgraph = graph.GetSubgraph( node ) )
		{
			ancestors.push_back( MakeKey( graph, node, NO_STATE ) );
			AddGraph( document, preview, *subgraph, ancestors );
			ancestors.pop_back();
		}
		else if( const auto* stateMachine = graph.GetSettings<cmf::AnimationStateMachineSettings>( node ) )
		{
			ancestors.push_back( MakeKey( graph, node, NO_STATE ) );
			for( uint32_t state = 0; state < stateMachine->stateNames.size(); ++state )
			{
				if( const auto* stateGraph = graph.GetStateGraph( node, state ) )
				{
					ancestors.push_back( MakeKey( graph, node, state ) );
					AddGraph( document, preview, *stateGraph, ancestors );
					ancestors.pop_back();
				}
			}
			ancestors.pop_back();
		}
	}
}

SyncHighlight::NodeKey SyncHighlight::MakeKey( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, uint32_t state )
{
	return { &graph, node.index, node.generation, state };
}

const std::map<std::string, SyncHighlight::Group>& SyncHighlight::GetGroups() const
{
	return m_groups;
}

ImU32 SyncHighlight::GetColor( const std::string& group )
{
	return GROUP_COLORS.at( GetSyncGroupColorIndex( group, static_cast<uint32_t>( GROUP_COLORS.size() ) ) );
}

bool SyncHighlight::IsLeader( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node ) const
{
	return m_leaders.count( MakeKey( graph, node, NO_STATE ) ) != 0;
}

bool SyncHighlight::ContainsLeader( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node ) const
{
	return m_leaderContainers.count( MakeKey( graph, node, NO_STATE ) ) != 0;
}

bool SyncHighlight::StateContainsLeader( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, uint32_t state ) const
{
	return m_leaderContainers.count( MakeKey( graph, node, state ) ) != 0;
}

void DrawCrown( ImDrawList& drawList, ImVec2 center, float size, ImU32 color )
{
	std::array<ImVec2, CROWN_POINTS.size()> points;
	for( size_t i = 0; i < points.size(); ++i )
	{
		points.at( i ) = { center.x + CROWN_POINTS.at( i ).x * size, center.y + CROWN_POINTS.at( i ).y * size };
	}
	drawList.AddConcavePolyFilled( points.data(), static_cast<int>( points.size() ), color );
	drawList.AddPolyline( points.data(), static_cast<int>( points.size() ), DOT_BORDER, ImDrawFlags_Closed, 1.f );
}

void DrawSyncGroupDots( ImDrawList& drawList, ImVec2 right, float radius, const std::set<std::string>& groups )
{
	auto x = right.x - radius;
	for( auto it = groups.rbegin(); it != groups.rend(); ++it )
	{
		drawList.AddCircleFilled( { x, right.y }, radius, SyncHighlight::GetColor( *it ) );
		drawList.AddCircle( { x, right.y }, radius, DOT_BORDER );
		x -= radius * DOT_SPACING;
	}
}

void DrawSyncGroupLegend( ImDrawList& drawList, ImVec2 canvasMin, ImVec2 canvasMax, const SyncHighlight& highlight )
{
	const auto& groups = highlight.GetGroups();
	auto* font = ImGui::GetFont();
	const auto fontSize = ImGui::GetFontSize();
	const auto margin = fontSize * LEGEND_MARGIN;
	const auto swatch = fontSize;
	std::vector<std::string> lines;
	float width = font->CalcTextSizeA( fontSize, FLT_MAX, 0.f, "Sync groups" ).x;
	for( const auto& [name, group] : groups )
	{
		lines.push_back( name + ( group.leader.empty() ? std::string( "  (no leader)" ) : "  led by " + group.leader ) );
		width = std::max( width, swatch + margin + font->CalcTextSizeA( fontSize, FLT_MAX, 0.f, lines.back().c_str() ).x );
	}
	if( groups.empty() )
	{
		lines.emplace_back( "No sync groups" );
		width = std::max( width, font->CalcTextSizeA( fontSize, FLT_MAX, 0.f, lines.back().c_str() ).x );
	}
	const auto rowHeight = fontSize + margin;
	const ImVec2 size = { width + 2.f * margin, rowHeight * static_cast<float>( lines.size() + 1 ) + margin };
	const ImVec2 min = { std::max( canvasMin.x, canvasMax.x - size.x - margin ), canvasMin.y + margin };
	drawList.AddRectFilled( min, { min.x + size.x, min.y + size.y }, LEGEND_BACKGROUND, margin );
	drawList.AddText( font, fontSize, { min.x + margin, min.y + margin }, LEGEND_TEXT, "Sync groups" );
	auto y = min.y + margin + rowHeight;
	size_t line = 0;
	for( const auto& [name, group] : groups )
	{
		drawList.AddRectFilled( { min.x + margin, y }, { min.x + margin + swatch, y + swatch }, group.color, swatch * HALF * HALF );
		drawList.AddText( font, fontSize, { min.x + margin + margin + swatch, y }, group.leader.empty() ? LEGEND_DIM_TEXT : LEGEND_TEXT, lines.at( line++ ).c_str() );
		y += rowHeight;
	}
	if( groups.empty() )
	{
		drawList.AddText( font, fontSize, { min.x + margin, y }, LEGEND_DIM_TEXT, lines.front().c_str() );
	}
}

}
