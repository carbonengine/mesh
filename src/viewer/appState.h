// Copyright © 2026 CCP ehf.

#pragma once

#include <functional>
#include <set>

#include "data/cmfcontent.h"
#include "rendering/vulkan/graphicseffecttypes.h"

//forwards declaration
struct AppState;

template <typename T>
class StateCollection;

struct MouseState
{
	Vector2 position = { 0.0f, 0.0f };
	Vector2 previousPosition = { 0.0f, 0.0f };
	// vertical wheel delta
	float wheelDelta{ 0.0f };
	bool leftButton{ false };
	bool middleButton{ false };
	bool rightButton{ false };

	bool operator==( const MouseState& other ) const;
};

template <typename T>
class State
{
public:
	State( T initialValue );
	const T GetValue() const;
	T& GetValue();
	void SetValue( T newValue );
	void ForceSetValue( T newValue );
	void SetValueNoCallback( T newValue );
	void Reset();

	void RegisterCallback( std::function<void( T, AppState& )> callback );
	void CallCallbacks( AppState& );

private:
	T m_value;
	T m_initialValue;
	std::vector<std::function<void( T, AppState& )>> m_callbacks;
	bool m_fireCallbacks = false;
	friend class StateCollection<T>;
};

template <typename T>
class StateCollection
{
public:
	using iterator = typename std::vector<State<T>>::iterator;
	using const_iterator = typename std::vector<State<T>>::const_iterator;

	StateCollection( T initialValue );
	size_t AddState();
	size_t AddState( T initialValue );

	template <typename Callable>
	size_t AddState( Callable configurator );

	template <typename Callable>
	size_t AddState( T initialValue, Callable configurator );

	void Clear();
	void CallCallbacks( AppState& appState );

	void RegisterCallback( std::function<void( std::vector<T>, AppState& )> callback );

	void RemoveAt( size_t index );

	size_t size() const;
	bool empty() const;

	// Non-const iterators
	iterator begin();
	iterator end();

	// Const iterators
	const_iterator begin() const;
	const_iterator end() const;
	const_iterator cbegin() const;
	const_iterator cend() const;

	// Indexing operators
	State<T>& operator[]( size_t index );
	const State<T>& operator[]( size_t index ) const;

private:
	std::vector<State<T>> m_states;
	T m_initialValue;
	std::vector<std::function<void( std::vector<T>, AppState& )>> m_callbacks;
	bool m_fireCallbacks = false;
};

enum class CameraTrigger
{
	CAMERA_TRIGGER_NONE,
	CAMERA_TRIGGER_FOCUS,
	CAMERA_TRIGGER_LOOK_UP,
	CAMERA_TRIGGER_LOOK_DOWN,
	CAMERA_TRIGGER_LOOK_RIGHT,
	CAMERA_TRIGGER_LOOK_LEFT,
	CAMERA_TRIGGER_LOOK_FRONT,
	CAMERA_TRIGGER_LOOK_BACK,
};

struct MeshState
{
	State<bool> display{ true };
	/// one entry per mesh area, true when the area is drawn
	StateCollection<bool> areaDisplay{ true };
	/// the pair is <weight, enabled>
	StateCollection<std::pair<float, bool>> morphs{ { 0.0f, true } };
	State<bool> wireframeOverlay{ false };
	State<bool> audioOcclusionMesh{ false };
	State<bool> renderBoundingBox{ false };
	StateCollection<std::pair<uint32_t, bool>> showVertexNormals{ { 0, false } };
	StateCollection<std::pair<uint32_t, bool>> showVertexTangents{ { 0, false } };
	StateCollection<std::pair<uint32_t, bool>> showVertexBinormals{ { 0, false } };
	State<uint32_t> activeLod{ 0 };
	State<float> meshScreenSize{ 0.0f };

	void CallCallbacks( AppState& appState )
	{
		display.CallCallbacks( appState );
		areaDisplay.CallCallbacks( appState );
		morphs.CallCallbacks( appState );
		wireframeOverlay.CallCallbacks( appState );
		audioOcclusionMesh.CallCallbacks( appState );
		renderBoundingBox.CallCallbacks( appState );
		activeLod.CallCallbacks( appState );
		meshScreenSize.CallCallbacks( appState );
		showVertexNormals.CallCallbacks( appState );
		showVertexTangents.CallCallbacks( appState );
		showVertexBinormals.CallCallbacks( appState );
	}
};

/**
 * @brief View settings that are kept when a new model is loaded.
 *
 * ViewState is never reset. The General section writes the user's model wide choices here when they are made, and the meshes of a
 * newly loaded model start from them. Per mesh toggles don't change it. When a model is loaded, SceneRenderer::SetData overwrites
 * the values that don't apply to the new model.
 * Only objects that live as long as the AppState (such as SceneRenderer) may register callbacks here,
 * renderables of a model read the values instead.
 */
struct ViewState
{
	/// The lod selected by the user (-1 for auto)
	State<int32_t> selectedLod{ -1 };
	State<std::pair<std::string, GraphicsEffectTypes::ShaderInputDeclaration>> activeShader{ {} };

	State<bool> boneDebug{ false };
	State<bool> jointDebug{ false };
	State<bool> jointAxisDebug{ false };
	State<bool> modelBoundingBox{ false };
	bool wireframeOverlay{ false };
	bool audioOcclusionMesh{ false };

	/// usage indices of the normals, tangents and binormals that the General section last turned on for all meshes
	std::set<uint32_t> visibleNormals;
	std::set<uint32_t> visibleTangents;
	std::set<uint32_t> visibleBinormals;

	void CallCallbacks( AppState& appState )
	{
		selectedLod.CallCallbacks( appState );
		activeShader.CallCallbacks( appState );
		boneDebug.CallCallbacks( appState );
		jointDebug.CallCallbacks( appState );
		jointAxisDebug.CallCallbacks( appState );
		modelBoundingBox.CallCallbacks( appState );
	}
};

struct ModelState
{
	StateCollection<MeshState> meshes{ {} };

	State<std::vector<std::pair<std::string, GraphicsEffectTypes::ShaderInputDeclaration>>> availableShaders{ {} };

	State<std::string> currentAnimation{ "" };
	State<float> currentAnimationTime{ 0.0f };

	/// the file whose animations play: the model itself or one of the animation sources
	State<std::shared_ptr<CmfContent>> activeAnimationSource{ nullptr };
	/// animation files added to the model, see AppState::AddAnimationSource
	StateCollection<std::shared_ptr<CmfContent>> animationSources{ nullptr };
	StateCollection<uint32_t> selectedBones{ 0xFF };

	void CallCallbacks( AppState& appState )
	{
		meshes.CallCallbacks( appState );
		availableShaders.CallCallbacks( appState );
		currentAnimation.CallCallbacks( appState );
		currentAnimationTime.CallCallbacks( appState );
		activeAnimationSource.CallCallbacks( appState );
		animationSources.CallCallbacks( appState );
		selectedBones.CallCallbacks( appState );
	}
};

struct AppState
{
	// window
	State<std::pair<uint32_t, uint32_t>> windowSize{ { 0, 0 } };
	/// size of the window when it is not maximized, in screen coordinates, saved between runs. 0 means there is no saved size
	std::pair<int, int> restoredWindowSize{ 0, 0 };
	/// saved between runs
	bool windowMaximized{ false };
	/// fire with ForceSetValue( true ) to put the window and the side panels back to their default size
	State<bool> resetLayout{ false };

	// mouse
	State<MouseState> mouseState{ {} };

	// camera
	State<CameraTrigger> cameraTrigger{ CameraTrigger::CAMERA_TRIGGER_NONE };
	State<CcpMath::Sphere> cameraFocus{ {} };

	// cmf
	State<std::shared_ptr<CmfContent>> cmfContent{ nullptr };
	State<std::string> cmfPath{ "" };
	// requests from ui to load cmf data
	State<std::string> cmfLoadRequest{ "" };
	/// failed loads that the user has not dismissed yet
	std::vector<LoadError> failedLoads;
	/// animation files opened while a model is loaded, waiting for the user to append them or replace the model with them
	std::vector<std::shared_ptr<CmfContent>> pendingAnimationFiles;
	/// already loaded files to open in place of the model, fired with ForceSetValue: the first is opened and the others are added to it as animation sources
	State<std::vector<std::shared_ptr<CmfContent>>> openContentRequest{ {} };

	State<bool> exitRequested{ false };
	State<bool> showUi{ true };
	/// ui scale factor (see UiConsts::MIN_UI_SCALE / MAX_UI_SCALE)
	State<float> uiScale{ 1.0f };
	float defaultUiScale{ 1.0f };

	// view settings, kept between models
	ViewState viewState{};

	// model
	ModelState modelState{};

	void CallStateCallbacks();
	/**
	 * @brief Sets up the state for a newly loaded model.
	 *
	 * Resets the model state and sets data as the cmf content. The view state is kept.
	 */
	void InitializeState( std::shared_ptr<CmfContent> data );

	/**
	 * @brief Loads a cmf file without applying it.
	 * @param filePath The file to load.
	 * @return The loaded content, or nullptr when loading failed. Failures are added to failedLoads.
	 */
	std::shared_ptr<CmfContent> LoadContent( const std::string& filePath );

	/// Whether animation sources can be added: a model is loaded and it has a skeleton.
	[[nodiscard]] bool CanAddAnimationSources() const;

	/**
	 * @brief Adds an animation file as an animation source and makes it the active one.
	 *
	 * A file that is already in the list is made active again. The file is rejected, and added to failedLoads, when the model has no
	 * skeleton, or when the file has meshes or no animations.
	 * @return Whether the file is now the active animation source.
	 */
	bool AddAnimationSource( const std::shared_ptr<CmfContent>& data );
	/// Loads a cmf file and adds it with AddAnimationSource. Failures are added to failedLoads.
	void LoadAnimationSource( const std::string& filePath );
};



#include "appState_template_impl.h"