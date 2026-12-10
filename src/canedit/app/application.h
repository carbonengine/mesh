// Copyright © 2026 CCP ehf.

#pragma once

#include "appContext.h"
#include "blend1DCanvas.h"
#include "blend2DCanvas.h"
#include "graphCanvas.h"
#include "panels.h"
#include "preview.h"
#include "stateMachineCanvas.h"
#include "syncHighlight.h"

#include "rendering/imguiLayer.h"
#include "rendering/renderer.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

struct GLFWwindow;

namespace canedit
{

/** The animation network editor application: window, main loop and UI layout. */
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
	/** Opens a network document (.cane), asking to save unsaved changes first. */
	void OpenFile( const std::string& path );

private:
	void Shutdown();
	void OnFramebufferResize();
	/// Renders the preview and the UI; returns false if rendering failed
	bool RenderFrame();
	void OnDrop( const std::vector<std::string>& paths );
	void ApplyUiScale( float scale );

	// Commands
	bool ConfirmDiscardChanges();
	void NewDocument();
	void OpenDocument();
	/** Loads a network document. Exported CAN files are rejected with an explanation. */
	void LoadDocument( const std::string& path );
	bool SaveDocument( bool askForPath );
	void ExportDocument( bool askForPath );
	void Undo();
	void Redo();
	void UpdateTitle();

	// UI
	void DrawUi();
	void DrawMenuBar();
	void DrawFileMenu();
	void DrawEditMenu();
	void DrawViewMenu();
	void DrawLayout();
	void DrawBreadcrumb();
	void DrawSyncGroupToggle();
	/** Fits the open graph or state machine into the view. */
	void FrameView( bool selectionOnly );
	void DrawStatusBar();
	void DrawSettingsWindow();
	/** Draws the table row of an edited prefix, recording a removal request and the first validation error. */
	void DrawPrefixRow( size_t index, std::optional<size_t>& removed, std::string& error );
	void ApplyEditedPrefixes();
	void HandleGlobalShortcuts();
	/** A draggable bar that changes a panel size. */
	void Splitter( const char* id, bool vertical, float length, float& size, float minSize, float maxSize ) const;

	GLFWwindow* m_window = nullptr;
	std::shared_ptr<Renderer> m_renderer;
	std::unique_ptr<ImGuiLayer> m_imgui;
	bool m_shadersInitialized = false;

	EditorSettings m_settings;
	editorcommon::PathResolver m_resolver;
	std::unique_ptr<editorcommon::FileAssetLoader> m_loader;
	std::unique_ptr<Document> m_document;
	std::unique_ptr<EditorSession> m_session;
	std::unique_ptr<PreviewController> m_preview;
	AppContext m_context;
	std::unique_ptr<GraphCanvas> m_canvas;
	std::unique_ptr<StateMachineCanvas> m_stateCanvas;
	std::unique_ptr<Blend1DCanvas> m_blend1DCanvas;
	std::unique_ptr<Blend2DCanvas> m_blend2DCanvas;
	PalettePanel m_palette;
	BlendSpaceEntriesPanel m_blendSpaceEntries;
	PropertiesPanel m_properties;
	ParametersPanel m_parameters;
	SyncHighlight m_syncHighlight;
	bool m_highlightSyncGroups = false;

	bool m_framebufferResized = false;
	bool m_minimized = false;
	bool m_closeRequested = false;
	bool m_quit = false;
	bool m_showSettings = false;
	std::vector<editorcommon::PathPrefix> m_editedPrefixes;
	float m_uiScale = 1.f;
	float m_pendingUiScale = 0.f;
	std::string m_title;
};

}
