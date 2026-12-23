// Copyright © 2025 CCP ehf.

#pragma once

#include "appState.h"
#include "rendering/camera.h"
#include "rendering/orientationGizmoRenderer.h"
#include "rendering/sceneRenderer.h"
#include "rendering/renderer.h"
#include "rendering/ui/uiRenderer.h"

class Application
{
public:
	Application();
	~Application();

	void Initialize();
	void Run();
	void LoadCmfFile( const std::string& path );
	/// Loads several cmf files at once, applying models before animation files regardless of order.
	/// Animation files on their own while a model is loaded wait in AppState::pendingAnimationFiles for the user to append them or replace the model.
	void LoadCmfFiles( const std::vector<std::string>& paths );

private:
	/// Replaces the loaded model with data: releases the old model, resets the model state and hands data to the scene renderer
	void ApplyModel( const std::shared_ptr<CmfContent>& data );
	/// Opens the first animation file in place of the model, and adds the others to it as animation sources
	void OpenAnimationFiles( const std::vector<std::shared_ptr<CmfContent>>& animationFiles );
	void OnMouseButton( int button, int action, int mods );
	void OnMouseMove( double xpos, double ypos );
	void OnKey( int key, int scancode, int action, int mods );
	void OnMouseScroll( double xoffset, double yoffset );

	void Resize( uint32_t width, uint32_t height );
	/// Sizes the window as it was when the viewer last closed, then shows it
	void ApplySavedWindowLayout();
	/// Remembers the window size to save, unless the window is maximized or minimized
	void StoreRestoredWindowSize( int width, int height );

	std::unique_ptr<SceneRenderer> m_sceneRenderer{ nullptr };
	std::shared_ptr<Renderer> m_renderer{ nullptr };
	std::unique_ptr<UIRenderer> m_uiRenderer{ nullptr };
	std::unique_ptr<OrientationGizmoRenderer> m_orientationGizmoRenderer{ nullptr };

	GLFWwindow* m_window{ nullptr };

	bool m_minimized{ false };

	AppState m_appState{};
	Camera m_camera{};

	bool m_valid{ false };
};
