// Copyright © 2025 CCP ehf.

#include "application.h"

#include <algorithm>
#include "rendering/ui/uiConsts.h"
#include "rendering/ui/uiSettings.h"
#include "rendering/vulkan/shadercache.h"
#include "rendering/vulkan/vulkanerrors.h"
#include "viewerIcon.h"

Application::Application()
{
}

Application::~Application()
{
}

void Application::Initialize()
{
	// Initialize GLFW
	if( !glfwInit() )
	{
		Log::Error( "Failed to initialize GLFW" );
		return;
	}
	if( !glfwVulkanSupported() )
	{
		Log::Error( "GLFW was not built with Vulkan support or no Vulkan loader was found!" );
		return;
	}
	glfwWindowHint( GLFW_CLIENT_API, GLFW_NO_API );
	// the saved window size is only known once the ui settings are loaded, the window is shown after it is applied
	glfwWindowHint( GLFW_VISIBLE, GLFW_FALSE );

	// Create a windowed mode window and its OpenGL context
	m_window = glfwCreateWindow( UiConsts::DEFAULT_WINDOW_WIDTH, UiConsts::DEFAULT_WINDOW_HEIGHT, "Carbon Mesh Viewer", nullptr, nullptr );
	if( !m_window )
	{
		Log::Error( "Failed to create GLFW window" );
		return;
	}
	SetCarbonMeshViewerWindowIcon( m_window );

	float contentScaleX = 1.0f;
	float contentScaleY = 1.0f;
	glfwGetWindowContentScale( m_window, &contentScaleX, &contentScaleY );
	m_appState.defaultUiScale = std::clamp( contentScaleX, UiConsts::MIN_UI_SCALE, UiConsts::MAX_UI_SCALE );
	m_appState.uiScale.SetValueNoCallback( m_appState.defaultUiScale );
	Log::Info( "Monitor content scale is %.2f, initial ui scale %.2fx", contentScaleX, m_appState.defaultUiScale );

	// we may ask for a given size (see above) but it is not guaranteed to be the actual framebuffer size
	int actualHeight, actualWidth;
	glfwGetFramebufferSize( m_window, &actualWidth, &actualHeight );
	uint32_t width = static_cast<uint32_t>( actualWidth );
	uint32_t height = static_cast<uint32_t>( actualHeight );

	uint32_t glfwExtensionCount = 0;
	const char** glfwExtensions;
	glfwExtensions = glfwGetRequiredInstanceExtensions( &glfwExtensionCount );
	if( !glfwExtensions )
	{
		const char* errorDesc = nullptr;
		int errorCode = glfwGetError( &errorDesc );
		Log::Error( "glfwGetRequiredInstanceExtensions returned nullptr. GLFW error %d: %s", errorCode, errorDesc ? errorDesc : "(no description)" );
	}

	std::vector<const char*> extensions( glfwExtensions, glfwExtensions + glfwExtensionCount );
#ifdef APPLE
	extensions.push_back( VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME );
#endif
	extensions.push_back( VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME );

	// Initialize renderer
	m_renderer = std::make_shared<Renderer>();
	m_renderer->Resize( width, height );

	// if we set value regularly we will trigger a callback, which is not needed
	m_appState.windowSize.SetValueNoCallback( std::make_pair( width, height ) );

	if( m_renderer->CreateInstance( extensions ) )
	{
		Log::Error( "Failed to create Vulkan instance" );
		return;
	}

	if( glfwCreateWindowSurface( m_renderer->GetVulkanInstance(), m_window, nullptr, m_renderer->GetSurface() ) != VK_SUCCESS )
	{
		Log::Error( "Failed to create window surface" );
		return;
	}

	m_renderer->Initialize();

	if( !m_renderer->IsValid() )
	{
		m_renderer = nullptr;
		Log::Error( "Failed to initialize renderer" );
		return;
	}

	ON_ERROR_LOG_AND_RETURN( ShaderCache::InitializeShaders( m_renderer.get() ), "Failed to initialize shaders" );
	glfwSetWindowUserPointer( m_window, this );

	m_sceneRenderer = std::make_unique<SceneRenderer>( m_renderer );
	ON_ERROR_LOG_AND_RETURN( m_sceneRenderer->Initialize( m_appState ), "Faied to initialize scene renderer" );

	m_orientationGizmoRenderer = std::make_unique<OrientationGizmoRenderer>( m_renderer );
	m_orientationGizmoRenderer->Initialize( m_appState );

	m_uiRenderer = std::make_unique<UIRenderer>( m_renderer );
	m_uiRenderer->Initialize( m_window, m_appState );

	m_camera.Initialize( m_appState );

	// initialize input handler
	glfwSetDropCallback( m_window, []( GLFWwindow* window, int count, const char** paths ) {
		Application* app = reinterpret_cast<Application*>( glfwGetWindowUserPointer( window ) );
		if( app )
		{
			app->LoadCmfFiles( std::vector<std::string>( paths, paths + count ) );
		}
	} );

	glfwSetWindowSizeCallback( m_window, []( GLFWwindow* window, int width, int height ) {
		Application* app = reinterpret_cast<Application*>( glfwGetWindowUserPointer( window ) );
		if( app )
		{
			app->StoreRestoredWindowSize( width, height );
			app->Resize( width, height );
		}
	} );

	glfwSetWindowMaximizeCallback( m_window, []( GLFWwindow* window, int maximized ) {
		Application* app = reinterpret_cast<Application*>( glfwGetWindowUserPointer( window ) );
		if( app )
		{
			app->m_appState.windowMaximized = maximized == GLFW_TRUE;
			UiSettings::MarkDirty();
			int actualHeight, actualWidth;
			glfwGetFramebufferSize( window, &actualWidth, &actualHeight );
			app->Resize( actualWidth, actualHeight );
		}
	} );

	// add a state callback for window change so it happens at the right time
	m_appState.windowSize.RegisterCallback( [this]( std::pair<uint32_t, uint32_t> size, AppState& ) {
		auto [width, height] = size;

		if( width * height == 0 )
		{
			m_minimized = true;
			return;
		}
		m_minimized = false;

		m_renderer->PreResize();
		m_renderer->ReleaseSurface();
		glfwCreateWindowSurface( m_renderer->GetVulkanInstance(), m_window, nullptr, m_renderer->GetSurface() );
		m_renderer->Resize( width, height );
	} );

	m_appState.cmfLoadRequest.RegisterCallback( [this]( std::string path, AppState& ) {
		if( !path.empty() )
		{
			LoadCmfFile( path );
			m_appState.cmfLoadRequest.SetValueNoCallback( "" );
		}
	} );

	m_appState.openContentRequest.RegisterCallback( [this]( const std::vector<std::shared_ptr<CmfContent>>& contents, AppState& ) {
		OpenAnimationFiles( contents );
		// don't keep the files alive after they are opened
		m_appState.openContentRequest.SetValueNoCallback( {} );
	} );

	// the menu fires this with ForceSetValue, so the value itself means nothing
	m_appState.resetLayout.RegisterCallback( [this]( bool, AppState& ) {
		glfwRestoreWindow( m_window );
		glfwSetWindowSize( m_window, UiConsts::DEFAULT_WINDOW_WIDTH, UiConsts::DEFAULT_WINDOW_HEIGHT );
	} );

	ApplySavedWindowLayout();

	m_valid = true;
}

void Application::ApplySavedWindowLayout()
{
	const auto [width, height] = m_appState.restoredWindowSize;
	if( width > 0 && height > 0 )
	{
		glfwSetWindowSize( m_window, width, height );
	}
	if( m_appState.windowMaximized )
	{
		glfwMaximizeWindow( m_window );
	}
	glfwShowWindow( m_window );
}

void Application::StoreRestoredWindowSize( int width, int height )
{
	// the size of a maximized or minimized window is not the one to restore
	if( width > 0 && height > 0 && glfwGetWindowAttrib( m_window, GLFW_MAXIMIZED ) == GLFW_FALSE && glfwGetWindowAttrib( m_window, GLFW_ICONIFIED ) == GLFW_FALSE )
	{
		m_appState.restoredWindowSize = { width, height };
		UiSettings::MarkDirty();
	}
}

void Application::Run()
{
	if( !m_renderer || !m_valid )
	{
		return;
	}
	float time = (float)glfwGetTime();

	while( !glfwWindowShouldClose( m_window ) && !m_appState.exitRequested.GetValue() )
	{

		m_appState.CallStateCallbacks();

		// Poll for and process events
		glfwPollEvents();

		float newTime = (float)glfwGetTime();
		if( !m_minimized )
		{
			m_camera.Update( newTime - time );

			m_sceneRenderer->Update( m_appState, m_camera );
			if( m_renderer->BeginCompute() != VK_SUCCESS )
			{
				Log::Error( "Failed to begin compute step" );
				break;
			}

			m_sceneRenderer->PrePass();

			if( m_renderer->EndCompute() != VK_SUCCESS )
			{
				Log::Error( "Failed to end compute step" );
				break;
			}

			if( m_renderer->BeginRender() != VK_SUCCESS )
			{
				Log::Error( "Failed to begin render" );
				break;
			}
			m_uiRenderer->BeginFrame();

			m_sceneRenderer->Render( m_appState, m_camera );
			m_orientationGizmoRenderer->Render( m_appState, m_camera );

			m_uiRenderer->Update( m_appState );

			m_uiRenderer->Render( m_appState );

			if( m_renderer->EndRender() != VK_SUCCESS )
			{
				Log::Error( "Failed to end  render" );
				break;
			}
		}

		time = newTime;
	}
	auto logicalDevice = m_renderer->GetDevice()->GetLogicalDevice();
	vkDeviceWaitIdle( logicalDevice );
	UiSettings::Save();
	m_orientationGizmoRenderer.release();

	m_sceneRenderer.release();
	m_uiRenderer.release();

	ShaderCache::ReleaseShaders( m_renderer.get() );
	m_renderer.reset();

	if( m_window )
	{
		glfwDestroyWindow( m_window );
		m_window = nullptr;
	}
	glfwTerminate();
}

void Application::LoadCmfFile( const std::string& path )
{
	LoadCmfFiles( { path } );
}

void Application::LoadCmfFiles( const std::vector<std::string>& paths )
{
	std::vector<std::shared_ptr<CmfContent>> loaded;
	for( const auto& path : paths )
	{
		// failures are recorded in failedLoads, keep going with the other files
		auto data = m_appState.LoadContent( path );
		if( data != nullptr )
		{
			loaded.push_back( std::move( data ) );
		}
	}

	// apply models before animation files so the animations have a model to attach to, whatever order the files were given in
	const auto firstAnimationFile = std::stable_partition( loaded.begin(), loaded.end(), []( const std::shared_ptr<CmfContent>& data ) {
		return !data->m_cmfData->meshes.empty();
	} );
	const std::vector<std::shared_ptr<CmfContent>> models( loaded.begin(), firstAnimationFile );
	std::vector<std::shared_ptr<CmfContent>> animationFiles( firstAnimationFile, loaded.end() );

	if( models.empty() )
	{
		if( m_appState.cmfContent.GetValue() != nullptr && !animationFiles.empty() )
		{
			// only animation files while a model is loaded: the ui asks whether to add them to the model or replace it
			m_appState.pendingAnimationFiles = std::move( animationFiles );
		}
		else
		{
			OpenAnimationFiles( animationFiles );
		}
		return;
	}

	for( const auto& model : models )
	{
		ApplyModel( model );
	}
	for( const auto& animationFile : animationFiles )
	{
		m_appState.AddAnimationSource( animationFile );
	}
}

void Application::ApplyModel( const std::shared_ptr<CmfContent>& data )
{
	Log::Info( "Applying model file %s", data->m_filePath.c_str() ); // NOLINT(cppcoreguidelines-pro-type-vararg) the log API is variadic
	// release the old model before its state is reset, the callbacks of its renderables point into that state
	m_sceneRenderer->ReleaseModel();
	m_appState.InitializeState( data );
	m_sceneRenderer->SetData( data, m_appState );
}

void Application::OpenAnimationFiles( const std::vector<std::shared_ptr<CmfContent>>& animationFiles )
{
	if( animationFiles.empty() )
	{
		return;
	}
	ApplyModel( animationFiles.front() );
	for( auto it = std::next( animationFiles.begin() ); it != animationFiles.end(); ++it )
	{
		m_appState.AddAnimationSource( *it );
	}
}

void Application::Resize( uint32_t width, uint32_t height )
{
	if( m_renderer )
	{
		m_appState.windowSize.SetValue( std::make_pair( width, height ) );
	}
}
