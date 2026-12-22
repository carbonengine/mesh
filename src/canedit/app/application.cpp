// Copyright © 2026 CCP ehf.

#include "application.h"

#include "activityHighlight.h"
#include "blendSpaces.h"
#include "networkDialogs.h"
#include "userSettings.h"
#include "nodeInfo.h"

#include "rendering/vulkan/shadercache.h"

#include <imgui_internal.h>

#include <algorithm>
#include <filesystem>

// ImGui uses C-style variadic functions for formatted text
// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)

namespace canedit
{
namespace
{

constexpr int INITIAL_WIDTH = 1920;
constexpr int INITIAL_HEIGHT = 1080;
constexpr float BASE_FONT_SIZE = 15.f;
constexpr float MIN_UI_SCALE = 0.5f;
constexpr float MAX_UI_SCALE = 3.f;
constexpr float UI_SCALE_STEP = 0.1f;
constexpr float SPLITTER_THICKNESS = 6.f;
constexpr float MIN_PANEL_SIZE = 120.f;
constexpr float MIN_CANVAS_WIDTH = 200.f;
/** Part of the center panel taken by the graph of the Blend1D and Blend2D views; the table of animations gets the rest. */
constexpr float BLEND_1D_GRAPH_HEIGHT = 0.55f;
/** Seconds a status message stays visible. */
constexpr double STATUS_DURATION = 8.0;
constexpr float CLEAR_COLOR = 0.08f;
constexpr float FRAME_ROUNDING = 3.f;
/** Padding of the host window around the panels, unscaled. */
constexpr float HOST_PADDING = 4.f;
constexpr ImVec4 ERROR_TEXT_COLOR = { 1.f, 0.45f, 0.4f, 1.f };
/** Extension of exported animation networks. */
constexpr const char* CAN_EXTENSION = ".can";

Application* GetApplication( GLFWwindow* window )
{
	return static_cast<Application*>( glfwGetWindowUserPointer( window ) );
}

std::string GetDocumentName( const Document& document )
{
	const auto& path = document.GetFilePath();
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

/** Describes a shown pose: the title of the node and, for nodes with several outputs, the name of the output. */
std::string DescribeShownPose( const Document& document, const ShownPose& pose )
{
	const auto* graph = document.FindGraph( pose.graph );
	if( graph == nullptr || !graph->IsValid( pose.output.node ) )
	{
		return "?";
	}
	auto text = GetNodeTitle( *graph, pose.output.node );
	if( graph->GetOutputCount( pose.output.node ) > 1 )
	{
		text += " > " + graph->GetOutputName( pose.output );
	}
	return text;
}
}

Application::Application()
{
	m_loader = std::make_unique<editorcommon::FileAssetLoader>( m_resolver );
	m_document = std::make_unique<Document>( *m_loader, m_resolver );
	m_session = std::make_unique<EditorSession>( *m_document );
}

Application::~Application()
{
	Shutdown();
}

bool Application::Initialize()
{
	dialogs::SetApplicationName( "CanEdit" );
	std::string error;
	if( !LoadSettings( GetDefaultSettingsPath(), m_settings, error ) )
	{
		Log::Warning( "%s", error.c_str() );
	}
	std::vector<std::string> prefixErrors;
	m_prefixes = editorcommon::LoadSharedPrefixes( editorcommon::GetSharedPrefixesPath(), m_settings.legacyPrefixes, prefixErrors );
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
	m_window = glfwCreateWindow( INITIAL_WIDTH, INITIAL_HEIGHT, "CanEdit", nullptr, nullptr );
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
	if( m_renderer->CreateInstance( extensions, "CanEdit" ) != VK_SUCCESS )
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
	m_context.document = m_document.get();
	m_context.session = m_session.get();
	m_context.settings = &m_settings;
	m_context.preview = m_preview.get();
	m_canvas = std::make_unique<GraphCanvas>( m_context );
	m_stateCanvas = std::make_unique<StateMachineCanvas>( m_context );
	m_blend1DCanvas = std::make_unique<Blend1DCanvas>( m_context );
	m_blend2DCanvas = std::make_unique<Blend2DCanvas>( m_context );

	m_document->New();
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
	m_canvas.reset();
	m_stateCanvas.reset();
	m_blend1DCanvas.reset();
	m_blend2DCanvas.reset();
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
		if( HasExtension( path, Document::FILE_EXTENSION ) || HasExtension( path, CAN_EXTENSION ) )
		{
			OpenFile( path );
			return;
		}
		if( HasExtension( path, ".cmf" ) )
		{
			const ScopedEdit edit( *m_session );
			m_document->AddPreviewMesh( m_resolver.MakeReference( std::filesystem::u8path( path ) ) );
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
		m_preview->BeginFrame();
		ImGuiLayer::BeginFrame();
		DrawUi();
		if( !m_context.openRequest.empty() )
		{
			// The document can't be replaced while the panels draw it
			const auto path = std::move( m_context.openRequest );
			m_context.openRequest.clear();
			OpenFile( path );
		}
		// An edit can't stay open once nothing is being edited, for example when the edited item disappeared
		while( m_session->IsEditing() && !ImGui::IsAnyItemActive() && !m_canvas->IsInteracting() && !m_stateCanvas->IsInteracting() && !ImGui::IsMouseDown( ImGuiMouseButton_Left ) )
		{
			m_session->EndEdit();
		}
		// The node of the shown output may have been removed, or its interface socket may no longer be a pose
		const auto& shownPose = m_session->GetShownPose();
		if( shownPose && !IsShownPoseValid( *m_document, *shownPose ) )
		{
			m_session->HidePose();
			m_context.SetStatus( "Stopped showing the pose: its output was removed" );
		}
		m_preview->Update( deltaTime, *m_document, m_session->GetShownPose() );
		if( m_highlightSyncGroups )
		{
			m_syncHighlight.Update( *m_document, *m_preview );
		}
		m_context.syncHighlight = m_highlightSyncGroups ? &m_syncHighlight : nullptr;

		if( !RenderFrame() )
		{
			break;
		}
		UpdateTitle();
	}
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
	auto title = GetDocumentName( *m_document ) + ( m_document->IsModified() ? "*" : "" ) + " - CanEdit";
	if( title != m_title )
	{
		m_title = std::move( title );
		glfwSetWindowTitle( m_window, m_title.c_str() );
	}
}

bool Application::ConfirmDiscardChanges()
{
	if( !m_document->IsModified() )
	{
		return true;
	}
	switch( dialogs::AskSaveChanges( GetDocumentName( *m_document ) ) )
	{
	case dialogs::Answer::Yes:
		return SaveDocument( false );
	case dialogs::Answer::No:
		return true;
	case dialogs::Answer::Cancel:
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
	m_document->New();
	m_session->Reset();
	m_preview->Reload();
}

void Application::OpenDocument()
{
	if( !ConfirmDiscardChanges() )
	{
		return;
	}
	if( const auto path = dialogs::OpenNetwork() )
	{
		LoadDocument( *path );
	}
}

void Application::OpenFile( const std::string& path )
{
	// CAN files are rejected by LoadDocument, there is no need to ask about unsaved changes
	if( HasExtension( path, CAN_EXTENSION ) || ConfirmDiscardChanges() )
	{
		LoadDocument( path );
	}
}

void Application::LoadDocument( const std::string& path )
{
	if( HasExtension( path, CAN_EXTENSION ) )
	{
		dialogs::ShowError( "'" + path + "' is an exported animation network, which can't be opened. Open the network document (" + Document::FILE_EXTENSION + ") it was exported from instead." );
		return;
	}
	std::string error;
	std::vector<std::string> warnings;
	if( !m_document->LoadFile( std::filesystem::u8path( path ), error, &warnings ) )
	{
		dialogs::ShowError( error );
		m_settings.recentFiles.erase( std::remove( m_settings.recentFiles.begin(), m_settings.recentFiles.end(), path ), m_settings.recentFiles.end() );
		return;
	}
	m_session->Reset();
	m_preview->Reload();
	m_settings.AddRecentFile( path );
	m_context.SetStatus( "Opened " + path );
	if( !warnings.empty() )
	{
		dialogs::ShowWarning( "Parts of the document were skipped:" + JoinLines( warnings ) );
	}
}


bool Application::SaveDocument( bool askForPath )
{
	auto path = m_document->GetFilePath();
	if( askForPath || path.empty() )
	{
		const auto chosen = dialogs::SaveNetwork( path.u8string() );
		if( !chosen )
		{
			return false;
		}
		path = std::filesystem::u8path( *chosen );
	}
	std::string error;
	if( !m_document->SaveFile( path, error ) )
	{
		dialogs::ShowError( error );
		return false;
	}
	m_settings.AddRecentFile( path.u8string() );
	m_context.SetStatus( "Saved " + path.u8string() );
	return true;
}

void Application::ExportDocument( bool askForPath )
{
	auto path = m_document->GetExportPath();
	if( askForPath || path.empty() )
	{
		auto defaultPath = path;
		if( defaultPath.empty() && !m_document->GetFilePath().empty() )
		{
			defaultPath = m_document->GetFilePath();
			defaultPath.replace_extension( ".can" );
		}
		const auto chosen = dialogs::ExportNetwork( defaultPath.u8string() );
		if( !chosen )
		{
			return;
		}
		std::error_code ec;
		path = std::filesystem::absolute( std::filesystem::u8path( *chosen ), ec );
		if( ec )
		{
			path = std::filesystem::u8path( *chosen );
		}
	}
	std::string error;
	if( !m_document->Export( path, error ) )
	{
		dialogs::ShowError( error );
		return;
	}
	m_document->SetExportPath( path );
	m_context.SetStatus( "Exported " + path.u8string() );
}

void Application::Undo()
{
	if( !m_session->Undo() )
	{
		m_context.SetStatus( "Nothing to undo" );
	}
}

void Application::Redo()
{
	if( !m_session->Redo() )
	{
		m_context.SetStatus( "Nothing to redo" );
	}
}

void Application::HandleGlobalShortcuts()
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
	if( ImGui::Shortcut( ImGuiMod_Ctrl | ImGuiKey_E, ImGuiInputFlags_RouteGlobal ) )
	{
		ExportDocument( false );
	}
	if( ImGui::Shortcut( ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_E, ImGuiInputFlags_RouteGlobal ) )
	{
		ExportDocument( true );
	}
	// Escape closes open popups first
	if( m_session->GetShownPose() && !ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen( "", ImGuiPopupFlags_AnyPopupId ) && ImGui::IsKeyPressed( ImGuiKey_Escape, false ) )
	{
		m_session->HidePose();
	}
	if( !ImGui::GetIO().WantTextInput )
	{
		if( ImGui::Shortcut( ImGuiMod_Ctrl | ImGuiKey_Z, ImGuiInputFlags_RouteGlobal ) )
		{
			Undo();
		}
		if( ImGui::Shortcut( ImGuiMod_Ctrl | ImGuiKey_Y, ImGuiInputFlags_RouteGlobal ) || ImGui::Shortcut( ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, ImGuiInputFlags_RouteGlobal ) )
		{
			Redo();
		}
	}
}

void Application::DrawUi()
{
	HandleGlobalShortcuts();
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
	if( ImGui::MenuItem( "Export", "Ctrl+E" ) )
	{
		ExportDocument( false );
	}
	if( ImGui::MenuItem( "Export As...", "Ctrl+Shift+E" ) )
	{
		ExportDocument( true );
	}
	ImGui::Separator();
	if( ImGui::MenuItem( "Reload Assets" ) )
	{
		m_loader->Flush();
		m_session->Reload();
		m_preview->Reload();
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
	const bool canEdit = m_session->CanEdit();
	if( ImGui::MenuItem( "Undo", "Ctrl+Z", false, m_session->CanUndo() ) )
	{
		Undo();
	}
	if( ImGui::MenuItem( "Redo", "Ctrl+Y", false, m_session->CanRedo() ) )
	{
		Redo();
	}
	ImGui::Separator();
	const bool hasSelection = !m_session->GetSelection().empty();
	if( ImGui::MenuItem( "Cut", "Ctrl+X", false, canEdit && hasSelection ) )
	{
		m_canvas->CopyToClipboard( true );
	}
	if( ImGui::MenuItem( "Copy", "Ctrl+C", false, hasSelection ) )
	{
		m_canvas->CopyToClipboard( false );
	}
	if( ImGui::MenuItem( "Paste", "Ctrl+V", false, canEdit ) )
	{
		m_canvas->PasteFromClipboard();
	}
	const bool hasStateSelection = !m_session->GetSelectedStates().empty() || m_session->GetSelectedTransition() || m_session->GetSelectedSignal();
	if( ImGui::MenuItem( "Delete", "Del", false, canEdit && ( hasSelection || m_session->GetSelectedEdge() || hasStateSelection ) ) )
	{
		m_session->DeleteSelection();
	}
	ImGui::Separator();
	if( ImGui::MenuItem( "Select All", "Ctrl+A" ) )
	{
		m_session->SelectAll();
	}
	if( ImGui::MenuItem( "Auto Arrange", nullptr, false, canEdit ) )
	{
		m_session->AutoLayout();
		FrameView( false );
	}
	ImGui::EndMenu();
}

void Application::DrawViewMenu()
{
	if( !ImGui::BeginMenu( "View" ) )
	{
		return;
	}
	if( ImGui::MenuItem( "Frame All", "Home" ) )
	{
		FrameView( false );
	}
	if( ImGui::MenuItem( "Frame Selection", "F" ) )
	{
		FrameView( true );
	}
	const auto& path = m_session->GetGraphPath();
	const char* leaveLabel = "Leave Subgraph";
	if( m_session->GetStateMachine().IsSet() )
	{
		leaveLabel = "Leave State Machine";
	}
	else if( m_session->GetBlendSpace().IsSet() )
	{
		leaveLabel = "Leave Blend Node";
	}
	else if( !path.empty() && path.back().state != NO_STATE )
	{
		leaveLabel = "Leave State";
	}
	if( ImGui::MenuItem( leaveLabel, "Backspace", false, !path.empty() ) )
	{
		m_session->LeaveSubgraph();
	}
	ImGui::Separator();
	ImGui::MenuItem( "Highlight Sync Groups", nullptr, &m_highlightSyncGroups );
	ImGui::MenuItem( "Highlight Active Paths", nullptr, &m_settings.highlightActivePaths );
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

void Application::FrameView( bool selectionOnly )
{
	if( m_session->GetStateMachine().IsSet() )
	{
		m_stateCanvas->FrameStates( selectionOnly );
	}
	else if( !m_session->GetBlendSpace().IsSet() )
	{
		// The blend space views always show all animations
		m_canvas->FrameNodes( selectionOnly );
	}
}

void Application::DrawBreadcrumb()
{
	auto& session = *m_session;
	if( ImGui::SmallButton( "Root" ) )
	{
		session.OpenGraph( {} );
	}
	const auto path = session.GetGraphPath();
	GraphPath partial;
	const auto crumb = [&session]( const std::string& name, const GraphPath& target ) {
		ImGui::SameLine();
		ImGui::TextDisabled( ">" );
		ImGui::SameLine();
		if( ImGui::SmallButton( name.c_str() ) )
		{
			session.OpenGraph( target );
		}
	};
	for( size_t i = 0; i < path.size(); ++i )
	{
		const auto* parent = m_document->FindGraph( partial );
		const auto& step = path[i];
		ImGui::PushID( static_cast<int>( i ) );
		const auto name = parent != nullptr ? GetNodeTitle( *parent, step.node ) : std::string( "?" );
		// A state is shown after its state machine, which opens the state machine view
		partial.push_back( { step.node, NO_STATE } );
		crumb( name, partial );
		if( step.state != NO_STATE )
		{
			partial.back().state = step.state;
			const auto* settings = parent != nullptr ? parent->GetSettings<cmf::AnimationStateMachineSettings>( step.node ) : nullptr;
			ImGui::PushID( "state" );
			crumb( settings != nullptr ? GetStateTitle( *settings, step.state ) : std::string( "?" ), partial );
			ImGui::PopID();
		}
		ImGui::PopID();
	}
}

// Tells which pose the preview shows, below the breadcrumb, with buttons that open its graph and stop showing it
void Application::DrawShownPoseBar()
{
	const auto& pose = m_session->GetShownPose();
	if( !pose )
	{
		return;
	}
	ImGui::TextColored( ImGui::ColorConvertU32ToFloat4( SHOWN_POSE_COLOR ), "Showing pose: %s", DescribeShownPose( *m_document, *pose ).c_str() );
	ImGui::SameLine();
	if( ImGui::SmallButton( "Go to" ) )
	{
		const auto target = *pose;
		m_session->OpenGraph( target.graph );
		m_session->Select( target.output.node );
		FrameView( true );
	}
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "Open the graph of the shown output and select its node" );
	}
	ImGui::SameLine();
	if( ImGui::SmallButton( "Exit##shownPose" ) )
	{
		m_session->HidePose();
	}
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "Show the output of the network in the preview again (Esc)" );
	}
}

// Toggles the sync group highlighting mode; placed at the right end of the breadcrumb row
void Application::DrawSyncGroupToggle()
{
	const char* label = "Sync Groups";
	const auto width = ImGui::CalcTextSize( label ).x + ImGui::GetStyle().FramePadding.x * 2.f;
	ImGui::SameLine();
	ImGui::SetCursorPosX( ImGui::GetCursorPosX() + std::max( 0.f, ImGui::GetContentRegionAvail().x - width ) );
	const bool active = m_highlightSyncGroups;
	if( active )
	{
		ImGui::PushStyleColor( ImGuiCol_Button, ImGui::GetStyleColorVec4( ImGuiCol_ButtonActive ) );
	}
	if( ImGui::SmallButton( label ) )
	{
		m_highlightSyncGroups = !m_highlightSyncGroups;
	}
	if( active )
	{
		ImGui::PopStyleColor();
	}
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "Color animations by sync group and mark the leaders of the preview" );
	}
}

void Application::DrawStatusBar()
{
	if( !m_context.status.empty() && ImGui::GetTime() - m_context.statusTime < STATUS_DURATION )
	{
		const auto color = m_context.statusIsError ? ERROR_TEXT_COLOR : ImVec4( 0.8f, 0.8f, 0.8f, 1.f );
		ImGui::TextColored( color, "%s", m_context.status.c_str() );
	}
	else
	{
		const auto errors = m_document->GetNetwork().GetErrors().size();
		const auto warnings = m_document->GetNetwork().GetWarnings().size() + m_loader->GetErrors().size();
		const auto path = m_document->GetFilePath().empty() ? std::string( "Untitled" ) : m_document->GetFilePath().u8string();
		ImGui::TextDisabled( "%s | %zu errors, %zu warnings | %s", path.c_str(), errors, warnings, m_preview->IsNetworkReady() ? "network ready" : "network not ready" );
	}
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
	const auto timelineHeight = ImGui::GetFrameHeight() + style.WindowPadding.y * 2.f + 2.f;
	const auto available = ImGui::GetContentRegionAvail();
	const auto splitter = SPLITTER_THICKNESS * scale;
	// Rows: main area, splitter gap, time line and status line, separated by item spacing
	const auto mainHeight = std::max( available.y - statusHeight - timelineHeight - splitter - 3.f * spacing.y, MIN_PANEL_SIZE * scale );
	// Columns: left, splitter, center, splitter, right, separated by item spacing
	const auto columnsWidth = available.x - 2.f * splitter - 4.f * spacing.x;
	const auto maxSide = ( columnsWidth - MIN_CANVAS_WIDTH * scale ) / scale;
	auto& settings = m_settings;
	settings.leftPanelWidth = std::clamp( settings.leftPanelWidth, MIN_PANEL_SIZE, std::max( MIN_PANEL_SIZE, maxSide - settings.rightPanelWidth ) );
	settings.rightPanelWidth = std::clamp( settings.rightPanelWidth, MIN_PANEL_SIZE, std::max( MIN_PANEL_SIZE, maxSide - settings.leftPanelWidth ) );
	const auto leftWidth = settings.leftPanelWidth * scale;
	const auto rightWidth = settings.rightPanelWidth * scale;
	const auto centerWidth = std::max( columnsWidth - leftWidth - rightWidth, 1.f );
	const auto panelFlags = ImGuiChildFlags_Borders;

	// Left column: palette and properties
	ImGui::BeginChild( "##left", { leftWidth, mainHeight } );
	{
		const auto height = ImGui::GetContentRegionAvail().y - 2.f * spacing.y;
		settings.paletteHeight = std::clamp( settings.paletteHeight, MIN_PANEL_SIZE, std::max( MIN_PANEL_SIZE, ( height - splitter ) / scale - MIN_PANEL_SIZE ) );
		ImGui::BeginChild( "Palette", { 0.f, settings.paletteHeight * scale }, panelFlags );
		ImGui::SeparatorText( "Nodes" );
		ImGui::BeginDisabled( m_session->GetStateMachine().IsSet() || m_session->GetBlendSpace().IsSet() );
		m_palette.Draw( m_context, *m_canvas );
		ImGui::EndDisabled();
		ImGui::EndChild();
		Splitter( "##paletteSplitter", false, leftWidth, settings.paletteHeight, MIN_PANEL_SIZE, ( height - splitter ) / scale - MIN_PANEL_SIZE );
		ImGui::BeginChild( "Properties", { 0.f, 0.f }, panelFlags );
		ImGui::SeparatorText( "Properties" );
		m_properties.Draw( m_context );
		ImGui::EndChild();
	}
	ImGui::EndChild();
	ImGui::SameLine();
	Splitter( "##leftSplitter", true, mainHeight, settings.leftPanelWidth, MIN_PANEL_SIZE, maxSide - settings.rightPanelWidth );
	ImGui::SameLine();

	// Center: breadcrumb and graph
	ImGui::BeginChild( "##center", { centerWidth, mainHeight }, panelFlags, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse );
	DrawBreadcrumb();
	DrawSyncGroupToggle();
	DrawShownPoseBar();
	ImGui::Spacing();
	if( m_session->GetStateMachine().IsSet() )
	{
		m_stateCanvas->Draw();
	}
	else if( m_session->GetBlendSpace().IsSet() )
	{
		// The weight graph or plane above the table of animations
		const float graphHeight = ImGui::GetContentRegionAvail().y * BLEND_1D_GRAPH_HEIGHT;
		if( GetBlendSpaceDimensions( m_session->GetGraph().GetNode( m_session->GetBlendSpace() )->type ) == 2 )
		{
			m_blend2DCanvas->Draw( graphHeight );
		}
		else
		{
			m_blend1DCanvas->Draw( graphHeight );
		}
		ImGui::Spacing();
		ImGui::BeginChild( "##blend1DAnimations" );
		m_blendSpaceEntries.Draw( m_context );
		ImGui::EndChild();
	}
	else
	{
		m_canvas->Draw();
	}
	ImGui::EndChild();
	ImGui::SameLine();
	{
		// Dragging the right splitter changes the width of the right column, which grows to the left
		float invertedWidth = -settings.rightPanelWidth;
		Splitter( "##rightSplitter", true, mainHeight, invertedWidth, -( maxSide - settings.leftPanelWidth ), -MIN_PANEL_SIZE );
		settings.rightPanelWidth = -invertedWidth;
	}
	ImGui::SameLine();

	// Right column: preview, parameters, signals, marker events (while the preview plays animations with markers) and
	// problems
	ImGui::BeginChild( "##right", { rightWidth, mainHeight } );
	{
		const bool events = m_preview->HasMarkers();
		// Each splitter has item spacing above and below it
		const auto splitterCount = events ? 4.f : 3.f;
		const auto height = ( ImGui::GetContentRegionAvail().y - 2.f * splitterCount * spacing.y - splitterCount * splitter ) / scale;
		const auto eventsHeight = events ? settings.markerEventsHeight : 0.f;
		const auto maxPreview = height - settings.parametersHeight - settings.signalsHeight - eventsHeight - MIN_PANEL_SIZE;
		settings.previewHeight = std::clamp( settings.previewHeight, MIN_PANEL_SIZE, std::max( MIN_PANEL_SIZE, maxPreview ) );
		ImGui::BeginChild( "Preview", { 0.f, settings.previewHeight * scale }, panelFlags, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse );
		if( const auto& pose = m_session->GetShownPose() )
		{
			ImGui::TextColored( ImGui::ColorConvertU32ToFloat4( SHOWN_POSE_COLOR ), "Pose: %s", DescribeShownPose( *m_document, *pose ).c_str() );
			ImGui::SameLine();
			if( ImGui::SmallButton( "Exit##previewPose" ) )
			{
				m_session->HidePose();
			}
		}
		m_preview->DrawViewport();
		ImGui::EndChild();
		Splitter( "##previewSplitter", false, rightWidth, settings.previewHeight, MIN_PANEL_SIZE, maxPreview );
		const auto maxParameters = height - settings.previewHeight - settings.signalsHeight - eventsHeight - MIN_PANEL_SIZE;
		settings.parametersHeight = std::clamp( settings.parametersHeight, MIN_PANEL_SIZE, std::max( MIN_PANEL_SIZE, maxParameters ) );
		ImGui::BeginChild( "Parameters", { 0.f, settings.parametersHeight * scale }, panelFlags );
		ImGui::SeparatorText( "Parameters" );
		m_parameters.Draw( m_context );
		if( m_preview->HasScalarCurves( cmf::AnimationChannelTargetType::MorphTarget ) )
		{
			ImGui::SeparatorText( "Blend Shapes" );
			m_preview->DrawScalarCurves( cmf::AnimationChannelTargetType::MorphTarget );
		}
		if( m_preview->HasScalarCurves( cmf::AnimationChannelTargetType::Other ) )
		{
			ImGui::SeparatorText( "Other Curves" );
			m_preview->DrawScalarCurves( cmf::AnimationChannelTargetType::Other );
		}
		ImGui::EndChild();
		Splitter( "##parametersSplitter", false, rightWidth, settings.parametersHeight, MIN_PANEL_SIZE, maxParameters );
		const auto maxSignals = height - settings.previewHeight - settings.parametersHeight - eventsHeight - MIN_PANEL_SIZE;
		settings.signalsHeight = std::clamp( settings.signalsHeight, MIN_PANEL_SIZE, std::max( MIN_PANEL_SIZE, maxSignals ) );
		ImGui::BeginChild( "Signals", { 0.f, settings.signalsHeight * scale }, panelFlags );
		ImGui::SeparatorText( "Signals" );
		m_signals.Draw( m_context );
		ImGui::EndChild();
		Splitter( "##signalsSplitter", false, rightWidth, settings.signalsHeight, MIN_PANEL_SIZE, maxSignals );
		if( events )
		{
			const auto maxEvents = height - settings.previewHeight - settings.parametersHeight - settings.signalsHeight - MIN_PANEL_SIZE;
			settings.markerEventsHeight = std::clamp( settings.markerEventsHeight, MIN_PANEL_SIZE, std::max( MIN_PANEL_SIZE, maxEvents ) );
			ImGui::BeginChild( "Marker Events", { 0.f, settings.markerEventsHeight * scale }, panelFlags, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse );
			ImGui::SeparatorText( "Marker Events" );
			m_preview->DrawEventLog();
			ImGui::EndChild();
			Splitter( "##markerEventsSplitter", false, rightWidth, settings.markerEventsHeight, MIN_PANEL_SIZE, maxEvents );
		}
		ImGui::BeginChild( "Problems", { 0.f, 0.f }, panelFlags );
		ImGui::SeparatorText( "Problems and Assets" );
		AssetsPanel::Draw( m_context );
		ImGui::EndChild();
	}
	ImGui::EndChild();

	// Bottom: time line and status
	ImGui::Dummy( { 0.f, splitter } );
	ImGui::BeginChild( "Timeline", { 0.f, timelineHeight }, panelFlags, ImGuiWindowFlags_NoScrollbar );
	m_preview->DrawTimeline();
	ImGui::EndChild();
	DrawStatusBar();
	ImGui::End();
}

void Application::ApplyPrefixes()
{
	m_resolver.SetPrefixes( m_prefixes );
	std::string saveError;
	if( !editorcommon::SavePrefixes( editorcommon::GetSharedPrefixesPath(), m_prefixes, saveError ) )
	{
		m_context.SetStatus( saveError, true );
	}
	m_loader->Flush();
	m_session->Reload();
	m_preview->Reload();
}

}

// NOLINTEND(cppcoreguidelines-pro-type-vararg)
