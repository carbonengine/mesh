// Copyright © 2026 CCP ehf.

#pragma once

#include "renderpch.h"

#include "rendering/camera.h"
#include "rendering/sceneRenderer.h"
#include "rendering/vulkan/rendertarget.h"

#include <imgui.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace editorcommon
{

/** A message drawn over the preview viewport. */
struct OverlayMessage
{
	ImU32 color = 0;
	std::string text;
};

/** The 3D preview of an editor: a set of models drawn together with the same pose, a camera, and the viewport that
* shows them in ImGui.
*
* The models are CMF files, for example the preview meshes of a document. Every model is bound to the pose by bone
* names, and its morph targets to blend shape weights by name. The bones are drawn when the models have no meshes, or
* when "Show skeleton" is checked.
*/
class PreviewScene
{
public:
	/** Loads the model of a reference. Returns nullptr and sets the error when it can't be loaded. */
	using LoadModel = std::function<std::shared_ptr<CmfContent>( const std::string& reference, std::string& error )>;

	explicit PreviewScene( std::shared_ptr<Renderer> renderer );
	~PreviewScene();

	PreviewScene( const PreviewScene& ) = delete;
	PreviewScene& operator=( const PreviewScene& ) = delete;
	PreviewScene( PreviewScene&& ) = delete;
	PreviewScene& operator=( PreviewScene&& ) = delete;

	/** Validates the contents of a CMF file and makes a model of them. Returns nullptr if they are not valid. */
	[[nodiscard]] static std::shared_ptr<CmfContent> MakeContent( const std::vector<uint8_t>& bytes, const std::string& reference );

	/** Applies a resize of the viewport requested in the previous frame. Call before the ImGui frame starts. */
	void BeginFrame();

	/** Replaces the models with the files of references, loaded with load. Load errors are kept with errorPrefix
	* before them, and drawn over the viewport. The camera is reset to show the new models. */
	void LoadModels( std::vector<std::string> references, const std::string& errorPrefix, const LoadModel& load );
	/** Removes the models and their errors. */
	void Clear();
	/** References of the models of the last LoadModels call, including the ones that failed to load. */
	[[nodiscard]] const std::vector<std::string>& GetReferences() const;
	[[nodiscard]] const std::vector<std::string>& GetErrors() const;
	[[nodiscard]] size_t GetModelCount() const;
	/** Returns the first skeleton of the models, or nullptr if they have none. */
	[[nodiscard]] const cmf::Skeleton* GetFirstSkeleton() const;
	/** Returns true if the models have meshes to draw; without them the skeleton is the only thing to see. */
	[[nodiscard]] bool HasMeshes() const;

	/** Poses all models. A pose without skeleton leaves the bones alone. Morph targets get the weights of the blend
	* shapes with their names; the others, and all of them when weights is nullptr, get weight 0. */
	void ApplyPose( const cmf::SkeletonPose& pose, const std::vector<std::string>& blendShapeNames, const float* weights );

	/** Updates the camera and the scene. */
	void Update( float deltaTime );
	/** Records the skinning compute pass. Call between Renderer::BeginCompute and EndCompute. */
	void PrePass();
	/** Renders the scene into the viewport texture. Call after Renderer::BeginRender, before ImGui is rendered. */
	void Render();

	/** Draws the viewport image filling the available ImGui space and handles camera input: left drag orbits, right
	* drag pans, the wheel or middle drag zooms and F frames the models. The load errors and then messages are drawn
	* over the image, and the "Show skeleton" option in its bottom left corner. */
	void DrawViewport( const std::vector<OverlayMessage>& messages );

private:
	std::shared_ptr<Renderer> m_renderer;
	SceneRenderer m_scene;
	RenderTarget m_target;
	Camera m_camera;
	ImTextureID m_texture{};
	uint32_t m_requestedWidth = 0;
	uint32_t m_requestedHeight = 0;
	bool m_rendered = false;
	bool m_cameraDrag = false;
	bool m_showSkeleton = false;

	std::vector<std::string> m_references;
	std::vector<std::string> m_errors;
	bool m_hasMeshes = false;
	CcpMath::Sphere m_bounds{};
};

}
