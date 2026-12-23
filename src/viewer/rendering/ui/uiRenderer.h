// Copyright © 2026 CCP ehf.

#include "appState.h"
#include "rendering/renderer.h"
#include "uiDetailWindow.h"
#include "uiMenubar.h"
#include "uiGeneralWindow.h"
#include "uiAnimationPlayback.h"
#include "../vulkan/commandbuffer.h"

// Handles rendering the UI
class UIRenderer
{
public:
	UIRenderer( std::shared_ptr<const Renderer> );
	~UIRenderer();

	void Initialize( GLFWwindow* window, AppState& appState );
	void BeginFrame();

	void Render( AppState& appState );

	void SetupUi( AppState& appState );
	void CMFInfoWindow( AppState& appState );
	void Update( AppState& state );

private:
	void SetupPopupWindows( AppState& appState );
	static void SetupFailedLoadsPopup( AppState& appState );
	/// Asks whether animation files opened while a model is loaded are added to it or replace it
	static void SetupAnimationFilesPopup( AppState& appState );
	void UpdateInputs( AppState& state );
	void ApplyUiScale( float scale );
	/// Adds the default font with the Font Awesome icons merged in, once at their base size
	static void AddFonts();

	void UpdateUiState( AppState& appState );

	std::shared_ptr<const Renderer> m_renderer;
	GraphicsCommandBuffer m_graphicsCommandBuffer;

	UIGeneralWindow m_generalWindow{};
	UIDetailWindow m_detailWindow{};
	UIAnimationPlayback m_animationPlayback{};
	UiMenubar m_menubar{};
};
