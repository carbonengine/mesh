// Copyright © 2026 CCP ehf.

#include "application.h"

#include "fileDialogs.h"
#include "userSettings.h"

#include "rendering/vulkan/shadercache.h"

#include <algorithm>
#include <cmath>
#include <filesystem>

// ImGui uses C-style variadic functions for formatted text
// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)

namespace animmarkup
{
namespace
{

constexpr const char* APPLICATION_NAME = "AnimMarkup";
constexpr int INITIAL_WIDTH = 1920;
constexpr int INITIAL_HEIGHT = 1080;
constexpr float BASE_FONT_SIZE = 15.f;
constexpr float MIN_UI_SCALE = 0.5f;
constexpr float MAX_UI_SCALE = 3.f;
constexpr float UI_SCALE_STEP = 0.1f;
constexpr float SPLITTER_THICKNESS = 6.f;
constexpr float MIN_PANEL_SIZE = 120.f;
constexpr float MIN_PREVIEW_WIDTH = 200.f;
/** Seconds a status message stays visible. */
constexpr double STATUS_DURATION = 8.0;
constexpr float CLEAR_COLOR = 0.08f;
constexpr float FRAME_ROUNDING = 3.f;
/** Padding of the host window around the panels, unscaled. */
constexpr float HOST_PADDING = 4.f;
constexpr ImVec4 ERROR_TEXT_COLOR = { 1.f, 0.45f, 0.4f, 1.f };
constexpr ImVec4 STATUS_TEXT_COLOR = { 0.8f, 0.8f, 0.8f, 1.f };

Application* GetApplication( GLFWwindow* window )
{
	return static_cast<Application*>( glfwGetWindowUserPointer( window ) );
}

std::string GetDocumentName( const EditorSession& session )
{
	const auto& path = session.GetFilePath();
	return path.empty() ? std::string( "Untitled" ) : path.filename().u8string();
}

bool HasExtension( const std::string& path, const char* extension )
{
	auto actual = std::filesystem::u8path( path ).extension().u8string();
	std::transform( actual.begin(), actual.end(), actual.begin(), []( char c ) { return static_cast<char>( std::tolower( static_cast<unsigned char>( c ) ) ); } );
	return actual == extension;
}

std::string JoinLines( const std::vector<std::string>& lines )
{
	std::string text;
	for( const auto& line : lines )
	{
		text += '\n' + line;
	}
	return text;
}

/** Returns true if a key was pressed while no text is being typed. */
bool KeyPressed( ImGuiKey key, bool repeat = false )
{
	return !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed( key, repeat );
}

}

Application::Application() :
	m_loader( std::make_unique<editorcommon::FileAssetLoader>( m_resolver ) )
{
	m_session.New();
}

Application::~Application()
{
	Shutdown();
}

bool Application::Initialize()
{
	editorcommon::dialogs::SetApplicationName( APPLICATION_NAME );
	std::string error;
	if( !LoadSettings( GetDefaultSettingsPath(), m_settings, error ) )
	{
		Log::Warning( "%s", error.c_str() );
	}
	std::vector<std::string> prefixErrors;
	m_prefixes = editorcommon::LoadSharedPrefixes( editorcommon::GetSharedPrefixesPath(), {}, prefixErrors );
	for( const auto& prefixError : prefixErrors )
	{
		Log::Warning( "%s", prefixError.c_str() );
	}
	m_resolver.SetPrefixes( m_prefixes );

	if( !glfwInit() )
	{
		Log::Error( "Failed to initialize GLFW" );
		return false;
	}
	if( !glfwVulkanSupported() )
	{
		Log::Error( "GLFW was not built with Vulkan support or no Vulkan loader was found" );
		return false;
	}
	glfwWindowHint( GLFW_CLIENT_API, GLFW_NO_API );
	m_window = glfwCreateWindow( INITIAL_WIDTH, INITIAL_HEIGHT, APPLICATION_NAME, nullptr, nullptr );
	if( m_window == nullptr )
	{
		Log::Error( "Failed to create the window" );
		return false;
	}
	glfwSetWindowUserPointer( m_window, this );

	float contentScaleX = 1.f;
	float contentScaleY = 1.f;
	glfwGetWindowContentScale( m_window, &contentScaleX, &contentScaleY );
	m_uiScale = std::clamp( m_settings.uiScale > 0.f ? m_settings.uiScale : contentScaleX, MIN_UI_SCALE, MAX_UI_SCALE );

	int width = 0;
	int height = 0;
	glfwGetFramebufferSize( m_window, &width, &height );

	uint32_t extensionCount = 0;
	const char** glfwExtensions = glfwGetRequiredInstanceExtensions( &extensionCount );
	// NOLINTNEXTLINE(misc-const-correctness): extended on Apple platforms
	std::vector<const char*> extensions( glfwExtensions, glfwExtensions + extensionCount );
#ifdef APPLE
	extensions.push_back( VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME );
#endif
	m_renderer = std::make_shared<Renderer>();
	m_renderer->Resize( static_cast<uint32_t>( width ), static_cast<uint32_t>( height ) );
	if( m_renderer->CreateInstance( extensions, APPLICATION_NAME ) != VK_SUCCESS )
	{
		Log::Error( "Failed to create the Vulkan instance" );
		return false;
	}
	if( glfwCreateWindowSurface( m_renderer->GetVulkanInstance(), m_window, nullptr, m_renderer->GetSurface() ) != VK_SUCCESS )
	{
		Log::Error( "Failed to create the window surface" );
		return false;
	}
	m_renderer->Initialize();
	if( !m_renderer->IsValid() )
	{
		Log::Error( "Failed to initialize the renderer" );
		return false;
	}
	if( ShaderCache::InitializeShaders( m_renderer.get() ) != VK_SUCCESS )
	{
		Log::Error( "Failed to initialize the shaders" );
		return false;
	}
	m_shadersInitialized = true;

	ImGuiLayer::CreateContext();
	ImGui::GetIO().IniFilename = nullptr;
	ApplyUiScale( m_uiScale );
	m_imgui = std::make_unique<ImGuiLayer>( m_renderer );
	if( m_imgui->InitializeBackend( m_window, static_cast<uint32_t>( width ), static_cast<uint32_t>( height ) ) != VK_SUCCESS )
	{
		return false;
	}
	m_imgui->SetClearColor( CLEAR_COLOR, CLEAR_COLOR, CLEAR_COLOR );

	m_preview = std::make_unique<PreviewController>( m_renderer, *m_loader );
	m_context.resolver = &m_resolver;
	m_context.loader = m_loader.get();
	m_context.session = &m_session;
	m_context.settings = &m_settings;
	m_context.animation = &m_animation;
	m_context.playback = &m_playback;
	m_context.uiScale = m_uiScale;
	m_timeline = std::make_unique<Timeline>( m_context );
	UpdateTitle();

	glfwSetFramebufferSizeCallback( m_window, []( GLFWwindow* window, int, int ) { GetApplication( window )->m_framebufferResized = true; } );
	glfwSetWindowCloseCallback( m_window, []( GLFWwindow* window ) {
		// Closing is decided in the main loop, after asking about unsaved changes
		glfwSetWindowShouldClose( window, GLFW_FALSE );
		GetApplication( window )->m_closeRequested = true;
	} );
	glfwSetDropCallback( m_window, []( GLFWwindow* window, int count, const char** paths ) {
		const std::vector<std::string> files( paths, paths + count );
		GetApplication( window )->OnDrop( files );
	} );
	return true;
}

void Application::Shutdown()
{
	if( m_renderer && m_renderer->GetDevice() != nullptr )
	{
		vkDeviceWaitIdle( m_renderer->GetDevice()->GetLogicalDevice() );
	}
	std::string error;
	if( m_window != nullptr && !SaveSettings( GetDefaultSettingsPath(), m_settings, error ) )
	{
		Log::Warning( "%s", error.c_str() );
	}
	m_timeline.reset();
	m_preview.reset();
	m_imgui.reset();
	if( m_shadersInitialized )
	{
		ShaderCache::ReleaseShaders( m_renderer.get() );
		m_shadersInitialized = false;
	}
	m_renderer.reset();
	if( m_window != nullptr )
	{
		glfwDestroyWindow( m_window );
		m_window = nullptr;
		glfwTerminate();
	}
}

void Application::ApplyUiScale( float scale )
{
	auto& io = ImGui::GetIO();
	io.Fonts->Clear();
	ImFontConfig config;
	config.SizePixels = BASE_FONT_SIZE * scale;
	config.OversampleH = 2;
	config.OversampleV = 2;
	io.Fonts->AddFontDefault( &config );
	io.Fonts->Build();

	auto& style = ImGui::GetStyle();
	style = ImGuiStyle();
	ImGui::StyleColorsDark( &style );
	style.FrameRounding = FRAME_ROUNDING;
	style.WindowRounding = 0.f;
	style.ChildRounding = 0.f;
	style.ScaleAllSizes( scale );
	m_uiScale = scale;
	m_context.uiScale = scale;
}

void Application::OnFramebufferResize()
{
	m_framebufferResized = false;
	int width = 0;
	int height = 0;
	glfwGetFramebufferSize( m_window, &width, &height );
	m_minimized = width == 0 || height == 0;
	if( m_minimized )
	{
		return;
	}
	m_renderer->PreResize();
	m_renderer->ReleaseSurface();
	glfwCreateWindowSurface( m_renderer->GetVulkanInstance(), m_window, nullptr, m_renderer->GetSurface() );
	m_renderer->Resize( static_cast<uint32_t>( width ), static_cast<uint32_t>( height ) );
	m_imgui->SetRenderSize( static_cast<uint32_t>( width ), static_cast<uint32_t>( height ) );
}

void Application::OnDrop( const std::vector<std::string>& paths )
{
	for( const auto& path : paths )
	{
		if( HasExtension( path, FILE_EXTENSION ) )
		{
			OpenFile( path );
			return;
		}
		if( HasExtension( path, ".cmf" ) )
		{
			// The first CMF file is the animation file, later ones are preview meshes
			const auto reference = m_resolver.MakeReference( std::filesystem::u8path( path ) );
			if( m_session.GetData().cmfPath.empty() )
			{
				m_session.SetCmfPath( reference );
			}
			else
			{
				m_session.AddPreviewMesh( reference );
			}
		}
	}
}

void Application::Run()
{
	double time = glfwGetTime();
	while( !m_quit )
	{
		glfwPollEvents();
		if( m_closeRequested )
		{
			m_closeRequested = false;
			m_quit = ConfirmDiscardChanges();
			continue;
		}
		if( m_framebufferResized )
		{
			OnFramebufferResize();
		}
		if( m_minimized )
		{
			glfwWaitEvents();
			continue;
		}
		const double now = glfwGetTime();
		const auto deltaTime = static_cast<float>( now - time );
		time = now;

		if( m_pendingUiScale > 0.f && m_pendingUiScale != m_uiScale )
		{
			ApplyUiScale( m_pendingUiScale );
			ImGuiLayer::UpdateFontsTexture();
		}
		m_pendingUiScale = 0.f;
		const auto& data = m_session.GetData();
		m_animation.Update( *m_loader, data.cmfPath, m_session.GetAnimationName() );
		m_preview->BeginFrame();
		ImGuiLayer::BeginFrame();
		DrawUi();
		// An edit can't stay open once nothing is being edited, for example when the edited item disappeared
		while( m_session.IsEditing() && !ImGui::IsAnyItemActive() && !m_timeline->IsInteracting() && !ImGui::IsMouseDown( ImGuiMouseButton_Left ) )
		{
			m_session.EndEdit();
		}
		UpdatePlayback( deltaTime );
		m_preview->Update( deltaTime, m_session.GetData(), m_animation, m_playback.time );

		if( !RenderFrame() )
		{
			break;
		}
		UpdateTitle();
	}
}

void Application::UpdatePlayback( float deltaTime )
{
	const auto end = m_timeline->GetEndTime();
	if( !m_playback.playing || !( end > 0.f ) )
	{
		m_playback.playing = m_playback.playing && end > 0.f;
		return;
	}
	const auto from = m_playback.time;
	auto to = from + deltaTime * m_playback.speed;
	bool wrapped = false;
	if( to >= end )
	{
		if( m_playback.loop )
		{
			to = std::fmod( to, end );
			wrapped = true;
		}
		else
		{
			to = end;
			m_playback.playing = false;
		}
	}
	m_playback.time = to;
	m_timeline->OnPlayed( from, to, wrapped );
}

bool Application::RenderFrame()
{
	if( m_renderer->BeginCompute() != VK_SUCCESS )
	{
		Log::Error( "Failed to begin the compute pass" );
		return false;
	}
	m_preview->PrePass();
	if( m_renderer->EndCompute() != VK_SUCCESS || m_renderer->BeginRender() != VK_SUCCESS )
	{
		Log::Error( "Failed to begin rendering" );
		return false;
	}
	m_preview->Render();
	m_imgui->Render();
	if( m_renderer->EndRender() != VK_SUCCESS )
	{
		Log::Error( "Failed to end rendering" );
		return false;
	}
	return true;
}

void Application::UpdateTitle()
{
	auto title = GetDocumentName( m_session ) + ( m_session.IsModified() ? "*" : "" ) + " - " + APPLICATION_NAME;
	if( title != m_title )
	{
		m_title = std::move( title );
		glfwSetWindowTitle( m_window, m_title.c_str() );
	}
}

// Commands

bool Application::ConfirmDiscardChanges()
{
	if( !m_session.IsModified() )
	{
		return true;
	}
	switch( editorcommon::dialogs::AskSaveChanges( GetDocumentName( m_session ) ) )
	{
	case editorcommon::dialogs::Answer::Yes:
		return SaveDocument( false );
	case editorcommon::dialogs::Answer::No:
		return true;
	case editorcommon::dialogs::Answer::Cancel:
		break;
	}
	return false;
}

void Application::NewDocument()
{
	if( !ConfirmDiscardChanges() )
	{
		return;
	}
	m_session.New();
	m_playback = {};
}

void Application::OpenDocument()
{
	if( !ConfirmDiscardChanges() )
	{
		return;
	}
	if( const auto path = editorcommon::dialogs::OpenFile( "Open Animation Markers", { "*.cam" }, "Animation Markers (*.cam)" ) )
	{
		LoadDocument( *path );
	}
}

void Application::OpenFile( const std::string& path )
{
	if( ConfirmDiscardChanges() )
	{
		LoadDocument( path );
	}
}

void Application::LoadDocument( const std::string& path )
{
	std::string error;
	std::vector<std::string> warnings;
	if( !m_session.Load( std::filesystem::u8path( path ), error, &warnings ) )
	{
		editorcommon::dialogs::ShowError( error );
		auto& recent = m_settings.recentFiles;
		recent.erase( std::remove( recent.begin(), recent.end(), path ), recent.end() );
		return;
	}
	m_playback.time = 0.f;
	m_playback.playing = false;
	m_timeline->Fit();
	m_settings.AddRecentFile( path );
	m_context.SetStatus( "Opened " + path );
	if( !warnings.empty() )
	{
		editorcommon::dialogs::ShowWarning( "The file was opened with problems:" + JoinLines( warnings ) );
	}
}

bool Application::SaveDocument( bool askForPath )
{
	const auto& data = m_session.GetData();
	if( data.cmfPath.empty() )
	{
		editorcommon::dialogs::ShowError( "Set the CMF file of the animations in the File panel before saving." );
		return false;
	}
	auto path = m_session.GetFilePath();
	if( askForPath || path.empty() )
	{
		auto defaultPath = path;
		if( defaultPath.empty() )
		{
			// Named after the CMF file, whose animations the file holds the markers of
			defaultPath = std::filesystem::u8path( data.cmfPath ).stem();
			defaultPath += FILE_EXTENSION;
		}
		const auto chosen = editorcommon::dialogs::SaveFile( "Save Animation Markers", defaultPath.u8string(), "*.cam", "Animation Markers (*.cam)" );
		if( !chosen )
		{
			return false;
		}
		path = std::filesystem::u8path( *chosen );
	}
	std::string error;
	if( !m_session.Save( path, error ) )
	{
		editorcommon::dialogs::ShowError( error );
		return false;
	}
	m_settings.AddRecentFile( path.u8string() );
	m_context.SetStatus( "Saved " + path.u8string() );
	return true;
}

void Application::Undo()
{
	if( !m_session.Undo() )
	{
		m_context.SetStatus( "Nothing to undo" );
	}
}

void Application::Redo()
{
	if( !m_session.Redo() )
	{
		m_context.SetStatus( "Nothing to redo" );
	}
}

void Application::Copy( bool cut )
{
	const auto text = m_session.CopySelection();
	if( text.empty() )
	{
		return;
	}
	ImGui::SetClipboardText( text.c_str() );
	if( cut )
	{
		m_session.DeleteSelection();
	}
}

void Application::Paste()
{
	const char* text = ImGui::GetClipboardText();
	std::string error;
	if( !m_session.Paste( text != nullptr ? text : "", m_playback.time, error ) )
	{
		m_context.SetStatus( error, true );
	}
}

void Application::AddMarkerAtPlayhead()
{
	if( m_session.GetAnimation() == nullptr )
	{
		m_context.SetStatus( "Add an animation in the File panel first", true );
		return;
	}
	const ScopedEdit edit( m_session );
	const auto& tracks = m_session.GetTracks();
	const auto track = tracks.empty() ? m_session.AddTrack() : std::min( m_session.GetSelection().track.value_or( 0 ), static_cast<uint32_t>( tracks.size() - 1 ) );
	m_session.AddMarker( track, m_playback.time );
}

void Application::Nudge( float steps )
{
	const auto delta = steps * m_timeline->GetGridStep();
	if( m_session.GetSelection().items.empty() )
	{
		m_playback.time = std::max( m_playback.time + delta, 0.f );
		return;
	}
	m_session.MoveSelection( delta );
}

void Application::ReloadAssets()
{
	m_loader->Flush();
	m_animation.Reload();
	m_preview->Reload();
}

void Application::ApplyPrefixes()
{
	m_resolver.SetPrefixes( m_prefixes );
	std::string saveError;
	if( !editorcommon::SavePrefixes( editorcommon::GetSharedPrefixesPath(), m_prefixes, saveError ) )
	{
		m_context.SetStatus( saveError, true );
	}
	ReloadAssets();
}

void Application::HandleShortcuts()
{
	if( ImGui::Shortcut( ImGuiMod_Ctrl | ImGuiKey_N, ImGuiInputFlags_RouteGlobal ) )
	{
		NewDocument();
	}
	if( ImGui::Shortcut( ImGuiMod_Ctrl | ImGuiKey_O, ImGuiInputFlags_RouteGlobal ) )
	{
		OpenDocument();
	}
	if( ImGui::Shortcut( ImGuiMod_Ctrl | ImGuiKey_S, ImGuiInputFlags_RouteGlobal ) )
	{
		SaveDocument( false );
	}
	if( ImGui::Shortcut( ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S, ImGuiInputFlags_RouteGlobal ) )
	{
		SaveDocument( true );
	}
	if( ImGui::GetIO().WantTextInput || ImGui::IsAnyItemActive() )
	{
		return;
	}
	if( ImGui::GetIO().KeyCtrl )
	{
		HandleEditShortcuts();
	}
	else
	{
		HandlePlaybackShortcuts();
	}
}

void Application::HandleEditShortcuts()
{
	if( KeyPressed( ImGuiKey_Z ) )
	{
		ImGui::GetIO().KeyShift ? Redo() : Undo();
	}
	if( KeyPressed( ImGuiKey_Y ) )
	{
		Redo();
	}
	if( KeyPressed( ImGuiKey_C ) )
	{
		Copy( false );
	}
	if( KeyPressed( ImGuiKey_X ) )
	{
		Copy( true );
	}
	if( KeyPressed( ImGuiKey_V ) )
	{
		Paste();
	}
	if( KeyPressed( ImGuiKey_A ) )
	{
		m_session.SelectAll();
	}
}

void Application::HandlePlaybackShortcuts()
{
	if( KeyPressed( ImGuiKey_Delete ) )
	{
		m_session.DeleteSelection();
	}
	if( KeyPressed( ImGuiKey_Escape ) )
	{
		m_session.ClearSelection();
	}
	if( KeyPressed( ImGuiKey_M ) )
	{
		AddMarkerAtPlayhead();
	}
	if( KeyPressed( ImGuiKey_Space ) )
	{
		m_playback.playing = !m_playback.playing;
		if( m_playback.playing && m_playback.time >= m_timeline->GetEndTime() )
		{
			m_playback.time = 0.f;
		}
	}
	if( KeyPressed( ImGuiKey_Home ) )
	{
		m_playback.time = 0.f;
	}
	if( KeyPressed( ImGuiKey_End ) )
	{
		m_playback.time = m_timeline->GetEndTime();
	}
	for( const bool next : { false, true } )
	{
		if( KeyPressed( next ? ImGuiKey_RightBracket : ImGuiKey_LeftBracket, true ) )
		{
			if( const auto time = m_timeline->FindNeighbor( next ) )
			{
				m_playback.time = *time;
			}
		}
	}
	if( KeyPressed( ImGuiKey_LeftArrow, true ) )
	{
		Nudge( -1.f );
	}
	if( KeyPressed( ImGuiKey_RightArrow, true ) )
	{
		Nudge( 1.f );
	}
}

// UI

void Application::DrawUi()
{
	HandleShortcuts();
	DrawMenuBar();
	DrawLayout();
	if( m_prefixesWindow.Draw( m_uiScale, m_prefixes ) )
	{
		ApplyPrefixes();
	}
}

void Application::DrawMenuBar()
{
	if( !ImGui::BeginMainMenuBar() )
	{
		return;
	}
	DrawFileMenu();
	DrawEditMenu();
	DrawViewMenu();
	if( ImGui::BeginMenu( "Settings" ) )
	{
		if( ImGui::MenuItem( "Path Prefixes..." ) )
		{
			// Another editor may have changed the shared prefixes
			std::vector<std::string> errors;
			m_prefixesWindow.Open( editorcommon::LoadSharedPrefixes( editorcommon::GetSharedPrefixesPath(), m_prefixes, errors ) );
		}
		ImGui::EndMenu();
	}
	ImGui::EndMainMenuBar();
}

void Application::DrawFileMenu()
{
	if( !ImGui::BeginMenu( "File" ) )
	{
		return;
	}
	if( ImGui::MenuItem( "New", "Ctrl+N" ) )
	{
		NewDocument();
	}
	if( ImGui::MenuItem( "Open...", "Ctrl+O" ) )
	{
		OpenDocument();
	}
	if( ImGui::BeginMenu( "Open Recent", !m_settings.recentFiles.empty() ) )
	{
		// Copy: opening a file changes the list
		const auto recentFiles = m_settings.recentFiles;
		for( const auto& file : recentFiles )
		{
			if( ImGui::MenuItem( file.c_str() ) )
			{
				OpenFile( file );
			}
		}
		ImGui::EndMenu();
	}
	ImGui::Separator();
	if( ImGui::MenuItem( "Save", "Ctrl+S" ) )
	{
		SaveDocument( false );
	}
	if( ImGui::MenuItem( "Save As...", "Ctrl+Shift+S" ) )
	{
		SaveDocument( true );
	}
	ImGui::Separator();
	if( ImGui::MenuItem( "Reload Assets" ) )
	{
		ReloadAssets();
	}
	ImGui::Separator();
	if( ImGui::MenuItem( "Exit" ) )
	{
		m_closeRequested = true;
	}
	ImGui::EndMenu();
}

void Application::DrawEditMenu()
{
	if( !ImGui::BeginMenu( "Edit" ) )
	{
		return;
	}
	if( ImGui::MenuItem( "Undo", "Ctrl+Z", false, m_session.CanUndo() ) )
	{
		Undo();
	}
	if( ImGui::MenuItem( "Redo", "Ctrl+Y", false, m_session.CanRedo() ) )
	{
		Redo();
	}
	ImGui::Separator();
	const bool hasSelection = !m_session.GetSelection().items.empty();
	if( ImGui::MenuItem( "Cut", "Ctrl+X", false, hasSelection ) )
	{
		Copy( true );
	}
	if( ImGui::MenuItem( "Copy", "Ctrl+C", false, hasSelection ) )
	{
		Copy( false );
	}
	if( ImGui::MenuItem( "Paste", "Ctrl+V" ) )
	{
		Paste();
	}
	if( ImGui::MenuItem( "Delete", "Del", false, hasSelection ) )
	{
		m_session.DeleteSelection();
	}
	ImGui::Separator();
	if( ImGui::MenuItem( "Select All", "Ctrl+A" ) )
	{
		m_session.SelectAll();
	}
	ImGui::Separator();
	const bool hasAnimation = m_session.GetAnimation() != nullptr;
	if( ImGui::MenuItem( "Add Track", nullptr, false, hasAnimation ) )
	{
		m_session.AddTrack();
	}
	if( ImGui::MenuItem( "Add Marker at Playhead", "M", false, hasAnimation ) )
	{
		AddMarkerAtPlayhead();
	}
	ImGui::EndMenu();
}

void Application::DrawViewMenu()
{
	if( !ImGui::BeginMenu( "View" ) )
	{
		return;
	}
	if( ImGui::MenuItem( "Fit Timeline" ) )
	{
		m_timeline->Fit();
	}
	ImGui::Separator();
	float scale = m_uiScale;
	if( ImGui::MenuItem( "Larger UI" ) )
	{
		scale += UI_SCALE_STEP;
		m_settings.uiScale = scale;
	}
	if( ImGui::MenuItem( "Smaller UI" ) )
	{
		scale -= UI_SCALE_STEP;
		m_settings.uiScale = scale;
	}
	if( ImGui::MenuItem( "Default UI Size" ) )
	{
		float contentScaleX = 1.f;
		float contentScaleY = 1.f;
		glfwGetWindowContentScale( m_window, &contentScaleX, &contentScaleY );
		scale = contentScaleX;
		m_settings.uiScale = 0.f;
	}
	scale = std::clamp( scale, MIN_UI_SCALE, MAX_UI_SCALE );
	if( scale != m_uiScale )
	{
		// Fonts can't change during a frame, the scale is applied before the next one
		m_pendingUiScale = scale;
	}
	ImGui::EndMenu();
}

void Application::Splitter( const char* id, bool vertical, float length, float& size, float minSize, float maxSize ) const
{
	const auto thickness = SPLITTER_THICKNESS * m_uiScale;
	ImGui::InvisibleButton( id, vertical ? ImVec2{ thickness, length } : ImVec2{ length, thickness } );
	if( ImGui::IsItemHovered() || ImGui::IsItemActive() )
	{
		ImGui::SetMouseCursor( vertical ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS );
	}
	if( ImGui::IsItemActive() )
	{
		const auto delta = vertical ? ImGui::GetIO().MouseDelta.x : ImGui::GetIO().MouseDelta.y;
		size = std::clamp( size + delta / m_uiScale, minSize, std::max( minSize, maxSize ) );
	}
}

void Application::DrawStatusBar()
{
	if( !m_context.status.empty() && ImGui::GetTime() - m_context.statusTime < STATUS_DURATION )
	{
		ImGui::TextColored( m_context.statusIsError ? ERROR_TEXT_COLOR : STATUS_TEXT_COLOR, "%s", m_context.status.c_str() );
		return;
	}
	const auto& tracks = m_session.GetTracks();
	size_t markers = 0;
	size_t ranges = 0;
	for( const auto& track : tracks )
	{
		markers += track.markers.size();
		ranges += track.ranges.size();
	}
	const auto path = m_session.GetFilePath().empty() ? std::string( "Untitled" ) : m_session.GetFilePath().u8string();
	const auto animation = m_session.GetAnimationName().empty() ? std::string( "no animation" ) : m_session.GetAnimationName();
	ImGui::TextDisabled( "%s | %zu animations | %s: %zu tracks, %zu markers, %zu ranges | %s", path.c_str(), m_session.GetData().animations.size(), animation.c_str(), tracks.size(), markers, ranges, m_animation.GetError().empty() ? "animation ready" : m_animation.GetError().c_str() );
}

void Application::DrawLayout()
{
	const auto* viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos( viewport->WorkPos );
	ImGui::SetNextWindowSize( viewport->WorkSize );
	constexpr auto hostFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse;
	ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, { HOST_PADDING * m_uiScale, HOST_PADDING * m_uiScale } );
	ImGui::PushStyleVar( ImGuiStyleVar_ItemSpacing, { 0.f, 0.f } );
	ImGui::Begin( "##host", nullptr, hostFlags );
	ImGui::PopStyleVar( 2 );

	const auto scale = m_uiScale;
	const auto& style = ImGui::GetStyle();
	const auto spacing = style.ItemSpacing;
	const auto statusHeight = ImGui::GetTextLineHeight();
	const auto available = ImGui::GetContentRegionAvail();
	const auto splitter = SPLITTER_THICKNESS * scale;
	auto& settings = m_settings;
	// Rows: main area, splitter, timeline and status line, separated by item spacing
	const auto rowsHeight = ( available.y - statusHeight - splitter - 3.f * spacing.y ) / scale;
	settings.timelineHeight = std::clamp( settings.timelineHeight, MIN_PANEL_SIZE, std::max( MIN_PANEL_SIZE, rowsHeight - MIN_PANEL_SIZE ) );
	const auto timelineHeight = settings.timelineHeight * scale;
	const auto mainHeight = std::max( rowsHeight * scale - timelineHeight, MIN_PANEL_SIZE * scale );
	// Columns: left, splitter, center, splitter, right, separated by item spacing
	const auto columnsWidth = available.x - 2.f * splitter - 4.f * spacing.x;
	const auto maxSide = ( columnsWidth - MIN_PREVIEW_WIDTH * scale ) / scale;
	settings.leftPanelWidth = std::clamp( settings.leftPanelWidth, MIN_PANEL_SIZE, std::max( MIN_PANEL_SIZE, maxSide - settings.rightPanelWidth ) );
	settings.rightPanelWidth = std::clamp( settings.rightPanelWidth, MIN_PANEL_SIZE, std::max( MIN_PANEL_SIZE, maxSide - settings.leftPanelWidth ) );
	const auto leftWidth = settings.leftPanelWidth * scale;
	const auto rightWidth = settings.rightPanelWidth * scale;
	const auto centerWidth = std::max( columnsWidth - leftWidth - rightWidth, 1.f );
	const auto panelFlags = ImGuiChildFlags_Borders;

	// Left: the animation and the preview meshes
	ImGui::BeginChild( "File", { leftWidth, mainHeight }, panelFlags );
	ImGui::SeparatorText( "File" );
	m_filePanel.Draw( m_context );
	ImGui::EndChild();
	ImGui::SameLine();
	Splitter( "##leftSplitter", true, mainHeight, settings.leftPanelWidth, MIN_PANEL_SIZE, maxSide - settings.rightPanelWidth );
	ImGui::SameLine();

	// Center: the preview
	ImGui::BeginChild( "Preview", { centerWidth, mainHeight }, panelFlags, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse );
	m_preview->DrawViewport( m_animation );
	ImGui::EndChild();
	ImGui::SameLine();
	{
		// Dragging the right splitter changes the width of the right column, which grows to the left
		float invertedWidth = -settings.rightPanelWidth;
		Splitter( "##rightSplitter", true, mainHeight, invertedWidth, -( maxSide - settings.leftPanelWidth ), -MIN_PANEL_SIZE );
		settings.rightPanelWidth = -invertedWidth;
	}
	ImGui::SameLine();

	// Right: the selection
	ImGui::BeginChild( "Properties", { rightWidth, mainHeight }, panelFlags );
	ImGui::SeparatorText( "Properties" );
	m_properties.Draw( m_context );
	ImGui::EndChild();

	// Bottom: timeline, which grows upwards, and status
	{
		float invertedHeight = -settings.timelineHeight;
		Splitter( "##timelineSplitter", false, available.x, invertedHeight, -( rowsHeight - MIN_PANEL_SIZE ), -MIN_PANEL_SIZE );
		settings.timelineHeight = -invertedHeight;
	}
	ImGui::PushStyleVar( ImGuiStyleVar_ItemSpacing, spacing );
	ImGui::BeginChild( "Timeline", { 0.f, timelineHeight }, panelFlags, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse );
	m_timeline->Draw();
	ImGui::EndChild();
	ImGui::PopStyleVar();
	DrawStatusBar();
	ImGui::End();
}

}

// NOLINTEND(cppcoreguidelines-pro-type-vararg)
