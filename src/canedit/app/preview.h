// Copyright © 2026 CCP ehf.

#pragma once

#include "appContext.h"

#include "previewScene.h"

#include <cmf/animationnetworkinstance.h>

#include <imgui.h>

#include <array>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace canedit
{

/** Length in seconds of the preview time line until it is changed. */
constexpr float DEFAULT_TIMELINE_LENGTH = 10.f;

/** Evaluates the edited network and shows the result on a skinned model.
*
* The network is saved and loaded into a runtime network shortly after it changes. Playback time and parameter
* values are kept across rebuilds. While the session shows the pose of an output, the preview evaluates a network
* whose output is that output instead (see PosePreview). The models are the preview meshes of the document, drawn together, or the skeleton
* file when no mesh is set; the skeleton is always drawn when the models have no meshes. */
class PreviewController
{
public:
	PreviewController( std::shared_ptr<Renderer> renderer, editorcommon::FileAssetLoader& loader );
	~PreviewController();

	PreviewController( const PreviewController& ) = delete;
	PreviewController& operator=( const PreviewController& ) = delete;
	PreviewController( PreviewController&& ) = delete;
	PreviewController& operator=( PreviewController&& ) = delete;

	/** Applies a resize of the viewport requested in the previous frame. Call before the ImGui frame starts. */
	void BeginFrame();
	/** Rebuilds the network after changes, advances playback and poses the model. While the shown pose is not valid
	* (see IsShownPoseValid), the preview shows the output of the network. */
	void Update( float deltaTime, Document& document, const std::optional<ShownPose>& shownPose );
	/** Records the skinning compute pass. Call between Renderer::BeginCompute and EndCompute. */
	void PrePass();
	/** Renders the scene into the viewport texture. Call after Renderer::BeginRender, before ImGui is rendered. */
	void Render();

	/** Draws the viewport image filling the available ImGui space and handles camera input. */
	void DrawViewport();
	/** Draws play controls and the time line. */
	void DrawTimeline();
	/** Draws the values of the scalar curves of one type of the evaluated pose, read-only: blend shape weights
	* (cmf::AnimationChannelTargetType::MorphTarget) as bars, other values (Other) as numbers. Draws nothing if the
	* preview has no scalar curves of the type. */
	void DrawScalarCurves( cmf::AnimationChannelTargetType type ) const;
	/** Returns true if the preview instance has scalar curves of a type. */
	[[nodiscard]] bool HasScalarCurves( cmf::AnimationChannelTargetType type ) const;

	/** Forgets the network and the model, so that they are loaded again (for example after the asset paths changed). */
	void Reload();

	[[nodiscard]] bool IsNetworkReady() const;
	/** Returns true while the preview evaluates the network of a shown pose. */
	[[nodiscard]] bool IsShowingPose() const;
	/** Returns the location of a node of the document in the network the preview evaluates, to pass to the queries
	* below, or nullopt if the preview doesn't evaluate the node. */
	[[nodiscard]] std::optional<NodeLocation> Locate( const Document& document, const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node ) const;
	/** Returns true if a node contributes to what the preview shows: the shown pose, or the output of the network if
	* no pose is shown (see Document::IsNodeUsed). */
	[[nodiscard]] bool IsNodeShown( const Document& document, const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node ) const;
	/** Returns true if a state of a StateMachine node contributes to what the preview shows. All states do if no
	* pose is shown. */
	[[nodiscard]] bool IsStateShown( const Document& document, const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, uint32_t state ) const;
	/** Returns true if the transitions of a StateMachine node can be taken in what the preview shows. All can if no
	* pose is shown. */
	[[nodiscard]] bool AreTransitionsShown( const Document& document, const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node ) const;
	/** Returns the current state of a StateMachine node in the preview, or AnimationNetworkDebugView::INVALID_STATE.
	* The node is identified by its location from Locate, so the preview must have been built from the current state
	* of the builder. */
	[[nodiscard]] uint32_t GetCurrentState( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location ) const;
	/** Returns true if an AnimationSample node leads its sync group in the preview. The node is identified like in
	* GetCurrentState. */
	[[nodiscard]] bool IsSyncLeader( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location ) const;
	/** Gets the smoothed x value of a Blend1D or AdditiveBlend1D node in the preview and the input value it moves towards. The node is
	* identified like in GetCurrentState. Returns false if the preview has no value for the node. */
	[[nodiscard]] bool GetBlend1DInput( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location, float& value, float& target ) const;
	/** Gets the smoothed values of the inputs of a Blend2D or AdditiveBlend2D node in the preview and the values they move towards. The
	* node is identified like in GetCurrentState. Returns false if the preview has no values for the node. */
	[[nodiscard]] bool GetBlend2DInput( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location, cmf::AnimationNetworkDebugView::Blend2DInput& input ) const;
	/** Gets the playback state of an AnimationSample node in the preview. The node is identified like in
	* GetCurrentState. Returns false if the preview has no state for the node. */
	[[nodiscard]] bool GetSampleState( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location, cmf::AnimationNetworkDebugView::SampleState& state ) const;
	/** Returns how the pose flowing through the edge into an input of a node contributes to the output of the preview.
	* The node is identified like in GetCurrentState. Returns weight 0, not evaluated, if the preview has no data. */
	[[nodiscard]] cmf::AnimationNetworkDebugView::InputWeight GetInputWeight( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location, uint32_t socket ) const;
	/** Gets the states being blended and the transitions taken by a StateMachine node in the preview. The node is
	* identified like in GetCurrentState. Returns false if the preview has no state for the node. */
	[[nodiscard]] bool GetStateMachineState( const cmf::AnimationNetworkBuilder& builder, const NodeLocation& location, cmf::AnimationNetworkDebugView::StateMachineState& state ) const;
	/** Returns a number that changes whenever the preview starts over or replays the network to seek, so that the
	* transitions it takes then are not shown as just taken. */
	[[nodiscard]] uint64_t GetReplayCount() const
	{
		return m_replayCount;
	}
	/** Returns true if the network plays animations with markers, or the preview reported marker events. */
	[[nodiscard]] bool HasMarkers() const;
	/** Draws the marker and range events reported by the preview while it played, filling the available space: the
	* latest last, with filters and a button that clears them. Seeking and rebuilding the network don't report events. */
	void DrawEventLog();
	/** Problems of the preview itself, such as preview meshes that failed to load. */
	[[nodiscard]] const std::vector<std::string>& GetModelErrors() const;
	/** Names of the scalar curves of the preview instance: the ones animated by the network, sorted by type and name,
	* followed by the ones runtime animations added. They are kept from the last network that could be evaluated while
	* the network can't be. GetScalarCurveTypes has the type of each. */
	[[nodiscard]] const std::vector<std::string>& GetScalarCurveNames() const;
	/** Types of the scalar curves in GetScalarCurveNames. */
	[[nodiscard]] const std::vector<cmf::AnimationChannelTargetType>& GetScalarCurveTypes() const;

	/** Preview values of the control parameters, by name. */
	[[nodiscard]] float GetParameterValue( const cmf::AnimationParameter& parameter ) const;
	void SetParameterValue( const std::string& name, float value );
	void ResetParameterValue( const std::string& name );

	/** A signal the preview network reacts to, declared by it or by a network it references. */
	struct SignalDescription
	{
		std::string name;
		std::vector<std::string> argumentNames;
	};
	/** Signals of the network the preview evaluates, as AnimationNetwork lists them: empty while it can't be
	* evaluated. */
	[[nodiscard]] const std::vector<SignalDescription>& GetSignals() const;
	/** Triggers a signal in the preview; it takes effect in the next update, also while paused. Signals the preview
	* network doesn't know are ignored. */
	void TriggerSignal( const std::string& name, const std::array<float, cmf::can::MAX_SIGNAL_ARGUMENTS>& arguments );

private:
	void UpdateModel( Document& document );
	/** Loads a model file, preferring an embedded copy. Returns nullptr and sets the error when it can't be loaded. */
	[[nodiscard]] std::shared_ptr<CmfContent> LoadModel( const cmf::AnimationNetworkBuilder& builder, const std::string& reference, std::string& error ) const;
	/** Builds the network of the shown pose again when the shown pose or the network changed. */
	void UpdatePosePreview( const Document& document, const std::optional<ShownPose>& shownPose );
	void UpdateNetwork( Document& document, const std::optional<ShownPose>& shownPose );
	/** Creates a new instance at time 0 with the current parameter values. */
	void StartInstance();
	void ApplyPose( const cmf::AnimationNetworkBuilder& builder );
	void SeekTo( float time );
	/** Stores the parameter values the network changed itself, for example in the actions of signals, as preview
	* values, so that the Parameters panel shows them and they survive rebuilding the network. */
	void KeepChangedParameters();
	/** Adds an event to the event log unless events are muted. */
	void LogEvent( char kind, std::string text );
	/** Draws the logged events as ticks on the time slider, whose rectangle is given, at their preview times. */
	void DrawEventTicks( const ImVec2& min, const ImVec2& max, float maxTime ) const;
	/** Returns true if the filters of the event log show a kind of event. */
	[[nodiscard]] bool IsShown( char kind ) const;

	/** An event in the event log. */
	struct LoggedEvent
	{
		/** Preview time of the update that reported the event. */
		float time = 0.f;
		/** 'M' for markers, 'B' for range begins, 'E' for range ends. */
		char kind = 'M';
		std::string text;
	};

	editorcommon::FileAssetLoader* m_loader;
	editorcommon::PreviewScene m_scene;

	// Model
	/** The models are the preview meshes, not the skeleton file. */
	bool m_modelIsMesh = false;

	// Network
	cmf::AnimationNetwork m_network;
	std::unique_ptr<cmf::AnimationNetworkInstance> m_instance;
	/** Debug view of m_instance, or a view of no instance while there is none. */
	cmf::AnimationNetworkDebugView m_debugView;
	/** See GetReplayCount. */
	uint64_t m_replayCount = 0;
	uint64_t m_builtGeneration = 0;
	uint64_t m_seenGeneration = 0;
	double m_changeTime = 0.0;
	std::map<std::string, float> m_parameterValues;
	/** The network of the shown pose, built for m_previewPose at the network generation m_previewGeneration. */
	PosePreview m_posePreview;
	std::optional<ShownPose> m_previewPose;
	uint64_t m_previewGeneration = 0;
	/** The shown pose the runtime network was built for. */
	std::optional<ShownPose> m_networkPose;
	cmf::SkeletonPose m_pose;
	/** Scalar curves of the last network that could be evaluated, see GetScalarCurveNames. */
	std::vector<std::string> m_curveNames;
	std::vector<cmf::AnimationChannelTargetType> m_curveTypes;
	/** The MorphTarget curves, which drive the morph targets of the preview models: their names, their indices in
	* m_curveNames and their weights in the evaluated pose. */
	std::vector<std::string> m_morphTargetNames;
	std::vector<uint32_t> m_morphTargetIndices;
	std::vector<float> m_morphTargetWeights;
	std::vector<SignalDescription> m_signals;

	// Playback
	bool m_playing = true;
	float m_time = 0.f;
	float m_speed = 1.f;
	float m_timelineLength = DEFAULT_TIMELINE_LENGTH;

	// Events
	std::vector<LoggedEvent> m_events;
	/** Events are not logged while seeking. */
	bool m_muteEvents = false;
	/** The root network has CAM assets. */
	bool m_hasMarkers = false;
	bool m_showMarkers = true;
	bool m_showRangeBegins = true;
	bool m_showRangeEnds = true;
	/** The log is scrolled to its end, so that it follows new events. */
	bool m_followEvents = true;
};

}
