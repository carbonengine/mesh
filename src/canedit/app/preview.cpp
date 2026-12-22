// Copyright © 2026 CCP ehf.

#include "preview.h"

#include <cmf/utils.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace canedit
{
namespace
{

/** Copies the names and types of the scalar curves of a network or an instance, and finds the MorphTarget curves. */
template <typename Source>
void CopyScalarCurves( const Source& source, std::vector<std::string>& names, std::vector<cmf::AnimationChannelTargetType>& types, std::vector<std::string>& morphTargetNames, std::vector<uint32_t>& morphTargetIndices )
{
	names.clear();
	types.clear();
	morphTargetNames.clear();
	morphTargetIndices.clear();
	for( uint32_t i = 0; i < source.GetScalarCurveCount(); ++i )
	{
		names.emplace_back( source.GetScalarCurveName( i ) );
		types.push_back( source.GetScalarCurveType( i ) );
		if( types.back() == cmf::AnimationChannelTargetType::MorphTarget )
		{
			morphTargetNames.push_back( names.back() );
			morphTargetIndices.push_back( i );
		}
	}
}

/** Seconds without changes before the preview network is rebuilt. */
constexpr double REBUILD_DELAY = 0.1;
/** Step of the frame buttons in seconds. */
constexpr float FRAME_STEP = 1.f / 30.f;
constexpr float MAX_SPEED = 4.f;
constexpr float MIN_TIMELINE_LENGTH = 1.f;
constexpr float MAX_TIMELINE_LENGTH = 600.f;
/** Widths of the speed and length fields, in font sizes. */
constexpr float SPEED_FIELD_WIDTH = 6.f;
constexpr float LENGTH_FIELD_WIDTH = 5.f;
/** Largest time step used when the playhead is moved, so that sampling stays accurate. */
constexpr float SEEK_STEP = 1.f / 60.f;
/** Size of the text buffer of a scalar curve value. */
constexpr size_t WEIGHT_TEXT_SIZE = 32;
/** Number of events kept in the event log. */
constexpr size_t MAX_LOGGED_EVENTS = 500;
/** Size of the text buffer of a logged event time. */
constexpr size_t TIME_TEXT_SIZE = 32;

/** Formats a number for the event log. */
std::string FormatNumber( float value )
{
	std::array<char, TIME_TEXT_SIZE> text = {};
	std::snprintf( text.data(), text.size(), "%g", static_cast<double>( value ) ); // NOLINT(cppcoreguidelines-pro-type-vararg): formatting a number
	return text.data();
}

/** Returns the label of a kind of logged event, padded to the same width. */
const char* GetEventLabel( char kind )
{
	switch( kind )
	{
	case 'M':
		return "marker";
	case 'B':
		return "begin ";
	default:
		return "end   ";
	}
}

constexpr float HALF = 0.5f;
/** Distance in pixels within which hovering the time slider shows an event tick. */
constexpr float TICK_HOVER_DISTANCE = 3.f;
/** Number of events listed in the tooltip of the time slider. */
constexpr size_t MAX_TOOLTIP_EVENTS = 10;
constexpr ImU32 MARKER_COLOR = IM_COL32( 250, 190, 80, 255 );
constexpr ImU32 RANGE_BEGIN_COLOR = IM_COL32( 110, 200, 110, 255 );
constexpr ImU32 RANGE_END_COLOR = IM_COL32( 230, 110, 100, 255 );

/** Returns the color of a kind of logged event, in the event log and on the time line. */
ImU32 GetEventColor( char kind )
{
	switch( kind )
	{
	case 'M':
		return MARKER_COLOR;
	case 'B':
		return RANGE_BEGIN_COLOR;
	default:
		return RANGE_END_COLOR;
	}
}

/** Describes the arguments of a marker or range for the event log. */
std::string DescribeEvent( std::string_view name, std::string_view stringArgument, float numericArgument )
{
	std::string text( name );
	// Arguments are only shown when they are set
	if( !stringArgument.empty() )
	{
		text += "  \"" + std::string( stringArgument ) + "\"";
	}
	if( numericArgument != 0.f )
	{
		text += "  " + FormatNumber( numericArgument );
	}
	return text;
}

}

PreviewController::PreviewController( std::shared_ptr<Renderer> renderer, editorcommon::FileAssetLoader& loader ) :
	m_loader( &loader ),
	m_scene( std::move( renderer ) ),
	m_network( loader ),
	m_posePreview( loader )
{
}

PreviewController::~PreviewController() = default;

void PreviewController::BeginFrame()
{
	m_scene.BeginFrame();
}

void PreviewController::Reload()
{
	m_scene.Clear();
	m_instance.reset();
	m_debugView = {};
	m_network.Load( {} );
	m_builtGeneration = 0;
	m_seenGeneration = 0;
	m_posePreview.Clear();
	m_previewPose.reset();
	m_networkPose.reset();
}

void PreviewController::UpdateModel( Document& document )
{
	const auto& builder = document.GetNetwork();
	const auto& meshes = document.GetPreviewMeshes();
	const bool isMesh = !meshes.empty();
	auto references = meshes;
	if( !isMesh && !builder.GetSkeletonPath().empty() )
	{
		references.push_back( builder.GetSkeletonPath() );
	}
	if( references == m_scene.GetReferences() && isMesh == m_modelIsMesh && ( m_scene.GetModelCount() > 0 || !m_scene.GetErrors().empty() || references.empty() ) )
	{
		return;
	}
	if( !isMesh && builder.HasPendingAssets() )
	{
		return;
	}
	m_modelIsMesh = isMesh;
	m_scene.LoadModels( std::move( references ), isMesh ? "Preview mesh: " : "Skeleton: ", [this, &builder]( const std::string& reference, std::string& error ) { return LoadModel( builder, reference, error ); } );
}

std::shared_ptr<CmfContent> PreviewController::LoadModel( const cmf::AnimationNetworkBuilder& builder, const std::string& reference, std::string& error ) const
{
	std::shared_ptr<CmfContent> content;
	if( const auto* embedded = builder.GetEmbeddedAsset( reference ) )
	{
		content = editorcommon::PreviewScene::MakeContent( *embedded, reference );
	}
	else
	{
		const auto file = m_loader->LoadUnmanaged( reference, error );
		if( !file )
		{
			return nullptr;
		}
		content = editorcommon::PreviewScene::MakeContent( file->GetBytes(), reference );
	}
	if( !content )
	{
		error = "'" + reference + "' is not a valid CMF file";
	}
	return content;
}

void PreviewController::StartInstance()
{
	m_instance.reset();
	m_debugView = {};
	++m_replayCount;
	m_time = 0.f;
	m_signals.clear();
	if( !m_network.IsReady() )
	{
		return;
	}
	m_instance = std::make_unique<cmf::AnimationNetworkInstance>( m_network );
	m_debugView = m_instance->GetDebugView();
	m_instance->AddMarkerListener( [this]( const cmf::AnimationMarkerEvent& event ) {
		LogEvent( 'M', DescribeEvent( event.name, event.stringArgument, event.numericArgument ) + "  (weight " + FormatNumber( event.weight ) + ")" );
	} );
	m_instance->AddRangeBeginListener( [this]( const cmf::AnimationMarkerRangeEvent& event ) { LogEvent( 'B', DescribeEvent( event.name, event.stringArgument, event.numericArgument ) ); } );
	m_instance->AddRangeEndListener( [this]( const cmf::AnimationMarkerRangeEvent& event ) { LogEvent( 'E', DescribeEvent( event.name, event.stringArgument, event.numericArgument ) ); } );
	m_hasMarkers = false;
	if( const auto* data = m_network.GetData() )
	{
		for( uint32_t i = 0; i < data->assets.size() && !m_hasMarkers; ++i )
		{
			m_hasMarkers = m_network.GetAssetMarkers( i ) != nullptr;
		}
	}
	CopyScalarCurves( m_network, m_curveNames, m_curveTypes, m_morphTargetNames, m_morphTargetIndices );
	for( uint32_t i = 0; i < m_network.GetSignalCount(); ++i )
	{
		SignalDescription signal{ std::string( m_network.GetSignalName( i ) ), {} };
		for( uint32_t a = 0; a < m_network.GetSignalArgumentCount( i ); ++a )
		{
			signal.argumentNames.emplace_back( m_network.GetSignalArgumentName( i, a ) );
		}
		m_signals.push_back( std::move( signal ) );
	}
	for( const auto& [name, value] : m_parameterValues )
	{
		const auto index = m_instance->FindParameter( name );
		if( index != cmf::AnimationNetworkInstance::INVALID_PARAMETER )
		{
			m_instance->SetParameter( index, value );
		}
	}
}

void PreviewController::SeekTo( float time )
{
	if( time < m_time || !m_instance )
	{
		// The network only plays forward, so going back starts over
		StartInstance();
	}
	if( !m_instance )
	{
		m_time = time;
		return;
	}
	// Seeking replays the network; the events it reports were not played
	++m_replayCount;
	m_muteEvents = true;
	while( m_time < time )
	{
		const auto step = std::min( SEEK_STEP, time - m_time );
		m_instance->Update( step );
		m_time += step;
	}
	m_muteEvents = false;
}

void PreviewController::LogEvent( char kind, std::string text )
{
	if( m_muteEvents )
	{
		return;
	}
	m_hasMarkers = true;
	if( m_events.size() == MAX_LOGGED_EVENTS )
	{
		m_events.erase( m_events.begin() );
	}
	m_events.push_back( { m_time, kind, std::move( text ) } );
}

void PreviewController::UpdatePosePreview( const Document& document, const std::optional<ShownPose>& shownPose )
{
	if( !shownPose )
	{
		if( m_previewPose )
		{
			m_posePreview.Clear();
			m_previewPose.reset();
		}
		return;
	}
	// Built right away, unlike the runtime network, so that the canvases always show which nodes contribute
	const auto generation = document.GetNetwork().GetGeneration();
	if( m_previewPose == shownPose && m_previewGeneration == generation )
	{
		return;
	}
	m_previewPose = shownPose;
	m_previewGeneration = generation;
	// A shown pose that can't be built shows the network output; the application stops showing invalid poses
	static_cast<void>( m_posePreview.Build( document, *shownPose ) );
}

void PreviewController::UpdateNetwork( Document& document, const std::optional<ShownPose>& shownPose )
{
	const auto& builder = document.GetNetwork();
	const auto generation = builder.GetGeneration();
	if( generation != m_seenGeneration )
	{
		m_seenGeneration = generation;
		m_changeTime = ImGui::GetTime();
	}
	// Showing another pose rebuilds right away; edits wait until they pause
	const bool poseChanged = shownPose != m_networkPose;
	if( ( !poseChanged && ( generation == m_builtGeneration || ImGui::GetTime() - m_changeTime < REBUILD_DELAY ) ) || builder.HasPendingAssets() )
	{
		return;
	}
	m_builtGeneration = generation;
	m_networkPose = shownPose;
	m_instance.reset();
	m_debugView = {};
	m_signals.clear();
	const auto& source = shownPose && m_posePreview.IsBuilt() ? m_posePreview.GetNetwork() : builder;
	// A network that can't be saved, for example because an embedded animation is missing, shows the rest pose
	std::vector<uint8_t> file;
	if( !source.Save( file ) || !m_network.Load( std::move( file ) ) )
	{
		return;
	}
	// Continue at the same time with the same parameter values
	const auto time = m_time;
	StartInstance();
	SeekTo( time );
}

void PreviewController::ApplyPose( const cmf::AnimationNetworkBuilder& builder )
{
	if( m_scene.GetModelCount() == 0 )
	{
		return;
	}
	const float* morphTargetWeights = nullptr;
	if( m_instance && m_instance->IsValid() && m_instance->Evaluate() )
	{
		m_instance->GetPose( m_pose );
		// Runtime animations can add scalar curves to the instance
		if( m_instance->GetScalarCurveCount() != m_curveNames.size() )
		{
			CopyScalarCurves( *m_instance, m_curveNames, m_curveTypes, m_morphTargetNames, m_morphTargetIndices );
		}
		if( const auto* values = m_instance->GetScalarCurveValues() )
		{
			m_morphTargetWeights.resize( m_morphTargetIndices.size() );
			for( size_t i = 0; i < m_morphTargetIndices.size(); ++i )
			{
				m_morphTargetWeights[i] = values[m_morphTargetIndices[i]];
			}
			morphTargetWeights = m_morphTargetWeights.data();
		}
	}
	else if( const auto* skeleton = builder.GetSkeleton() )
	{
		// Networks that can't be evaluated show the bind pose
		cmf::RestPose( m_pose, *skeleton );
	}
	else
	{
		m_pose = {};
	}
	// Every model is bound to the network skeleton by bone names, so all of them take the same pose. Morph targets are
	// bound to the MorphTarget curves by name; the others, and all of them without an evaluated pose, have weight 0.
	m_scene.ApplyPose( m_pose, m_morphTargetNames, morphTargetWeights );
}

void PreviewController::Update( float deltaTime, Document& document, const std::optional<ShownPose>& shownPose )
{
	UpdateModel( document );
	UpdatePosePreview( document, shownPose );
	UpdateNetwork( document, shownPose );
	if( m_instance && !m_instance->IsValid() )
	{
		m_instance.reset();
		m_debugView = {};
	}
	if( m_playing && m_instance )
	{
		const auto step = deltaTime * m_speed;
		// Events are logged at the time they are reported
		m_time += step;
		m_instance->Update( step );
		m_timelineLength = std::max( m_timelineLength, m_time );
	}
	else if( m_instance )
	{
		// Parameters and signals take effect in Update: apply them while paused without advancing time
		m_instance->Update( 0.f );
	}
	KeepChangedParameters();
	ApplyPose( document.GetNetwork() );
	m_scene.Update( deltaTime );
}

void PreviewController::PrePass()
{
	m_scene.PrePass();
}

void PreviewController::Render()
{
	m_scene.Render();
}

void PreviewController::DrawViewport()
{
	std::vector<editorcommon::OverlayMessage> messages;
	if( !m_network.IsReady() )
	{
		messages.push_back( { IM_COL32( 255, 190, 90, 255 ), "Network can't be evaluated, showing the bind pose" } );
	}
	if( m_scene.GetReferences().empty() )
	{
		messages.push_back( { IM_COL32( 200, 200, 200, 255 ), "Set a skeleton or preview mesh to see the network" } );
	}
	m_scene.DrawViewport( messages );
}

void PreviewController::DrawTimeline()
{
	const bool ready = m_instance != nullptr;
	ImGui::BeginDisabled( !ready );
	if( ImGui::Button( m_playing ? "Pause" : "Play" ) || ( ImGui::IsKeyPressed( ImGuiKey_Space ) && !ImGui::GetIO().WantTextInput && ImGui::IsWindowHovered() ) )
	{
		m_playing = !m_playing;
	}
	ImGui::SameLine();
	if( ImGui::Button( "<" ) )
	{
		m_playing = false;
		SeekTo( std::max( 0.f, m_time - FRAME_STEP ) );
	}
	ImGui::SameLine();
	if( ImGui::Button( ">" ) )
	{
		m_playing = false;
		SeekTo( m_time + FRAME_STEP );
	}
	ImGui::SameLine();
	if( ImGui::Button( "Restart" ) )
	{
		SeekTo( 0.f );
	}
	ImGui::SameLine();
	ImGui::SetNextItemWidth( ImGui::GetFontSize() * SPEED_FIELD_WIDTH );
	ImGui::SliderFloat( "Speed", &m_speed, 0.f, MAX_SPEED, "%.2fx" );
	ImGui::SameLine();
	ImGui::SetNextItemWidth( ImGui::GetFontSize() * LENGTH_FIELD_WIDTH );
	ImGui::DragFloat( "Length", &m_timelineLength, 1.f, MIN_TIMELINE_LENGTH, MAX_TIMELINE_LENGTH, "%.0f s" );
	ImGui::SameLine();
	ImGui::SetNextItemWidth( -1.f );
	float time = m_time;
	const float maxTime = std::max( m_timelineLength, m_time );
	if( ImGui::SliderFloat( "##time", &time, 0.f, maxTime, "%.2f s" ) )
	{
		m_playing = false;
		SeekTo( std::max( 0.f, time ) );
	}
	DrawEventTicks( ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), maxTime );
	ImGui::EndDisabled();
}

void PreviewController::DrawEventTicks( const ImVec2& min, const ImVec2& max, float maxTime ) const
{
	if( m_events.empty() || !( maxTime > 0.f ) )
	{
		return;
	}
	// The slider maps its range to the track between the centers of the grab at its ends
	const float inset = ImGui::GetStyle().FramePadding.x + ImGui::GetStyle().GrabMinSize * HALF;
	const float left = min.x + inset;
	const float width = std::max( max.x - min.x - inset * 2.f, 1.f );
	auto& drawList = *ImGui::GetWindowDrawList();
	const bool hovered = ImGui::IsItemHovered();
	const float mouseX = ImGui::GetIO().MousePos.x;
	size_t hoveredCount = 0;
	for( const auto& event : m_events )
	{
		if( !IsShown( event.kind ) || event.time > maxTime )
		{
			continue;
		}
		const float x = left + event.time / maxTime * width;
		drawList.AddLine( { x, min.y }, { x, max.y }, GetEventColor( event.kind ) );
		if( !hovered || std::abs( mouseX - x ) > TICK_HOVER_DISTANCE )
		{
			continue;
		}
		// Events close to the mouse are listed in one tooltip; several often happen at the same time
		if( hoveredCount == 0 )
		{
			ImGui::BeginTooltip();
		}
		if( hoveredCount < MAX_TOOLTIP_EVENTS )
		{
			ImGui::Text( "%.3f s ", static_cast<double>( event.time ) ); // NOLINT(cppcoreguidelines-pro-type-vararg): ImGui formats text
			ImGui::SameLine( 0.f, 0.f );
			ImGui::TextColored( ImGui::ColorConvertU32ToFloat4( GetEventColor( event.kind ) ), " %s ", GetEventLabel( event.kind ) ); // NOLINT(cppcoreguidelines-pro-type-vararg): ImGui formats text
			ImGui::SameLine( 0.f, 0.f );
			ImGui::Text( " %s", event.text.c_str() ); // NOLINT(cppcoreguidelines-pro-type-vararg): ImGui formats text
		}
		++hoveredCount;
	}
	if( hoveredCount > 0 )
	{
		if( hoveredCount > MAX_TOOLTIP_EVENTS )
		{
			ImGui::TextDisabled( "and %zu more", hoveredCount - MAX_TOOLTIP_EVENTS ); // NOLINT(cppcoreguidelines-pro-type-vararg): ImGui formats text
		}
		ImGui::EndTooltip();
	}
}

bool PreviewController::IsShown( char kind ) const
{
	return ( kind == 'M' && m_showMarkers ) || ( kind == 'B' && m_showRangeBegins ) || ( kind == 'E' && m_showRangeEnds );
}

bool PreviewController::IsNetworkReady() const
{
	return m_network.IsReady();
}

bool PreviewController::IsShowingPose() const
{
	return m_previewPose.has_value() && m_posePreview.IsBuilt();
}

std::optional<NodeLocation> PreviewController::Locate( const Document& document, const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node ) const
{
	if( !m_networkPose )
	{
		return document.LocateExported( graph, node );
	}
	// The network of the shown pose is built again as soon as the network changes; the queries reject locations once
	// the network changed since the runtime network was built
	if( m_previewPose != m_networkPose || !m_posePreview.IsBuilt() )
	{
		return std::nullopt;
	}
	return m_posePreview.LocateExported( graph, node );
}

bool PreviewController::IsNodeShown( const Document& document, const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node ) const
{
	return IsShowingPose() ? m_posePreview.IsNodeUsed( graph, node ) : document.IsNodeUsed( graph, node );
}

bool PreviewController::IsStateShown( const Document& document, const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, uint32_t state ) const
{
	if( !IsShowingPose() )
	{
		return true;
	}
	const auto* stateGraph = graph.GetStateGraph( node, state );
	return stateGraph != nullptr && IsNodeShown( document, *stateGraph, stateGraph->GetOutputNode() );
}

bool PreviewController::AreTransitionsShown( const Document& document, const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node ) const
{
	return !IsShowingPose() || ( IsNodeShown( document, graph, node ) && !m_posePreview.GetPinnedState( graph, node ).has_value() );
}

uint32_t PreviewController::GetCurrentState( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location ) const
{
	// Locations of a network that changed since the preview was built may refer to other nodes
	if( !m_instance || builder.GetGeneration() != m_builtGeneration )
	{
		return cmf::AnimationNetworkDebugView::INVALID_STATE;
	}
	return m_debugView.GetCurrentState( location.graph, location.node );
}

bool PreviewController::IsSyncLeader( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location ) const
{
	// Locations of a network that changed since the preview was built may refer to other nodes
	if( !m_instance || builder.GetGeneration() != m_builtGeneration )
	{
		return false;
	}
	return m_debugView.IsSyncLeader( location.graph, location.node );
}

bool PreviewController::GetBlend1DInput( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location, float& value, float& target ) const
{
	// Locations of a network that changed since the preview was built may refer to other nodes
	if( !m_instance || builder.GetGeneration() != m_builtGeneration )
	{
		return false;
	}
	return m_debugView.GetBlend1DInput( location.graph, location.node, value, target );
}

bool PreviewController::GetBlend2DInput( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location, cmf::AnimationNetworkDebugView::Blend2DInput& input ) const
{
	// Locations of a network that changed since the preview was built may refer to other nodes
	if( !m_instance || builder.GetGeneration() != m_builtGeneration )
	{
		return false;
	}
	return m_debugView.GetBlend2DInput( location.graph, location.node, input );
}

bool PreviewController::GetSampleState( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location, cmf::AnimationNetworkDebugView::SampleState& state ) const
{
	// Locations of a network that changed since the preview was built may refer to other nodes
	if( !m_instance || builder.GetGeneration() != m_builtGeneration )
	{
		return false;
	}
	return m_debugView.GetSampleState( location.graph, location.node, state );
}

cmf::AnimationNetworkDebugView::InputWeight PreviewController::GetInputWeight( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location, uint32_t socket ) const
{
	// Locations of a network that changed since the preview was built may refer to other nodes
	if( !m_instance || builder.GetGeneration() != m_builtGeneration )
	{
		return {};
	}
	return m_debugView.GetInputWeight( location.graph, location.node, socket );
}

bool PreviewController::GetStateMachineState( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location, cmf::AnimationNetworkDebugView::StateMachineState& state ) const
{
	// Locations of a network that changed since the preview was built may refer to other nodes
	if( !m_instance || builder.GetGeneration() != m_builtGeneration )
	{
		return false;
	}
	return m_debugView.GetStateMachineState( location.graph, location.node, state );
}

bool PreviewController::HasMarkers() const
{
	return m_hasMarkers;
}

void PreviewController::DrawEventLog()
{
	ImGui::Checkbox( "Markers", &m_showMarkers );
	ImGui::SameLine();
	ImGui::Checkbox( "Range begins", &m_showRangeBegins );
	ImGui::SameLine();
	ImGui::Checkbox( "Range ends", &m_showRangeEnds );
	ImGui::SameLine();
	if( ImGui::Button( "Clear" ) )
	{
		m_events.clear();
	}
	// The list fills the rest of the panel
	if( !ImGui::BeginChild( "##events", { 0.f, 0.f }, ImGuiChildFlags_Borders ) )
	{
		ImGui::EndChild();
		return;
	}
	for( const auto& event : m_events )
	{
		if( !IsShown( event.kind ) )
		{
			continue;
		}
		// The kind has the color of its ticks on the time line
		ImGui::Text( "%8.3f s ", static_cast<double>( event.time ) ); // NOLINT(cppcoreguidelines-pro-type-vararg): ImGui formats text
		ImGui::SameLine( 0.f, 0.f );
		ImGui::TextColored( ImGui::ColorConvertU32ToFloat4( GetEventColor( event.kind ) ), " %s ", GetEventLabel( event.kind ) ); // NOLINT(cppcoreguidelines-pro-type-vararg): ImGui formats text
		ImGui::SameLine( 0.f, 0.f );
		ImGui::Text( " %s", event.text.c_str() ); // NOLINT(cppcoreguidelines-pro-type-vararg): ImGui formats text
	}
	// Follow new events while the log is scrolled to the end
	if( m_followEvents )
	{
		ImGui::SetScrollHereY( 1.f );
	}
	m_followEvents = ImGui::GetScrollY() >= ImGui::GetScrollMaxY();
	ImGui::EndChild();
}

const std::vector<std::string>& PreviewController::GetModelErrors() const
{
	return m_scene.GetErrors();
}

const std::vector<std::string>& PreviewController::GetScalarCurveNames() const
{
	return m_curveNames;
}

const std::vector<cmf::AnimationChannelTargetType>& PreviewController::GetScalarCurveTypes() const
{
	return m_curveTypes;
}

bool PreviewController::HasScalarCurves( cmf::AnimationChannelTargetType type ) const
{
	return std::find( m_curveTypes.begin(), m_curveTypes.end(), type ) != m_curveTypes.end();
}

void PreviewController::DrawScalarCurves( cmf::AnimationChannelTargetType type ) const
{
	if( !HasScalarCurves( type ) )
	{
		return;
	}
	const bool morphTargets = type == cmf::AnimationChannelTargetType::MorphTarget;
	const float* values = m_instance && m_instance->IsValid() ? m_instance->GetScalarCurveValues() : nullptr;
	if( !ImGui::BeginTable( morphTargets ? "##blendShapes" : "##otherCurves", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg ) )
	{
		return;
	}
	ImGui::TableSetupColumn( morphTargets ? "Blend shape" : "Curve", ImGuiTableColumnFlags_WidthStretch, 1.f );
	ImGui::TableSetupColumn( morphTargets ? "Weight" : "Value", ImGuiTableColumnFlags_WidthStretch, 1.f );
	for( size_t i = 0; i < m_curveNames.size(); ++i )
	{
		if( m_curveTypes[i] != type )
		{
			continue;
		}
		ImGui::TableNextRow();
		ImGui::TableNextColumn();
		ImGui::TextUnformatted( m_curveNames[i].c_str() );
		ImGui::TableNextColumn();
		const float value = values == nullptr ? 0.f : values[i];
		std::array<char, WEIGHT_TEXT_SIZE> text = {};
		std::snprintf( text.data(), text.size(), "%.3f", static_cast<double>( value ) ); // NOLINT(cppcoreguidelines-pro-type-vararg): formatting a number
		if( morphTargets )
		{
			// Values are not clamped; the bar shows [0, 1] and the text the exact value
			ImGui::ProgressBar( std::clamp( value, 0.f, 1.f ), { -1.f, 0.f }, text.data() );
		}
		else
		{
			// Other curves have no fixed range
			ImGui::TextUnformatted( text.data() );
		}
	}
	ImGui::EndTable();
}

float PreviewController::GetParameterValue( const cmf::AnimationParameter& parameter ) const
{
	const auto it = m_parameterValues.find( parameter.name );
	return it == m_parameterValues.end() ? parameter.defaultValue : it->second;
}

void PreviewController::SetParameterValue( const std::string& name, float value )
{
	m_parameterValues[name] = value;
	if( m_instance )
	{
		const auto index = m_instance->FindParameter( name );
		if( index != cmf::AnimationNetworkInstance::INVALID_PARAMETER )
		{
			m_instance->SetParameter( index, value );
		}
	}
}

void PreviewController::KeepChangedParameters()
{
	const auto* data = m_network.GetData();
	if( !m_instance || data == nullptr )
	{
		return;
	}
	for( uint32_t i = 0; i < data->parameters.size(); ++i )
	{
		const auto& parameter = data->parameters[i];
		const auto value = m_instance->GetParameter( i );
		auto name = cmf::ToStdString( parameter.name );
		const auto it = m_parameterValues.find( name );
		// Parameters without a preview value have their default value, unless the network changed them
		if( it == m_parameterValues.end() ? value != parameter.defaultValue : value != it->second )
		{
			m_parameterValues[std::move( name )] = value;
		}
	}
}

const std::vector<PreviewController::SignalDescription>& PreviewController::GetSignals() const
{
	return m_signals;
}

void PreviewController::TriggerSignal( const std::string& name, const std::array<float, cmf::can::MAX_SIGNAL_ARGUMENTS>& arguments )
{
	if( m_instance )
	{
		m_instance->TriggerSignal( m_instance->FindSignal( name ), arguments[0], arguments[1], arguments[2] );
	}
}

void PreviewController::ResetParameterValue( const std::string& name )
{
	m_parameterValues.erase( name );
	if( m_instance )
	{
		const auto index = m_instance->FindParameter( name );
		const auto* data = m_network.GetData();
		if( index != cmf::AnimationNetworkInstance::INVALID_PARAMETER && data != nullptr && index < data->parameters.size() )
		{
			m_instance->SetParameter( index, data->parameters[index].defaultValue );
		}
	}
}

}
