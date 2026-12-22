// Copyright © 2026 CCP ehf.

#include "sceneRenderer.h"

#include "vulkan/shadercache.h"
#include "vulkan/vulkanerrors.h"
#include "vulkan/vulkanenums.h"
#include "vulkan/graphicseffecttypes.h"

namespace
{
const std::vector<std::string> DEFAULT_SHADER_ORDER{
	"Normal",
	"Packed Normal",
	"Packed Normal Legacy",
	"Face Normal"
};
}

SceneRenderer::SceneRenderer( std::shared_ptr<Renderer> renderer ) :
	m_renderer( renderer ),
	m_graphicsCommandBuffer( renderer.get() ),
	m_depthLessDebugCommandBuffer( renderer.get() )
{
}

SceneRenderer::~SceneRenderer()
{
	ReleaseModel();
}

VkResult SceneRenderer::Initialize( AppState& state )
{
	state.windowSize.RegisterCallback( [this]( std::pair<uint32_t, uint32_t> size, AppState& appState ) {
		auto [width, height] = size;
		this->m_graphicsCommandBuffer.SetRenderSize( width, height );
		this->m_depthLessDebugCommandBuffer.SetRenderSize( width, height );
	} );

	// the view state outlives every model, so the scene renderer owns its callbacks and passes changes on to the current model
	state.viewState.activeShader.RegisterCallback( [this]( const std::pair<std::string, GraphicsEffectTypes::ShaderInputDeclaration>& shader, AppState& ) {
		if( m_model != nullptr )
		{
			m_model->SetRenderingMode( shader.first, shader.second );
		}
	} );
	state.viewState.selectedLod.RegisterCallback( [this]( int32_t lodIndex, AppState& appState ) {
		if( m_model != nullptr )
		{
			m_model->ApplySelectedLod( lodIndex, appState );
		}
	} );

	auto [width, height] = state.windowSize.GetValue();
	m_graphicsCommandBuffer.SetRenderSize( width, height );
	m_graphicsCommandBuffer.SetRenderOffset( 0, 0 );
	m_graphicsCommandBuffer.SetClearDepth( 1.0f );
	m_graphicsCommandBuffer.SetClearColor( 0.25f, 0.25f, 0.25f );

	// only clear depth so we can render bones inside of meshes etc.
	m_depthLessDebugCommandBuffer.SetRenderSize( width, height );
	m_depthLessDebugCommandBuffer.SetRenderOffset( 0, 0 );
	m_depthLessDebugCommandBuffer.SetClearDepth( 1.0f );

	return VK_SUCCESS;
}

void SceneRenderer::ReleaseModel()
{
	auto logicalDevice = m_renderer->GetDevice()->GetLogicalDevice();
	vkDeviceWaitIdle( logicalDevice );

	if( m_model != nullptr )
	{
		m_model.reset();
	}
}

void SceneRenderer::Update( AppState& appState, const Camera& camera )
{
	if( m_model != nullptr )
	{
		m_model->Update( appState, camera );
	}
}

void SceneRenderer::PrePass()
{
	if( m_model != nullptr )
	{
		m_computeCommandBuffer.Begin( m_renderer.get() );
		m_model->PrepareModel( m_computeCommandBuffer );
		m_computeCommandBuffer.End();
	}
}

void SceneRenderer::Render( const AppState& state, const Camera& camera )
{
	m_graphicsCommandBuffer.Begin( m_renderer.get() );

	if( m_model != nullptr )
	{
		m_model->Render( m_graphicsCommandBuffer, state, camera );

		m_model->RenderDebug( m_graphicsCommandBuffer, state, camera );
	}

	m_graphicsCommandBuffer.End();

	m_depthLessDebugCommandBuffer.Begin( m_renderer.get() );
	if( m_model != nullptr )
	{
		m_model->RenderNoDepthDebug( m_depthLessDebugCommandBuffer, state, camera );
	}
	m_depthLessDebugCommandBuffer.End();
}

void SceneRenderer::SetData( std::shared_ptr<CmfContent> data, AppState& appState )
{
	ReleaseModel();
	appState.InitializeState( data );

	if( data == nullptr )
	{
		Log::Error( "No model data provided to SceneRenderer::SetData" );
		return;
	}

	std::vector<cmf::VertexElement> availableVertexElements;
	uint32_t maxLodCount = 0;

	for( const auto& mesh : data->m_cmfData->meshes )
	{
		// add all of the declarations, there may be situations where one mesh has more declarations than another inside the same model
		availableVertexElements.insert( availableVertexElements.end(), mesh.decl.begin(), mesh.decl.end() );
		maxLodCount = std::max( maxLodCount, static_cast<uint32_t>( mesh.lods.size() ) );
	}

	// keep the visualization shader if the model has it, otherwise pick the shader that best matches our default shader order
	auto& viewState = appState.viewState;
	std::vector<std::pair<std::string, GraphicsEffectTypes::ShaderInputDeclaration>> shaders = ShaderCache::GetAvailableShaders( availableVertexElements );
	if( !shaders.empty() )
	{
		// match on the shader name and the usages and usage indices it reads. Don't compare the whole declaration: the vertex layout
		// (types, offsets, stride) differs between models, and the label differs too ("Color" when a model has one color set,
		// "Color 0" when it has several). The new model must use its own declaration.
		const auto& previousShader = viewState.activeShader.GetValue();
		const auto& previousElements = previousShader.second.vertexDeclarations;
		auto matchingShaderIt = std::find_if( shaders.begin(), shaders.end(), [&previousShader, &previousElements]( const auto& shaderNameAndDeclarations ) {
			const auto& elements = shaderNameAndDeclarations.second.vertexDeclarations;
			return shaderNameAndDeclarations.first == previousShader.first &&
				std::equal( elements.begin(), elements.end(), previousElements.begin(), previousElements.end(), []( const cmf::VertexElement& a, const cmf::VertexElement& b ) {
					   return a.usage == b.usage && a.usageIndex == b.usageIndex;
				   } );
		} );
		if( matchingShaderIt == shaders.end() )
		{
			matchingShaderIt = std::find_if( shaders.begin(), shaders.end(), [&]( const auto& shaderNameAndDeclarations ) {
				return std::find_if( DEFAULT_SHADER_ORDER.begin(), DEFAULT_SHADER_ORDER.end(), [&]( const auto& defaultShaderName ) {
						   return shaderNameAndDeclarations.first == defaultShaderName;
					   } ) != DEFAULT_SHADER_ORDER.end();
			} );
		}
		const auto activeShader = matchingShaderIt != shaders.end() ? *matchingShaderIt : shaders[0];
		// always fire the callback, the new model needs the shader even when it didn't change
		viewState.activeShader.ForceSetValue( activeShader );
	}

	// keep the selected lod if any mesh has it, otherwise go back to auto
	const int32_t selectedLod = viewState.selectedLod.GetValue();
	viewState.selectedLod.ForceSetValue( selectedLod >= 0 && static_cast<uint32_t>( selectedLod ) < maxLodCount ? selectedLod : -1 );

	appState.modelState.availableShaders.SetValue( shaders );

	m_model.reset( new ModelRenderable( data, m_renderer ) );
	m_model->Initialize( appState );
}
