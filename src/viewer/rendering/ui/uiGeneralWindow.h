// Copyright © 2026 CCP ehf.

#pragma once

#include "../../appState.h"
#include <imgui.h>

class UIGeneralWindow
{
public:
	void Render( AppState& appState, float marginTop, float marginBottom );
	/// Puts the panel back to its default size the next time it is drawn
	void ResetLayout();

private:
	void RenderGeneralInfo( AppState& appState );
	void RenderMeshList( AppState& appState );
	void RenderMeshInfo( const cmf::Mesh& mesh, MeshState& meshState );
	void RenderMorphList( const cmf::Mesh& mesh, MeshState& meshState );
	void RenderAreaList( const cmf::Mesh& mesh, MeshState& meshState );
	void RenderSkeletonList( AppState& appState );
	static void RenderAnimationSourceList( AppState& appState );

	ImGuiTextFilter m_morphFilter;
	ImGuiCond m_layoutCond{ ImGuiCond_FirstUseEver };
};