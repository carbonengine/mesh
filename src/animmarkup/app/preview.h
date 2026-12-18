// Copyright © 2026 CCP ehf.

#pragma once

#include "appContext.h"
#include "previewScene.h"

#include <cmf/animation.h>

#include <memory>
#include <string>
#include <vector>

namespace animmarkup
{

/** Shows the animation of the document at the playback time on the preview meshes, or on the CMF file of the
* animation when no preview mesh is set. */
class PreviewController
{
public:
	PreviewController( std::shared_ptr<Renderer> renderer, editorcommon::FileAssetLoader& loader );

	/** Applies a resize of the viewport requested in the previous frame. Call before the ImGui frame starts. */
	void BeginFrame();
	/** Loads changed models and poses them with the animation at the playback time. */
	void Update( float deltaTime, const MarkerData& data, const AnimationSource& animation, float time );
	/** Records the skinning compute pass. Call between Renderer::BeginCompute and EndCompute. */
	void PrePass();
	/** Renders the scene into the viewport texture. Call after Renderer::BeginRender, before ImGui is rendered. */
	void Render();
	/** Draws the viewport filling the available ImGui space. */
	void DrawViewport( const AnimationSource& animation );
	/** Forgets the models, so that they are loaded again (for example after the asset paths changed). */
	void Reload();

	/** Problems of the preview itself, such as preview meshes that failed to load. */
	[[nodiscard]] const std::vector<std::string>& GetModelErrors() const;

private:
	void UpdateModels( const MarkerData& data );

	editorcommon::FileAssetLoader* m_loader;
	editorcommon::PreviewScene m_scene;
	/** The models are the preview meshes, not the CMF file of the animation. */
	bool m_modelIsMesh = false;
	cmf::SkeletonPose m_pose;
	std::vector<std::string> m_blendShapeNames;
	std::vector<float> m_blendShapeWeights;
};

}
