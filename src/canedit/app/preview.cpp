// Copyright © 2026 CCP ehf.

#include "preview.h"

#include "rendering/imguiLayer.h"

#include <cmf/utils.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace canedit
{
namespace
{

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
constexpr float CLEAR_COLOR = 0.16f;
/** Smallest radius of the model bounds used to place the camera. */
constexpr float MIN_RADIUS = 1e-3f;
/** Size of the text buffer of a blend shape weight. */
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

/** Describes the arguments, track and animation of a marker or range for the event log. */
std::string DescribeEvent( std::string_view name, std::string_view stringArgument, float numericArgument, std::string_view track, std::string_view animation )
{
	std::string text( name );
	text += "  [" + std::string( animation ) + " / " + std::string( track ) + "]";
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

std::shared_ptr<CmfContent> MakeContent( const std::vector<uint8_t>& bytes, const std::string& reference )
{
	cmf::ValidationOptions options;
	options.validateCrc = true;
	options.validateHeader = true;
	options.validateMainData = true;
	if( !cmf::ValidateFile( bytes.data(), bytes.size(), options ) )
	{
		return nullptr;
	}
	return std::make_shared<CmfContent>( bytes, reference );
}

}

PreviewController::PreviewController( std::shared_ptr<Renderer> renderer, editorcommon::FileAssetLoader& loader ) :
	m_renderer( std::move( renderer ) ),
	m_loader( &loader ),
	m_scene( m_renderer ),
	m_target( m_renderer ),
	m_network( loader )
{
	m_scene.Initialize( 1, 1 );
	m_scene.SetClearColor( CLEAR_COLOR, CLEAR_COLOR, CLEAR_COLOR );
	m_scene.SetRenderTarget( &m_target );
}

PreviewController::~PreviewController()
{
	ImGuiLayer::RemoveTexture( m_texture );
}

void PreviewController::BeginFrame()
{
	if( m_requestedWidth == 0 || m_requestedHeight == 0 )
	{
		return;
	}
	if( m_target.Resize( m_requestedWidth, m_requestedHeight ) )
	{
		ImGuiLayer::RemoveTexture( m_texture );
		m_texture = ImGuiLayer::AddTexture( m_target );
		m_rendered = false;
	}
	m_scene.SetRenderSize( m_target.GetWidth(), m_target.GetHeight() );
	m_camera.SetScreenSize( m_target.GetWidth(), m_target.GetHeight() );
}

void PreviewController::Reload()
{
	m_scene.ClearData();
	m_modelReferences.clear();
	m_modelErrors.clear();
	m_modelHasMeshes = false;
	m_instance.reset();
	m_network.Load( {} );
	m_builtGeneration = 0;
	m_seenGeneration = 0;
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
	if( references == m_modelReferences && isMesh == m_modelIsMesh && ( m_scene.GetModelCount() > 0 || !m_modelErrors.empty() || references.empty() ) )
	{
		return;
	}
	if( !isMesh && builder.HasPendingAssets() )
	{
		return;
	}
	m_modelReferences = std::move( references );
	m_modelIsMesh = isMesh;
	m_modelErrors.clear();
	m_modelHasMeshes = false;
	m_scene.ClearData();

	CcpMath::Sphere bounds; // Starts empty
	for( const auto& reference : m_modelReferences )
	{
		std::string error;
		const auto content = LoadModel( builder, reference, error );
		if( !content )
		{
			m_modelErrors.push_back( ( isMesh ? "Preview mesh: " : "Skeleton: " ) + error );
			continue;
		}
		auto* model = m_scene.AddData( content );
		if( model == nullptr )
		{
			continue;
		}
		// A skeleton file can contain the skinned mesh too
		m_modelHasMeshes = m_modelHasMeshes || !content->m_cmfData->meshes.empty();
		const auto shaders = SceneRenderer::GetAvailableShaders( *content );
		if( const auto shader = SceneRenderer::ChooseShader( shaders, "" ) )
		{
			model->SetShader( shader->first, shader->second );
		}
		bounds.Include( content->GetBoundingSphere() );
	}
	if( m_scene.GetModelCount() == 0 )
	{
		return;
	}
	m_bounds = bounds;
	if( m_bounds.radius < MIN_RADIUS )
	{
		// For example a skeleton whose bones are all at the origin
		m_bounds.radius = 1.f;
	}
	m_camera.Reset( m_bounds );
}

std::shared_ptr<CmfContent> PreviewController::LoadModel( const cmf::AnimationNetworkBuilder& builder, const std::string& reference, std::string& error ) const
{
	std::shared_ptr<CmfContent> content;
	if( const auto* embedded = builder.GetEmbeddedAsset( reference ) )
	{
		content = MakeContent( *embedded, reference );
	}
	else
	{
		const auto file = m_loader->LoadUnmanaged( reference, error );
		if( !file )
		{
			return nullptr;
		}
		content = MakeContent( file->GetBytes(), reference );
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
	m_time = 0.f;
	if( !m_network.IsReady() )
	{
		return;
	}
	m_instance = std::make_unique<cmf::AnimationNetworkInstance>( m_network );
	m_instance->AddMarkerListener( [this]( const cmf::AnimationMarkerEvent& event ) {
		LogEvent( 'M', DescribeEvent( event.name, event.stringArgument, event.numericArgument, event.track, event.animation ) + "  (weight " + FormatNumber( event.weight ) + ")" );
	} );
	m_instance->AddRangeBeginListener( [this]( const cmf::AnimationMarkerRangeEvent& event ) { LogEvent( 'B', DescribeEvent( event.name, event.stringArgument, event.numericArgument, event.track, event.animation ) ); } );
	m_instance->AddRangeEndListener( [this]( const cmf::AnimationMarkerRangeEvent& event ) { LogEvent( 'E', DescribeEvent( event.name, event.stringArgument, event.numericArgument, event.track, event.animation ) ); } );
	m_hasMarkers = false;
	if( const auto* data = m_network.GetData() )
	{
		for( uint32_t i = 0; i < data->assets.size() && !m_hasMarkers; ++i )
		{
			m_hasMarkers = m_network.GetAssetMarkers( i ) != nullptr;
		}
	}
	m_blendShapeNames.clear();
	for( uint32_t i = 0; i < m_network.GetBlendShapeCount(); ++i )
	{
		m_blendShapeNames.emplace_back( m_network.GetBlendShapeName( i ) );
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

void PreviewController::UpdateNetwork( Document& document )
{
	const auto& builder = document.GetNetwork();
	const auto generation = builder.GetGeneration();
	if( generation != m_seenGeneration )
	{
		m_seenGeneration = generation;
		m_changeTime = ImGui::GetTime();
	}
	if( generation == m_builtGeneration || ImGui::GetTime() - m_changeTime < REBUILD_DELAY || builder.HasPendingAssets() )
	{
		return;
	}
	m_builtGeneration = generation;
	m_instance.reset();
	// A network that can't be saved, for example because an embedded animation is missing, shows the rest pose
	std::vector<uint8_t> file;
	if( !builder.Save( file ) || !m_network.Load( std::move( file ) ) )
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
	const float* blendShapeWeights = nullptr;
	if( m_instance && m_instance->IsValid() && m_instance->Evaluate() )
	{
		m_instance->GetPose( m_pose );
		blendShapeWeights = m_instance->GetBlendShapeWeights();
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
	// bound to the blend shapes by name; the others, and all of them without an evaluated pose, have weight 0.
	for( size_t m = 0; m < m_scene.GetModelCount(); ++m )
	{
		auto& model = m_scene.GetModel( m );
		const auto& content = model.GetContent();
		if( m_pose.skeleton != nullptr )
		{
			for( size_t i = 0; i < content->m_cmfData->skeletons.size(); ++i )
			{
				model.SetPose( static_cast<uint8_t>( i ), m_pose );
			}
		}
		model.SetMorphWeights( m_blendShapeNames, blendShapeWeights );
	}
}

void PreviewController::Update( float deltaTime, Document& document )
{
	UpdateModel( document );
	UpdateNetwork( document );
	if( m_instance && !m_instance->IsValid() )
	{
		m_instance.reset();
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
		// Parameters take effect in Update: apply edited values while paused without advancing time
		m_instance->Update( 0.f );
	}
	ApplyPose( document.GetNetwork() );
	m_camera.Update( deltaTime );
	m_scene.Update( m_camera );
}

void PreviewController::PrePass()
{
	m_scene.PrePass();
}

void PreviewController::Render()
{
	if( !m_target.IsValid() )
	{
		return;
	}
	DebugDrawSettings settings;
	settings.bones = m_showSkeleton || !m_modelHasMeshes;
	settings.joints = settings.bones;
	settings.radius = m_bounds.radius > 0.f ? m_bounds.radius : 1.f;
	m_scene.Render( m_camera, settings );
	m_rendered = true;
}

void PreviewController::DrawViewport()
{
	const auto available = ImGui::GetContentRegionAvail();
	const auto width = static_cast<uint32_t>( std::max( available.x, 1.f ) );
	const auto height = static_cast<uint32_t>( std::max( available.y, 1.f ) );
	m_requestedWidth = width;
	m_requestedHeight = height;

	const auto origin = ImGui::GetCursorScreenPos();
	if( m_texture != ImTextureID{} && m_rendered && m_target.GetWidth() == width && m_target.GetHeight() == height )
	{
		ImGui::Image( m_texture, available );
	}
	else
	{
		ImGui::Dummy( available );
	}

	// Camera: left drag orbits, right drag pans, wheel or middle drag zooms
	const bool hovered = ImGui::IsItemHovered();
	const auto& io = ImGui::GetIO();
	if( hovered && ( ImGui::IsMouseClicked( ImGuiMouseButton_Left ) || ImGui::IsMouseClicked( ImGuiMouseButton_Right ) || ImGui::IsMouseClicked( ImGuiMouseButton_Middle ) ) )
	{
		m_cameraDrag = true;
	}
	if( !ImGui::IsMouseDown( ImGuiMouseButton_Left ) && !ImGui::IsMouseDown( ImGuiMouseButton_Right ) && !ImGui::IsMouseDown( ImGuiMouseButton_Middle ) )
	{
		m_cameraDrag = false;
	}
	if( m_cameraDrag || hovered )
	{
		MouseState mouse;
		mouse.position = { io.MousePos.x - origin.x, io.MousePos.y - origin.y };
		mouse.previousPosition = { mouse.position.x - io.MouseDelta.x, mouse.position.y - io.MouseDelta.y };
		mouse.wheelDelta = hovered ? io.MouseWheel : 0.f;
		mouse.leftButton = m_cameraDrag && ImGui::IsMouseDown( ImGuiMouseButton_Left );
		mouse.rightButton = m_cameraDrag && ImGui::IsMouseDown( ImGuiMouseButton_Right );
		mouse.middleButton = m_cameraDrag && ImGui::IsMouseDown( ImGuiMouseButton_Middle );
		m_camera.HandleMouseStateChanged( mouse );
	}
	if( hovered && ImGui::IsKeyPressed( ImGuiKey_F ) )
	{
		m_camera.HandleCameraTriggerChange( CameraTrigger::Focus, m_bounds );
	}

	// Overlay with the state of the preview
	auto* drawList = ImGui::GetWindowDrawList();
	const auto lineHeight = ImGui::GetTextLineHeightWithSpacing();
	auto textPosition = ImVec2( origin.x + ImGui::GetStyle().ItemSpacing.x, origin.y + ImGui::GetStyle().ItemSpacing.y );
	const auto overlay = [&]( ImU32 color, const std::string& text ) {
		drawList->AddText( textPosition, color, text.c_str() );
		textPosition.y += lineHeight;
	};
	for( const auto& error : m_modelErrors )
	{
		overlay( IM_COL32( 255, 120, 100, 255 ), error );
	}
	if( !m_network.IsReady() )
	{
		overlay( IM_COL32( 255, 190, 90, 255 ), "Network can't be evaluated, showing the bind pose" );
	}
	if( m_modelReferences.empty() )
	{
		overlay( IM_COL32( 200, 200, 200, 255 ), "Set a skeleton or preview mesh to see the network" );
	}

	// The option goes in the bottom left corner, away from the messages
	ImGui::SetCursorScreenPos( { origin.x + ImGui::GetStyle().ItemSpacing.x, origin.y + available.y - ImGui::GetFrameHeightWithSpacing() } );
	ImGui::Checkbox( "Show skeleton", &m_showSkeleton );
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

uint32_t PreviewController::GetCurrentState( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location ) const
{
	// Locations of a network that changed since the preview was built may refer to other nodes
	if( !m_instance || builder.GetGeneration() != m_builtGeneration )
	{
		return cmf::AnimationNetworkInstance::INVALID_STATE;
	}
	return m_instance->GetCurrentState( location.graph, location.node );
}

bool PreviewController::IsSyncLeader( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location ) const
{
	// Locations of a network that changed since the preview was built may refer to other nodes
	if( !m_instance || builder.GetGeneration() != m_builtGeneration )
	{
		return false;
	}
	return m_instance->IsSyncLeader( location.graph, location.node );
}

bool PreviewController::GetBlend1DInput( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location, float& value, float& target ) const
{
	// Locations of a network that changed since the preview was built may refer to other nodes
	if( !m_instance || builder.GetGeneration() != m_builtGeneration )
	{
		return false;
	}
	return m_instance->GetBlend1DInput( location.graph, location.node, value, target );
}

bool PreviewController::GetBlend2DInput( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location, cmf::AnimationNetworkInstance::Blend2DInput& input ) const
{
	// Locations of a network that changed since the preview was built may refer to other nodes
	if( !m_instance || builder.GetGeneration() != m_builtGeneration )
	{
		return false;
	}
	return m_instance->GetBlend2DInput( location.graph, location.node, input );
}

bool PreviewController::GetSampleState( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location, cmf::AnimationNetworkInstance::SampleState& state ) const
{
	// Locations of a network that changed since the preview was built may refer to other nodes
	if( !m_instance || builder.GetGeneration() != m_builtGeneration )
	{
		return false;
	}
	return m_instance->GetSampleState( location.graph, location.node, state );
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
	return m_modelErrors;
}

const std::vector<std::string>& PreviewController::GetBlendShapeNames() const
{
	return m_blendShapeNames;
}

void PreviewController::DrawBlendShapes() const
{
	if( m_blendShapeNames.empty() )
	{
		return;
	}
	const float* weights = m_instance && m_instance->IsValid() ? m_instance->GetBlendShapeWeights() : nullptr;
	if( !ImGui::BeginTable( "##blendShapes", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg ) )
	{
		return;
	}
	ImGui::TableSetupColumn( "Blend shape", ImGuiTableColumnFlags_WidthStretch, 1.f );
	ImGui::TableSetupColumn( "Weight", ImGuiTableColumnFlags_WidthStretch, 1.f );
	for( size_t i = 0; i < m_blendShapeNames.size(); ++i )
	{
		ImGui::TableNextRow();
		ImGui::TableNextColumn();
		ImGui::TextUnformatted( m_blendShapeNames[i].c_str() );
		ImGui::TableNextColumn();
		// Weights are not clamped; the bar shows [0, 1] and the text the exact value
		const float weight = weights == nullptr ? 0.f : weights[i];
		std::array<char, WEIGHT_TEXT_SIZE> text = {};
		std::snprintf( text.data(), text.size(), "%.3f", static_cast<double>( weight ) ); // NOLINT(cppcoreguidelines-pro-type-vararg): formatting a number
		ImGui::ProgressBar( std::clamp( weight, 0.f, 1.f ), { -1.f, 0.f }, text.data() );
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
