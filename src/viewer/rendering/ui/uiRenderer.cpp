// Copyright © 2026 CCP ehf.

#include "uiRenderer.h"

#include <algorithm>
#include <filesystem>
#include <faBinary.h>
#include <faLookup.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
#include "appState.h"
#include "uiConsts.h"
#include "uiCustomWidgets.h"
#include "uiSettings.h"
#include "../vulkan/vulkanerrors.h"


// ImGui is using a lot of variadic functions for text formatting, so we disable the cppcoreguidelines-pro-type-vararg lint for this file
// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)

namespace
{
const char* GetLoadErrorText( LoadErrorCode code )
{
	switch( code )
	{
	case LoadErrorCode::OpenFailed:
		return "Could not open the file";
	case LoadErrorCode::ReadFailed:
		return "Could not read the file";
	case LoadErrorCode::InvalidFile:
		return "Not a valid CMF file";
	case LoadErrorCode::HasMeshes:
		return "Has meshes, so it can't be added as an animation source";
	case LoadErrorCode::NoAnimations:
		return "Has no animations";
	case LoadErrorCode::ModelHasNoSkeleton:
		return "The loaded model has no skeleton to animate";
	}
	return "Unknown error";
}
}

UIRenderer::UIRenderer( std::shared_ptr<const Renderer> renderer ) :
	m_renderer( renderer ),
	m_graphicsCommandBuffer( renderer.get() )
{
}

UIRenderer::~UIRenderer()
{
	ImGui_ImplVulkan_Shutdown();
	ImGui::DestroyContext();
}

static void check_vk_result( VkResult err )
{
	if( err == VK_SUCCESS )
	{
		return;
	}
	Log::Error( "[vulkan] Error: VkResult = %d\n", err );
	if( err < 0 )
	{
		abort();
	}
}

void UIRenderer::Initialize( GLFWwindow* window, AppState& state )
{
	Log::Info( "Initializing UI Renderer" );
	// Setup Dear ImGui context
	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImGuiIO& io = ImGui::GetIO();
	io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard; // Enable Keyboard Controls
	// the fonts are added once at their base size, the renderer backend builds and uploads the atlas when it needs it
	AddFonts();
	// settings must be loaded before the ui scale is applied
	UiSettings::Initialize( state );
	ApplyUiScale( state.uiScale.GetValue() );

	Device* device = m_renderer->GetDevice();
	const Swapchain* swapchain = m_renderer->GetSwapchain();
	VkDevice logicalDevice = device->GetLogicalDevice();
	const VkAllocationCallbacks* allocator = m_renderer->GetAllocator();

	assert( device->GetQueueFamilyIndices().graphicsFamily.has_value() );

	// Setup Platform/Renderer backends
	ImGui_ImplGlfw_InitForVulkan( window, true );
	ImGui_ImplVulkan_InitInfo init_info = {};
	init_info.Instance = m_renderer->GetVulkanInstance();
	init_info.PhysicalDevice = device->GetPhysicalDevice();
	init_info.Device = logicalDevice;
	init_info.QueueFamily = device->GetQueueFamilyIndices().graphicsFamily.value();
	init_info.Queue = device->GetGraphicsQueue();
	init_info.DescriptorPool = VK_NULL_HANDLE;
	init_info.DescriptorPoolSize = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE;
	init_info.MinImageCount = swapchain->GetMinImageCount();
	init_info.ImageCount = swapchain->GetImageCount();
	init_info.Allocator = allocator;
	init_info.PipelineInfoMain.RenderPass = VK_NULL_HANDLE;
	init_info.PipelineInfoMain.Subpass = 0;
	init_info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
	init_info.CheckVkResultFn = check_vk_result;
	init_info.UseDynamicRendering = true;

	//dynamic rendering parameters for imgui to use
	auto swapchainFormat = swapchain->GetFormat();
	init_info.PipelineInfoMain.PipelineRenderingCreateInfo = {};
	init_info.PipelineInfoMain.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
	init_info.PipelineInfoMain.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
	init_info.PipelineInfoMain.PipelineRenderingCreateInfo.pColorAttachmentFormats = &swapchainFormat;
	init_info.PipelineInfoMain.PipelineRenderingCreateInfo.depthAttachmentFormat = m_renderer->GetDepthTexture()->GetFormat();
	init_info.PipelineInfoMain.PipelineRenderingCreateInfo.stencilAttachmentFormat = m_renderer->GetDepthTexture()->GetFormat();

	ImGui_ImplVulkan_Init( &init_info );

	state.windowSize.RegisterCallback( [this]( std::pair<uint32_t, uint32_t> size, AppState& appState ) {
		auto [width, height] = size;
		m_graphicsCommandBuffer.SetRenderSize( width, height );
	} );

	// a new model invalidates what the ui keeps about the previous one
	state.cmfContent.RegisterCallback( [this]( const std::shared_ptr<CmfContent>&, AppState& appState ) {
		m_detailWindow.OnModelLoaded( appState );
		m_animationPlayback.OnModelLoaded( appState );
	} );

	// the panels take their default size on the next frame, after the window has its default size
	state.resetLayout.RegisterCallback( [this]( bool, AppState& ) {
		m_generalWindow.ResetLayout();
		m_detailWindow.ResetLayout();
		UiSettings::MarkDirty();
	} );

	state.uiScale.RegisterCallback( [this]( float scale, AppState& appState ) {
		ApplyUiScale( scale );
		UiSettings::MarkDirty();
	} );

	auto [width, height] = state.windowSize.GetValue();
	m_graphicsCommandBuffer.SetRenderSize( width, height );
}


void UIRenderer::ApplyUiScale( float scale )
{
	scale = std::clamp( scale, UiConsts::MIN_UI_SCALE, UiConsts::MAX_UI_SCALE );
	Log::Info( "Applying ui scale %.2fx", scale );

	// ScaleAllSizes is cumulative, so always start from a fresh style
	ImGuiStyle& style = ImGui::GetStyle();
	style = ImGuiStyle();
	ImGui::StyleColorsDark( &style );
	style.ScaleAllSizes( scale );
	// fonts are rasterized at the size they are drawn at, so scaling them doesn't rebuild the atlas. Set after the fresh style, which resets it.
	style.FontScaleMain = scale;
}

void UIRenderer::AddFonts()
{
	ImGuiIO& io = ImGui::GetIO();

	ImFontConfig defaultConfig;
	defaultConfig.SizePixels = UiConsts::BASE_FONT_SIZE;
	defaultConfig.OversampleH = 1;
	defaultConfig.OversampleV = 1;
	io.Fonts->AddFontDefault( &defaultConfig );

	// add fontawesome icons, merged into the default font
	static const ImWchar iconRanges[] = { ICON_MIN_FA, ICON_MAX_FA, 0 };
	ImFontConfig iconConfig;
	iconConfig.MergeMode = true;
	// the data is static, and since 1.92 it must outlive the atlas
	iconConfig.FontDataOwnedByAtlas = false;
	// AddFontFromMemoryTTF takes a non-const pointer, but with FontDataOwnedByAtlas off it only reads the data
	void* const fontData = const_cast<unsigned int*>( &fa_solid_900_ttf_data[0] ); // NOLINT(cppcoreguidelines-pro-type-const-cast)
	io.Fonts->AddFontFromMemoryTTF( fontData, static_cast<int>( fa_solid_900_ttf_size ), UiConsts::BASE_FONT_AWESOME_SIZE, &iconConfig, &iconRanges[0] );
}

void UIRenderer::BeginFrame()
{
	// Start the Dear ImGui frame
	ImGui_ImplVulkan_NewFrame();
	ImGui_ImplGlfw_NewFrame();
	ImGui::NewFrame();
}

void UIRenderer::Render( AppState& appState )
{
	SetupUi( appState );
	m_graphicsCommandBuffer.Begin( m_renderer.get() );
	ImGui::Render();

	ImGui_ImplVulkan_RenderDrawData( ImGui::GetDrawData(), m_renderer->GetCurrentGraphicVkCommandBuffer() );
	m_graphicsCommandBuffer.End();
}

void UIRenderer::SetupUi( AppState& appState )
{
	m_menubar.Render( appState );
	if( appState.showUi.GetValue() )
	{
		m_generalWindow.Render( appState, UiConsts::MenuBarHeight(), UiConsts::AnimationPlayerHeight() );
		m_detailWindow.Render( appState, UiConsts::MenuBarHeight(), UiConsts::AnimationPlayerHeight() );
		m_animationPlayback.Render( appState );
	}
	SetupPopupWindows( appState );
}


void UIRenderer::SetupPopupWindows( AppState& appState )
{
	// one modal at a time: first the files that failed, then the question about the animation files that loaded
	if( !appState.failedLoads.empty() )
	{
		SetupFailedLoadsPopup( appState );
	}
	else if( !appState.pendingAnimationFiles.empty() )
	{
		SetupAnimationFilesPopup( appState );
	}
}

void UIRenderer::SetupFailedLoadsPopup( AppState& appState )
{
	const char* const popupName = "Failed to load";
	const ImVec2 centerPivot( 0.5f, 0.5f );
	const float wrapWidth = UiConsts::Scaled( 500.0f );
	if( !ImGui::IsPopupOpen( popupName ) )
	{
		ImGui::OpenPopup( popupName );
	}

	const ImGuiViewport* viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos( viewport->GetCenter(), ImGuiCond_Appearing, centerPivot );
	ImGui::SetNextWindowSizeConstraints( ImVec2( 0.0f, 0.0f ), viewport->WorkSize );

	// set to false by ImGui when the close button is pressed
	bool open = true;
	if( ImGui::BeginPopupModal( popupName, &open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse ) )
	{
		ImGui::PushTextWrapPos( wrapWidth );
		for( const auto& failedLoad : appState.failedLoads )
		{
			ImGui::TextUnformatted( failedLoad.filePath.c_str() );
			const char* errorText = GetLoadErrorText( failedLoad.code );
			if( failedLoad.detail.empty() )
			{
				ImGui::TextDisabled( "%s", errorText );
			}
			else
			{
				ImGui::TextDisabled( "%s: %s", errorText, failedLoad.detail.c_str() );
			}
			ImGui::Separator();
		}
		ImGui::PopTextWrapPos();

		const ImVec2 buttonSize( UiConsts::Scaled( 100.0f ), UiConsts::Scaled( 24.0f ) );
		ImGui::SetCursorPosX( ( ImGui::GetWindowWidth() - buttonSize.x ) * centerPivot.x );
		if( ImGui::Button( "Ok", buttonSize ) )
		{
			open = false;
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}

	if( !open )
	{
		appState.failedLoads.clear();
	}
}

void UIRenderer::SetupAnimationFilesPopup( AppState& appState )
{
	const char* const popupName = "Animation files";
	const ImVec2 centerPivot( 0.5f, 0.5f );
	if( !ImGui::IsPopupOpen( popupName ) )
	{
		ImGui::OpenPopup( popupName );
	}

	const ImGuiViewport* viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos( viewport->GetCenter(), ImGuiCond_Appearing, centerPivot );

	// set to false by ImGui when the close button is pressed, which cancels
	bool open = true;
	if( ImGui::BeginPopupModal( popupName, &open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse ) )
	{
		const auto content = appState.cmfContent.GetValue();
		const std::string modelName = content != nullptr ? std::filesystem::path( content->m_filePath ).filename().string() : "the model";
		ImGui::Text( "Add these files to %s as animation sources, or open them in its place?", modelName.c_str() );
		for( const auto& animationFile : appState.pendingAnimationFiles )
		{
			ImGui::BulletText( "%s", std::filesystem::path( animationFile->m_filePath ).filename().string().c_str() );
		}
		ImGui::Spacing();

		const ImVec2 buttonSize( UiConsts::Scaled( 100.0f ), UiConsts::Scaled( 24.0f ) );
		ImGui::BeginDisabled( !appState.CanAddAnimationSources() );
		if( ImGui::Button( "Append", buttonSize ) )
		{
			for( const auto& animationFile : appState.pendingAnimationFiles )
			{
				appState.AddAnimationSource( animationFile );
			}
			open = false;
		}
		ImGui::EndDisabled();
		ImGui::SetItemTooltip( appState.CanAddAnimationSources() ? "Adds the files to the model as animation sources" : "The model has no skeleton to animate" );
		ImGui::SameLine();
		if( ImGui::Button( "Replace", buttonSize ) )
		{
			// opening replaces the model, which needs the scene renderer, so the application does it
			appState.openContentRequest.ForceSetValue( std::move( appState.pendingAnimationFiles ) );
			open = false;
		}
		ImGui::SetItemTooltip( "Opens the first file in place of the model and adds the others to it" );
		ImGui::SameLine();
		if( ImGui::Button( "Cancel", buttonSize ) )
		{
			open = false;
		}

		if( !open )
		{
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}

	// the files were handled, or the prompt was cancelled
	if( !open )
	{
		appState.pendingAnimationFiles.clear();
	}
}

void UIRenderer::Update( AppState& appstate )
{
	UpdateInputs( appstate );
}

void UIRenderer::UpdateInputs( AppState& appState )
{
	auto io = ImGui::GetIO();
	if( !io.WantCaptureMouse )
	{
		MouseState mouseState{};
		mouseState.position = { io.MousePos.x, io.MousePos.y };
		mouseState.previousPosition = { io.MousePosPrev.x, io.MousePosPrev.y };
		mouseState.wheelDelta = io.MouseWheel;
		mouseState.leftButton = io.MouseDown[0];
		mouseState.middleButton = io.MouseDown[2];
		mouseState.rightButton = io.MouseDown[1];
		appState.mouseState.SetValue( mouseState );
	}
	else
	{
		appState.mouseState.Reset();
	}
	// Handle ui keyboard shortcuts
	if( ImGui::IsKeyChordPressed( ImGuiMod_Ctrl | ImGuiKey_O ) )
	{
		// file open
		auto filePath = ImGui::OpenCmfFileDialog();
		if( filePath != nullptr )
		{
			appState.cmfLoadRequest.SetValue( filePath );
		}
	}
	const auto content = appState.cmfContent.GetValue();
	if( content != nullptr )
	{
		if( ImGui::IsKeyChordPressed( ImGuiMod_Ctrl | ImGuiKey_F ) )
		{
			// focus camera on model
			appState.cameraFocus.ForceSetValue( content->GetBoundingSphere() );
			appState.cameraTrigger.ForceSetValue( CameraTrigger::CAMERA_TRIGGER_FOCUS );
		}
	}
	if( ImGui::IsKeyChordPressed( ImGuiMod_Ctrl | ImGuiKey_F12 ) )
	{
		appState.showUi.SetValue( !appState.showUi.GetValue() );
	}
}


// NOLINTEND(cppcoreguidelines-pro-type-vararg)