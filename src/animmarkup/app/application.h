// Copyright © 2026 CCP ehf.

#pragma once

#include "appContext.h"
#include "panels.h"
#include "prefixesWindow.h"
#include "preview.h"
#include "timeline.h"

#include "rendering/imguiLayer.h"
#include "rendering/renderer.h"

#include <memory>
#include <string>
#include <vector>

struct GLFWwindow;

namespace animmarkup
{

/** The animation marker editor application: window, main loop and UI layout. */
class Application
{
public:
	Application();
	~Application();

	Application( const Application& ) = delete;
	Application& operator=( const Application& ) = delete;
	Application( Application&& ) = delete;
	Application& operator=( Application&& ) = delete;

	/** Creates the window and the renderer. Returns false if that fails. */
	bool Initialize();
	/** Runs the main loop until the window is closed. */
	void Run();
	/** Opens a CAM file, asking to save unsaved changes first. */
	void OpenFile( const std::string& path );

private:
	void Shutdown();
	void OnFramebufferResize();
	/// Renders the preview and the UI; returns false if rendering failed
	bool RenderFrame();
	void OnDrop( const std::vector<std::string>& paths );
	void ApplyUiScale( float scale );
	/** Advances playback and flashes the markers it passes. */
	void UpdatePlayback( float deltaTime );

	// Commands
	bool ConfirmDiscardChanges();
	void NewDocument();
	void OpenDocument();
	void LoadDocument( const std::string& path );
	bool SaveDocument( bool askForPath );
	void Undo();
	void Redo();
	void Copy( bool cut );
	void Paste();
	void AddMarkerAtPlayhead();
	/** Moves the selected items, or the playhead without selection, by a number of grid steps. */
	void Nudge( float steps );
	void ReloadAssets();
	/** Uses and saves the prefixes after they were edited, and reloads the assets. */
	void ApplyPrefixes();
	void UpdateTitle();

	// UI
	void DrawUi();
	void DrawMenuBar();
	void DrawFileMenu();
	void DrawEditMenu();
	void DrawViewMenu();
	void DrawLayout();
	void DrawStatusBar();
	void HandleShortcuts();
	/** Shortcuts with Ctrl: undo, clipboard and selection. */
	void HandleEditShortcuts();
	/** Shortcuts without modifiers: playback, deleting and adding markers. */
	void HandlePlaybackShortcuts();
	/** A draggable bar that changes a panel size. */
	void Splitter( const char* id, bool vertical, float length, float& size, float minSize, float maxSize ) const;

	GLFWwindow* m_window = nullptr;
	std::shared_ptr<Renderer> m_renderer;
	std::unique_ptr<ImGuiLayer> m_imgui;
	bool m_shadersInitialized = false;

	EditorSettings m_settings;
	/** The path prefixes shared by the editors. */
	std::vector<editorcommon::PathPrefix> m_prefixes;
	editorcommon::PrefixesWindow m_prefixesWindow;
	editorcommon::PathResolver m_resolver;
	std::unique_ptr<editorcommon::FileAssetLoader> m_loader;
	EditorSession m_session;
	AnimationSource m_animation;
	Playback m_playback;
	std::unique_ptr<PreviewController> m_preview;
	AppContext m_context;
	std::unique_ptr<Timeline> m_timeline;
	FilePanel m_filePanel;
	PropertiesPanel m_properties;

	bool m_framebufferResized = false;
	bool m_minimized = false;
	bool m_closeRequested = false;
	bool m_quit = false;
	float m_uiScale = 1.f;
	float m_pendingUiScale = 0.f;
	std::string m_title;
};

}
