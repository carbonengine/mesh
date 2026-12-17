// Copyright © 2026 CCP ehf.

#include "session.h"

#include "blendSpaces.h"
#include "runtimeAnimations.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <numeric>
#include <tuple>

namespace canedit
{
namespace
{

/** Spiral that animations added to a Blend2D node with animations are placed along: the distance between turns and
* the angle between steps (the golden angle), in scaled units. */
constexpr float SPIRAL_STEP = 0.1f;
constexpr float GOLDEN_ANGLE = 2.39996323f;
/** Smallest scaled distance between an added animation of a Blend2D node and the existing ones. */
constexpr float MIN_SPACING = 0.05f;
constexpr int MAX_SPIRAL_STEPS = 1000;
constexpr float HALF_PI = 1.57079633f;
constexpr float TWO_PI = 6.28318531f;
/** Positions on the circle are rounded to this precision, so that sines and cosines of right angles are exact. */
constexpr float CIRCLE_PRECISION = 1e5f;
constexpr float HALF = 0.5f;

float GetY( const cmf::AnimationBlend1DEntry& /*entry*/ )
{
	return 0.f;
}

float GetY( const cmf::AnimationBlend2DEntry& entry )
{
	return entry.y;
}

void SetY( cmf::AnimationBlend1DEntry& /*entry*/, float /*y*/ )
{
}

void SetY( cmf::AnimationBlend2DEntry& entry, float y )
{
	entry.y = y;
}

// Calls modify with a copy of the settings of a blend space node, and sets them if it returns true
template <typename Modify>
bool ModifyBlendSpace( cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const Modify& modify )
{
	bool modified = false;
	VisitBlendSpace( graph, node, [&graph, node, &modify, &modified]( const auto& settings ) {
		auto copy = settings;
		modified = modify( copy ) && static_cast<bool>( SetBlendSpaceSettings( graph, node, copy ) );
	} );
	return modified;
}

// Returns a new animation of a blend space; the animations of additive nodes are relative to their first frame
template <typename Entry>
Entry MakeEntry( const std::string& assetPath, float x, float y )
{
	Entry entry;
	entry.assetPath = assetPath;
	entry.x = x;
	SetY( entry, y );
	return entry;
}

template <typename Entry>
void AddEntries( cmf::AnimationBlend1DSettingsOf<Entry>& settings, const std::vector<std::string>& assetPaths )
{
	const bool wasEmpty = settings.entries.empty();
	for( const auto& path : assetPaths )
	{
		float x = settings.minX;
		if( !settings.entries.empty() )
		{
			const auto [lowest, highest] = std::minmax_element( settings.entries.begin(), settings.entries.end(), []( const cmf::AnimationBlend1DEntry& a, const cmf::AnimationBlend1DEntry& b ) { return a.x < b.x; } );
			const auto count = static_cast<float>( settings.entries.size() );
			const float spacing = count > 1.f ? ( highest->x - lowest->x ) / ( count - 1.f ) : 1.f;
			x = highest->x + ( spacing > 0.f ? spacing : 1.f );
		}
		settings.entries.push_back( MakeEntry<Entry>( path, x, 0.f ) );
	}
	if( wasEmpty )
	{
		settings.minX = settings.entries.front().x - 1.f;
		settings.maxX = settings.entries.back().x + 1.f;
	}
}

// Returns the first point of a spiral around the center of the ranges that is not close to an animation
template <typename Entry>
std::pair<float, float> FindFreePosition( const cmf::AnimationBlend2DSettingsOf<Entry>& settings )
{
	const float width = settings.maxX > settings.minX ? settings.maxX - settings.minX : 1.f;
	const float height = settings.maxY > settings.minY ? settings.maxY - settings.minY : 1.f;
	const float centerX = ( settings.minX + settings.maxX ) * HALF;
	const float centerY = ( settings.minY + settings.maxY ) * HALF;
	std::pair<float, float> position = { centerX, centerY };
	for( int step = 0; step < MAX_SPIRAL_STEPS; ++step )
	{
		const float radius = SPIRAL_STEP * std::sqrt( static_cast<float>( step ) );
		const float angle = GOLDEN_ANGLE * static_cast<float>( step );
		position = { centerX + radius * std::cos( angle ) * width, centerY + radius * std::sin( angle ) * height };
		const bool free = std::none_of( settings.entries.begin(), settings.entries.end(), [&position, width, height]( const cmf::AnimationBlend2DEntry& entry ) {
			return std::hypot( ( entry.x - position.first ) / width, ( entry.y - position.second ) / height ) < MIN_SPACING;
		} );
		if( free )
		{
			break;
		}
	}
	return position;
}

template <typename Entry>
void AddEntries( cmf::AnimationBlend2DSettingsOf<Entry>& settings, const std::vector<std::string>& assetPaths )
{
	if( !settings.entries.empty() )
	{
		for( const auto& path : assetPaths )
		{
			const auto [x, y] = FindFreePosition( settings );
			settings.entries.push_back( MakeEntry<Entry>( path, x, y ) );
		}
		return;
	}
	settings.minX = -1.f;
	settings.maxX = 1.f;
	settings.minY = -1.f;
	settings.maxY = 1.f;
	const auto round = []( float value ) { return std::round( value * CIRCLE_PRECISION ) / CIRCLE_PRECISION; };
	const auto onCircle = static_cast<float>( assetPaths.size() - 1 );
	for( size_t i = 0; i < assetPaths.size(); ++i )
	{
		if( i == 0 )
		{
			settings.entries.push_back( MakeEntry<Entry>( assetPaths[i], 0.f, 0.f ) );
			continue;
		}
		const float angle = HALF_PI - TWO_PI * static_cast<float>( i - 1 ) / onCircle;
		settings.entries.push_back( MakeEntry<Entry>( assetPaths[i], round( std::cos( angle ) ), round( std::sin( angle ) ) ) );
	}
}

}

EditorSession::EditorSession( Document& document ) :
	m_document( &document )
{
}

Document& EditorSession::GetDocument()
{
	return *m_document;
}

const Document& EditorSession::GetDocument() const
{
	return *m_document;
}

void EditorSession::Reset()
{
	m_history.Clear();
	m_graphPath.clear();
	ClearAllSelections();
	m_shownPose.reset();
	m_editDepth = 0;
}

void EditorSession::Reload()
{
	const bool modified = m_document->IsModified();
	const auto snapshot = Capture();
	m_document->ForgetEmbeddedFiles();
	Restore( snapshot );
	if( !modified )
	{
		m_document->MarkUnmodified();
	}
}

const GraphPath& EditorSession::GetGraphPath() const
{
	return m_graphPath;
}

cmf::AnimationGraphBuilder& EditorSession::GetGraph()
{
	auto* graph = m_document->FindGraph( m_graphPath );
	if( graph == nullptr )
	{
		m_graphPath.clear();
		ClearAllSelections();
		graph = &m_document->GetNetwork().GetRootGraph();
	}
	return *graph;
}

const cmf::AnimationGraphBuilder& EditorSession::GetGraph() const
{
	const auto* graph = m_document->FindGraph( m_graphPath );
	return graph != nullptr ? *graph : m_document->GetNetwork().GetRootGraph();
}

cmf::AnimationNodeId EditorSession::GetStateMachine() const
{
	return m_document->FindStateMachine( m_graphPath );
}

cmf::AnimationNodeId EditorSession::GetBlendSpace() const
{
	return m_document->FindBlendSpace( m_graphPath );
}

void EditorSession::OpenGraph( GraphPath path )
{
	if( m_document->FindGraph( path ) == nullptr )
	{
		path.clear();
	}
	if( path != m_graphPath )
	{
		m_graphPath = std::move( path );
		ClearAllSelections();
	}
}

bool EditorSession::CanEnter( cmf::AnimationNodeId node ) const
{
	if( GetStateMachine().IsSet() || GetBlendSpace().IsSet() )
	{
		return false;
	}
	const auto& graph = GetGraph();
	return graph.GetSubgraph( node ) != nullptr || graph.GetSettings<cmf::AnimationStateMachineSettings>( node ) != nullptr || IsBlendSpace( graph, node );
}

bool EditorSession::EnterSubgraph( cmf::AnimationNodeId node )
{
	if( !CanEnter( node ) )
	{
		return false;
	}
	auto path = m_graphPath;
	path.push_back( { node, NO_STATE } );
	OpenGraph( std::move( path ) );
	return true;
}

bool EditorSession::EnterState( uint32_t state )
{
	if( !GetStateMachine().IsSet() || state >= GetStateCount() )
	{
		return false;
	}
	auto path = m_graphPath;
	path.back().state = state;
	OpenGraph( std::move( path ) );
	return true;
}

bool EditorSession::LeaveSubgraph()
{
	if( m_graphPath.empty() )
	{
		return false;
	}
	auto path = m_graphPath;
	const auto last = path.back();
	if( last.state != NO_STATE )
	{
		// Back to the state machine view, with the state that was open selected
		path.back().state = NO_STATE;
		OpenGraph( std::move( path ) );
		SelectState( last.state );
		return true;
	}
	path.pop_back();
	OpenGraph( std::move( path ) );
	Select( last.node );
	return true;
}

const std::vector<cmf::AnimationNodeId>& EditorSession::GetSelection() const
{
	return m_selection;
}

bool EditorSession::IsSelected( cmf::AnimationNodeId node ) const
{
	return std::find( m_selection.begin(), m_selection.end(), node ) != m_selection.end();
}

void EditorSession::Select( cmf::AnimationNodeId node, bool add )
{
	m_selectedEdge.reset();
	m_selectedSignal.reset();
	if( !add )
	{
		m_selection.clear();
	}
	if( GetGraph().IsValid( node ) && !IsSelected( node ) )
	{
		m_selection.push_back( node );
	}
}

void EditorSession::Deselect( cmf::AnimationNodeId node )
{
	m_selection.erase( std::remove( m_selection.begin(), m_selection.end(), node ), m_selection.end() );
}

void EditorSession::SetSelection( std::vector<cmf::AnimationNodeId> nodes )
{
	m_selectedEdge.reset();
	m_selectedSignal.reset();
	const auto& graph = GetGraph();
	nodes.erase( std::remove_if( nodes.begin(), nodes.end(), [&graph]( cmf::AnimationNodeId id ) { return !graph.IsValid( id ); } ), nodes.end() );
	m_selection = std::move( nodes );
}

void EditorSession::SelectAll()
{
	if( GetStateMachine().IsSet() )
	{
		std::vector<uint32_t> states( GetStateCount() );
		std::iota( states.begin(), states.end(), 0u );
		SetSelectedStates( std::move( states ) );
		return;
	}
	if( GetBlendSpace().IsSet() )
	{
		return;
	}
	SetSelection( GetGraph().GetNodes() );
}

void EditorSession::ClearSelection()
{
	ClearAllSelections();
}

const std::optional<cmf::AnimationSocketRef>& EditorSession::GetSelectedEdge() const
{
	return m_selectedEdge;
}

void EditorSession::SelectEdge( cmf::AnimationSocketRef input )
{
	m_selection.clear();
	m_selectedSignal.reset();
	m_selectedEdge = input;
}

uint32_t EditorSession::GetStateCount() const
{
	const auto stateMachine = GetStateMachine();
	if( !stateMachine.IsSet() )
	{
		return 0;
	}
	return static_cast<uint32_t>( GetGraph().GetSettings<cmf::AnimationStateMachineSettings>( stateMachine )->stateNames.size() );
}

const std::vector<uint32_t>& EditorSession::GetSelectedStates() const
{
	return m_selectedStates;
}

bool EditorSession::IsStateSelected( uint32_t state ) const
{
	return std::find( m_selectedStates.begin(), m_selectedStates.end(), state ) != m_selectedStates.end();
}

void EditorSession::SelectState( uint32_t state, bool add )
{
	m_selectedTransition.reset();
	m_selectedSignal.reset();
	if( !add )
	{
		m_selectedStates.clear();
	}
	if( state < GetStateCount() && !IsStateSelected( state ) )
	{
		m_selectedStates.push_back( state );
	}
}

void EditorSession::DeselectState( uint32_t state )
{
	m_selectedStates.erase( std::remove( m_selectedStates.begin(), m_selectedStates.end(), state ), m_selectedStates.end() );
}

void EditorSession::SetSelectedStates( std::vector<uint32_t> states )
{
	m_selectedTransition.reset();
	m_selectedSignal.reset();
	const auto count = GetStateCount();
	states.erase( std::remove_if( states.begin(), states.end(), [count]( uint32_t state ) { return state >= count; } ), states.end() );
	m_selectedStates = std::move( states );
}

const std::optional<uint32_t>& EditorSession::GetSelectedTransition() const
{
	return m_selectedTransition;
}

void EditorSession::SelectTransition( uint32_t transition )
{
	m_selectedStates.clear();
	m_selectedSignal.reset();
	m_selectedTransition = transition;
}

const std::optional<uint32_t>& EditorSession::GetSelectedBlendSpaceEntry() const
{
	return m_selectedBlendSpaceEntry;
}

void EditorSession::SelectBlendSpaceEntry( std::optional<uint32_t> entry )
{
	const auto blend = GetBlendSpace();
	if( entry && ( !blend.IsSet() || *entry >= GetBlendSpaceEntryCount() ) )
	{
		entry.reset();
	}
	if( entry )
	{
		m_selectedSignal.reset();
	}
	m_selectedBlendSpaceEntry = entry;
}

const std::optional<uint32_t>& EditorSession::GetSelectedSignal() const
{
	return m_selectedSignal;
}

void EditorSession::SelectSignal( std::optional<uint32_t> signal )
{
	ClearAllSelections();
	if( signal && *signal < m_document->GetNetwork().GetSignals().size() )
	{
		m_selectedSignal = signal;
	}
}

uint32_t EditorSession::AddSignal( const std::string& name )
{
	const ScopedEdit edit( *this );
	cmf::AnimationSignal signal;
	signal.name = name;
	const auto index = m_document->GetNetwork().AddSignal( signal );
	if( index != cmf::AnimationNetworkBuilder::INVALID_SIGNAL )
	{
		SelectSignal( index );
	}
	return index;
}

bool EditorSession::RemoveSignal( uint32_t signal )
{
	const ScopedEdit edit( *this );
	if( !m_document->GetNetwork().RemoveSignal( signal ) )
	{
		return false;
	}
	if( m_selectedSignal && *m_selectedSignal >= signal )
	{
		m_selectedSignal = *m_selectedSignal == signal ? std::nullopt : std::optional<uint32_t>( *m_selectedSignal - 1 );
	}
	return true;
}

void EditorSession::ClearAllSelections()
{
	m_selection.clear();
	m_selectedEdge.reset();
	m_selectedStates.clear();
	m_selectedTransition.reset();
	m_selectedBlendSpaceEntry.reset();
	m_selectedSignal.reset();
}

Snapshot EditorSession::Capture()
{
	Snapshot snapshot;
	snapshot.document = m_document->Serialize();
	snapshot.graphPath = m_document->LocatePath( m_graphPath );
	const auto& graph = GetGraph();
	for( const auto id : m_selection )
	{
		if( const auto location = m_document->Locate( graph, id ) )
		{
			snapshot.selection.push_back( *location );
		}
	}
	snapshot.selectedStates = m_selectedStates;
	snapshot.selectedTransition = m_selectedTransition;
	snapshot.selectedSignal = m_selectedSignal;
	return snapshot;
}

void EditorSession::Restore( const Snapshot& snapshot )
{
	// Views and the export path are not part of the edit history: keep the current ones
	const auto exportPath = m_document->GetExportPath();
	std::vector<GraphView> views;
	std::vector<std::tuple<size_t, size_t, GraphView>> stateMachineViews;
	const auto& network = m_document->GetNetwork();
	const auto previousLayout = network.GetLayout();
	for( size_t g = 0; g < previousLayout.size(); ++g )
	{
		const auto& graph = *previousLayout[g].graph;
		views.push_back( m_document->GetView( graph ) );
		for( size_t n = 0; n < previousLayout[g].nodes.size(); ++n )
		{
			if( graph.GetSettings<cmf::AnimationStateMachineSettings>( previousLayout[g].nodes[n] ) != nullptr )
			{
				stateMachineViews.emplace_back( g, n, m_document->GetStateMachineView( graph, previousLayout[g].nodes[n] ) );
			}
		}
	}
	// The shown pose is found again by location, like the open graph
	std::vector<PathLocation> shownPath;
	std::optional<NodeLocation> shownNode;
	if( m_shownPose )
	{
		shownPath = m_document->LocatePath( m_shownPose->graph );
		const auto* graph = m_document->FindGraph( m_shownPose->graph );
		shownNode = graph != nullptr && shownPath.size() == m_shownPose->graph.size() ? m_document->Locate( *graph, m_shownPose->output.node ) : std::nullopt;
	}
	std::string error;
	if( !m_document->Deserialize( snapshot.document, error ) )
	{
		return;
	}
	if( m_shownPose )
	{
		const auto socket = m_shownPose->output.socket;
		m_shownPose.reset();
		auto path = shownNode ? m_document->FindPath( shownPath ) : GraphPath{};
		const auto [graph, node] = shownNode ? m_document->Find( *shownNode ) : std::pair<cmf::AnimationGraphBuilder*, cmf::AnimationNodeId>{};
		if( graph != nullptr && path.size() == shownPath.size() && graph == m_document->FindGraph( path ) )
		{
			m_shownPose = ShownPose{ std::move( path ), { node, socket } };
		}
	}
	m_document->SetExportPath( exportPath );
	const auto layout = network.GetLayout();
	for( size_t i = 0; i < layout.size() && i < views.size(); ++i )
	{
		m_document->SetView( *layout[i].graph, views[i] );
	}
	for( const auto& [g, n, view] : stateMachineViews )
	{
		if( g < layout.size() && n < layout[g].nodes.size() )
		{
			m_document->SetStateMachineView( *layout[g].graph, layout[g].nodes[n], view );
		}
	}
	m_graphPath = m_document->FindPath( snapshot.graphPath );
	ClearAllSelections();
	for( const auto& location : snapshot.selection )
	{
		const auto [graph, id] = m_document->Find( location );
		if( graph == &GetGraph() )
		{
			m_selection.push_back( id );
		}
	}
	SetSelectedStates( snapshot.selectedStates );
	const auto stateMachine = GetStateMachine();
	if( snapshot.selectedTransition && stateMachine.IsSet() && *snapshot.selectedTransition < GetGraph().GetSettings<cmf::AnimationStateMachineSettings>( stateMachine )->transitions.size() )
	{
		m_selectedTransition = snapshot.selectedTransition;
	}
	if( snapshot.selectedSignal )
	{
		SelectSignal( snapshot.selectedSignal );
	}
}

const std::optional<ShownPose>& EditorSession::GetShownPose() const
{
	return m_shownPose;
}

void EditorSession::ShowPose( ShownPose pose )
{
	m_shownPose = std::move( pose );
}

void EditorSession::HidePose()
{
	m_shownPose.reset();
}

void EditorSession::BeginEdit()
{
	if( m_editDepth++ == 0 )
	{
		m_editStart = Capture();
		m_editStartRevision = m_document->GetRevision();
	}
}

void EditorSession::EndEdit()
{
	if( m_editDepth == 0 )
	{
		return;
	}
	if( --m_editDepth == 0 && m_document->GetRevision() != m_editStartRevision )
	{
		m_history.Push( std::move( m_editStart ) );
		m_editStart = {};
	}
}

void EditorSession::CancelEdit()
{
	if( m_editDepth == 0 )
	{
		return;
	}
	m_editDepth = 0;
	if( m_document->GetRevision() != m_editStartRevision )
	{
		Restore( m_editStart );
	}
	m_editStart = {};
}

bool EditorSession::IsEditing() const
{
	return m_editDepth > 0;
}

bool EditorSession::CanUndo() const
{
	return m_history.CanUndo() && m_editDepth == 0;
}

bool EditorSession::CanRedo() const
{
	return m_history.CanRedo() && m_editDepth == 0;
}

bool EditorSession::Undo()
{
	if( !CanUndo() )
	{
		return false;
	}
	const auto snapshot = m_history.Undo( Capture() );
	Restore( *snapshot );
	return true;
}

bool EditorSession::Redo()
{
	if( !CanRedo() )
	{
		return false;
	}
	const auto snapshot = m_history.Redo( Capture() );
	Restore( *snapshot );
	return true;
}

bool EditorSession::CanEdit() const
{
	return !m_document->IsLocked();
}

cmf::AnimationNodeId EditorSession::AddNode( cmf::AnimationNodeType type, Vec2 position )
{
	if( !CanEdit() || GetBlendSpace().IsSet() )
	{
		return {};
	}
	const ScopedEdit edit( *this );
	auto& graph = GetGraph();
	const auto id = graph.AddNode( type );
	if( id.IsSet() )
	{
		if( type == cmf::AnimationNodeType::RuntimeAnimation )
		{
			// Names must be unique in the network
			graph.SetRuntimeAnimationName( id, MakeUniqueRuntimeAnimationName( m_document->GetNetwork() ) );
		}
		m_document->SetNodePosition( graph, id, position );
		Select( id );
	}
	return id;
}

void EditorSession::DeleteSelection()
{
	if( !CanEdit() )
	{
		return;
	}
	const ScopedEdit edit( *this );
	if( m_selectedSignal )
	{
		RemoveSignal( *m_selectedSignal );
		return;
	}
	if( GetStateMachine().IsSet() )
	{
		DeleteStateSelection();
		return;
	}
	if( GetBlendSpace().IsSet() )
	{
		if( m_selectedBlendSpaceEntry )
		{
			RemoveBlendSpaceEntry( *m_selectedBlendSpaceEntry );
		}
		return;
	}
	auto& graph = GetGraph();
	if( m_selectedEdge )
	{
		graph.Disconnect( *m_selectedEdge );
		m_selectedEdge.reset();
	}
	for( const auto id : m_selection )
	{
		graph.RemoveNode( id );
	}
	m_selection.clear();
}

void EditorSession::MoveNodes( const std::vector<cmf::AnimationNodeId>& nodes, Vec2 offset )
{
	if( !CanEdit() )
	{
		return;
	}
	const ScopedEdit edit( *this );
	const auto& graph = GetGraph();
	for( const auto id : nodes )
	{
		const auto position = m_document->GetNodePosition( graph, id ).value_or( Vec2{} );
		m_document->SetNodePosition( graph, id, { position.x + offset.x, position.y + offset.y } );
	}
}

cmf::ValidationResult EditorSession::Connect( cmf::AnimationSocketRef from, cmf::AnimationSocketRef to )
{
	if( !CanEdit() )
	{
		return { false, "The network can't be edited without a skeleton" };
	}
	BeginEdit();
	auto& graph = GetGraph();
	graph.Disconnect( to );
	auto result = graph.Connect( from, to );
	if( !result )
	{
		// Keep the previous connection of the input
		CancelEdit();
		return result;
	}
	EndEdit();
	return result;
}

bool EditorSession::Disconnect( cmf::AnimationSocketRef to )
{
	if( !CanEdit() )
	{
		return false;
	}
	const ScopedEdit edit( *this );
	if( m_selectedEdge && *m_selectedEdge == to )
	{
		m_selectedEdge.reset();
	}
	return GetGraph().Disconnect( to );
}

std::string EditorSession::CopySelection() const
{
	if( m_selection.empty() || GetStateMachine().IsSet() || GetBlendSpace().IsSet() )
	{
		return {};
	}
	return CopyNodes( *m_document, GetGraph(), m_selection );
}

std::string EditorSession::CutSelection()
{
	auto text = CopySelection();
	if( !text.empty() )
	{
		DeleteSelection();
	}
	return text;
}

PasteResult EditorSession::Paste( std::string_view text, Vec2 origin )
{
	if( !CanEdit() )
	{
		PasteResult result;
		result.error = "The network can't be edited without a skeleton";
		return result;
	}
	if( GetStateMachine().IsSet() )
	{
		PasteResult result;
		result.error = "Nodes can't be pasted into a state machine; open a state to paste them into its graph";
		return result;
	}
	if( GetBlendSpace().IsSet() )
	{
		PasteResult result;
		result.error = "Nodes can't be pasted into a Blend1D node; leave it to paste them into its graph";
		return result;
	}
	BeginEdit();
	auto result = PasteNodes( *m_document, GetGraph(), text, origin );
	if( !result.error.empty() )
	{
		CancelEdit();
		return result;
	}
	EndEdit();
	SetSelection( result.nodes );
	return result;
}

void EditorSession::AutoLayout()
{
	if( !CanEdit() || GetBlendSpace().IsSet() )
	{
		return;
	}
	const ScopedEdit edit( *this );
	const auto stateMachine = GetStateMachine();
	if( stateMachine.IsSet() )
	{
		m_document->AutoLayoutStates( GetGraph(), stateMachine );
		return;
	}
	m_document->AutoLayout( GetGraph() );
}

void EditorSession::DeleteStateSelection()
{
	auto& graph = GetGraph();
	const auto stateMachine = GetStateMachine();
	if( m_selectedTransition )
	{
		static_cast<void>( graph.RemoveTransition( stateMachine, *m_selectedTransition ) );
		m_selectedTransition.reset();
	}
	// Remove from the last state, so that the indices of the remaining selected states don't shift
	auto states = m_selectedStates;
	std::sort( states.begin(), states.end(), std::greater<>() );
	for( const auto state : states )
	{
		static_cast<void>( graph.RemoveState( stateMachine, state ) );
	}
	m_selectedStates.clear();
}

uint32_t EditorSession::AddState( Vec2 position )
{
	const auto stateMachine = GetStateMachine();
	if( !CanEdit() || !stateMachine.IsSet() )
	{
		return NO_STATE;
	}
	const ScopedEdit edit( *this );
	auto& graph = GetGraph();
	const auto& names = graph.GetSettings<cmf::AnimationStateMachineSettings>( stateMachine )->stateNames;
	std::string name;
	for( size_t number = names.size() + 1;; ++number )
	{
		name = "State " + std::to_string( number );
		if( std::find( names.begin(), names.end(), name ) == names.end() )
		{
			break;
		}
	}
	const auto state = graph.AddState( stateMachine, name );
	if( state == cmf::AnimationGraphBuilder::INVALID_INDEX )
	{
		return NO_STATE;
	}
	// A new state starts with an Output node, like a new document
	auto& stateGraph = *graph.GetStateGraph( stateMachine, state );
	m_document->SetNodePosition( stateGraph, stateGraph.AddNode( cmf::AnimationNodeType::Output ), {} );
	m_document->SetStatePosition( stateGraph, position );
	SelectState( state );
	return state;
}

void EditorSession::MoveStates( const std::vector<uint32_t>& states, Vec2 offset )
{
	const auto stateMachine = GetStateMachine();
	if( !CanEdit() || !stateMachine.IsSet() )
	{
		return;
	}
	const ScopedEdit edit( *this );
	const auto& graph = GetGraph();
	for( const auto state : states )
	{
		if( const auto* stateGraph = graph.GetStateGraph( stateMachine, state ) )
		{
			const auto position = m_document->GetStatePosition( *stateGraph ).value_or( Vec2{} );
			m_document->SetStatePosition( *stateGraph, { position.x + offset.x, position.y + offset.y } );
		}
	}
}

uint32_t EditorSession::AddTransition( uint32_t from, uint32_t to )
{
	const auto stateMachine = GetStateMachine();
	if( !CanEdit() || !stateMachine.IsSet() )
	{
		return NO_STATE;
	}
	const ScopedEdit edit( *this );
	cmf::AnimationTransition transition;
	transition.fromState = from;
	transition.toState = to;
	const auto index = GetGraph().AddTransition( stateMachine, transition );
	if( index == cmf::AnimationGraphBuilder::INVALID_INDEX )
	{
		return NO_STATE;
	}
	SelectTransition( index );
	return index;
}

bool EditorSession::SetStartState( uint32_t state )
{
	const auto stateMachine = GetStateMachine();
	if( !CanEdit() || !stateMachine.IsSet() )
	{
		return false;
	}
	const ScopedEdit edit( *this );
	return static_cast<bool>( GetGraph().SetStartState( stateMachine, state ) );
}

void EditorSession::AddBlendSpaceEntries( const std::vector<std::string>& assetPaths )
{
	const auto blend = GetBlendSpace();
	if( !CanEdit() || !blend.IsSet() || assetPaths.empty() )
	{
		return;
	}
	const ScopedEdit edit( *this );
	uint32_t count = 0;
	const bool added = ModifyBlendSpace( GetGraph(), blend, [&assetPaths, &count]( auto& settings ) {
		AddEntries( settings, assetPaths );
		count = static_cast<uint32_t>( settings.entries.size() );
		return true;
	} );
	if( added )
	{
		SelectBlendSpaceEntry( count - 1 );
	}
}

bool EditorSession::RemoveBlendSpaceEntry( uint32_t entry )
{
	const auto blend = GetBlendSpace();
	if( !CanEdit() || !blend.IsSet() || entry >= GetBlendSpaceEntryCount() )
	{
		return false;
	}
	const ScopedEdit edit( *this );
	if( m_selectedBlendSpaceEntry && *m_selectedBlendSpaceEntry >= entry )
	{
		// The selection follows the animations that shift down; the removed one is deselected
		m_selectedBlendSpaceEntry = *m_selectedBlendSpaceEntry == entry ? std::nullopt : std::optional<uint32_t>( *m_selectedBlendSpaceEntry - 1 );
	}
	return ModifyBlendSpace( GetGraph(), blend, [entry]( auto& settings ) {
		settings.entries.erase( settings.entries.begin() + entry );
		return true;
	} );
}

bool EditorSession::SetBlendSpaceEntryPosition( uint32_t entry, float x, float y )
{
	const auto blend = GetBlendSpace();
	if( !CanEdit() || !blend.IsSet() || entry >= GetBlendSpaceEntryCount() )
	{
		return false;
	}
	// Positions that don't change are not set, so they don't count as an edit
	const auto setPosition = [entry, x, y]( auto& settings ) {
		auto& target = settings.entries[entry];
		const bool changed = target.x != x || GetY( target ) != y;
		target.x = x;
		SetY( target, y );
		return changed;
	};
	const ScopedEdit edit( *this );
	ModifyBlendSpace( GetGraph(), blend, setPosition );
	return true;
}

uint32_t EditorSession::GetBlendSpaceEntryCount() const
{
	const auto blend = GetBlendSpace();
	if( !blend.IsSet() )
	{
		return 0;
	}
	uint32_t count = 0;
	VisitBlendSpace( GetGraph(), blend, [&count]( const auto& settings ) { count = static_cast<uint32_t>( settings.entries.size() ); } );
	return count;
}
}
