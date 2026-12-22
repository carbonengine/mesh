// Copyright © 2026 CCP ehf.

#include "previewScene.h"

#include "rendering/imguiLayer.h"

#include <cmf/utils.h>

#include <algorithm>

namespace editorcommon
{
namespace
{

constexpr float CLEAR_COLOR = 0.16f;
/** Smallest radius of the model bounds used to place the camera. */
constexpr float MIN_RADIUS = 1e-3f;
constexpr ImU32 ERROR_COLOR = IM_COL32( 255, 120, 100, 255 );

}

PreviewScene::PreviewScene( std::shared_ptr<Renderer> renderer ) :
	m_renderer( std::move( renderer ) ),
	m_scene( m_renderer ),
	m_target( m_renderer )
{
	m_scene.Initialize( 1, 1 );
	m_scene.SetClearColor( CLEAR_COLOR, CLEAR_COLOR, CLEAR_COLOR );
	m_scene.SetRenderTarget( &m_target );
}

PreviewScene::~PreviewScene()
{
	ImGuiLayer::RemoveTexture( m_texture );
}

std::shared_ptr<CmfContent> PreviewScene::MakeContent( const std::vector<uint8_t>& bytes, const std::string& reference )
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

void PreviewScene::BeginFrame()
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

void PreviewScene::LoadModels( std::vector<std::string> references, const std::string& errorPrefix, const LoadModel& load )
{
	Clear();
	m_references = std::move( references );
	CcpMath::Sphere bounds; // Starts empty
	for( const auto& reference : m_references )
	{
		std::string error;
		const auto content = load( reference, error );
		if( !content )
		{
			m_errors.push_back( errorPrefix + error );
			continue;
		}
		auto* model = m_scene.AddData( content );
		if( model == nullptr )
		{
			continue;
		}
		// A skeleton file can contain the skinned mesh too
		m_hasMeshes = m_hasMeshes || !content->m_cmfData->meshes.empty();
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

void PreviewScene::Clear()
{
	m_scene.ClearData();
	m_references.clear();
	m_errors.clear();
	m_hasMeshes = false;
}

const std::vector<std::string>& PreviewScene::GetReferences() const
{
	return m_references;
}

const std::vector<std::string>& PreviewScene::GetErrors() const
{
	return m_errors;
}

size_t PreviewScene::GetModelCount() const
{
	return m_scene.GetModelCount();
}

const cmf::Skeleton* PreviewScene::GetFirstSkeleton() const
{
	for( size_t m = 0; m < m_scene.GetModelCount(); ++m )
	{
		const auto& content = m_scene.GetModel( m ).GetContent();
		if( content && content->m_cmfData != nullptr && !content->m_cmfData->skeletons.empty() )
		{
			return content->m_cmfData->skeletons.data();
		}
	}
	return nullptr;
}

bool PreviewScene::HasMeshes() const
{
	return m_hasMeshes;
}

void PreviewScene::ApplyPose( const cmf::SkeletonPose& pose, const std::vector<std::string>& blendShapeNames, const float* weights )
{
	for( size_t m = 0; m < m_scene.GetModelCount(); ++m )
	{
		auto& model = m_scene.GetModel( m );
		const auto& content = model.GetContent();
		if( pose.skeleton != nullptr )
		{
			for( size_t i = 0; i < content->m_cmfData->skeletons.size(); ++i )
			{
				model.SetPose( static_cast<uint8_t>( i ), pose );
			}
		}
		model.SetMorphWeights( blendShapeNames, weights );
	}
}

void PreviewScene::Update( float deltaTime )
{
	m_camera.Update( deltaTime );
	m_scene.Update( m_camera );
}

void PreviewScene::PrePass()
{
	m_scene.PrePass();
}

void PreviewScene::Render()
{
	if( !m_target.IsValid() )
	{
		return;
	}
	DebugDrawSettings settings;
	settings.bones = m_showSkeleton || !m_hasMeshes;
	settings.joints = settings.bones;
	settings.radius = m_bounds.radius > 0.f ? m_bounds.radius : 1.f;
	m_scene.Render( m_camera, settings );
	m_rendered = true;
}

void PreviewScene::DrawViewport( const std::vector<OverlayMessage>& messages )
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

	// Messages about the state of the preview
	auto* drawList = ImGui::GetWindowDrawList();
	const auto lineHeight = ImGui::GetTextLineHeightWithSpacing();
	auto textPosition = ImVec2( origin.x + ImGui::GetStyle().ItemSpacing.x, origin.y + ImGui::GetStyle().ItemSpacing.y );
	const auto overlay = [&]( ImU32 color, const std::string& text ) {
		drawList->AddText( textPosition, color, text.c_str() );
		textPosition.y += lineHeight;
	};
	for( const auto& error : m_errors )
	{
		overlay( ERROR_COLOR, error );
	}
	for( const auto& message : messages )
	{
		overlay( message.color, message.text );
	}

	// The option goes in the bottom left corner, away from the messages
	ImGui::SetCursorScreenPos( { origin.x + ImGui::GetStyle().ItemSpacing.x, origin.y + available.y - ImGui::GetFrameHeightWithSpacing() } );
	ImGui::Checkbox( "Show skeleton", &m_showSkeleton );
}

}
