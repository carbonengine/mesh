// Copyright © 2026 CCP ehf.

#pragma once

#include "appContext.h"

#include <array>
#include <functional>
#include <map>
#include <optional>
#include <string>

namespace canedit
{

class GraphCanvas;

/** Node types that can be added to the open graph by clicking or dragging them onto the graph. */
class PalettePanel
{
public:
	void Draw( AppContext& context, GraphCanvas& canvas );

private:
	std::string m_filter;
};

/** Settings of the selected node, state or transition, or of the network when nothing is selected. */
class PropertiesPanel
{
public:
	void Draw( AppContext& context );

private:
	void DrawNetwork( AppContext& context );
	void DrawPreviewMeshes( AppContext& context );
	void DrawNode( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node );
	void DrawSettings( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node );
	void DrawInterface( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationInterfaceSettings& settings );
	static void DrawParameter( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationParameterSettings& settings );
	static void DrawSwitch( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationSwitchSettings& settings );
	static void DrawBoneMask( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationNamedBoneWeightsSettings& settings );
	void DrawSample( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationSampleSettings& settings );
	void DrawSyncGroup( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationSampleSettings& settings );
	/** Draws the markers of an AnimationSample node playing a CAM file, with its playhead in the preview. */
	static void DrawMarkers( AppContext& context, const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationSampleSettings& settings );
	void DrawExpression( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationExpressionSettings& settings );
	void DrawNetworkReference( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationNetworkReferenceSettings& settings );
	void DrawRuntimeAnimation( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationRuntimeAnimationSettings& settings );
	static void DrawBoneWeights( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationBoneWeightsSettings& settings );
	/** Labels of the controls drawn by DrawNamedWeights. */
	struct NamedWeightLabels
	{
		const char* defaultWeight = "";
		/** Shown for an entry without a name. */
		const char* emptyName = "";
		const char* add = "";
	};
	/** Draws a default weight and a list of weights by name, of bones or scalar curves, offering names to pick from,
	* with the tags of the names in tags. set applies edited weights and the default weight to the node. */
	static void DrawNamedWeights( AppContext& context, std::vector<cmf::AnimationNamedBoneWeight> weights, float defaultWeight, const std::vector<std::string>& names, const NamedWeightLabels& labels, const std::function<cmf::ValidationResult( std::vector<cmf::AnimationNamedBoneWeight>, float )>& set, const std::map<std::string, std::string>& tags = {} );
	static void DrawRandomSwitch( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationRandomSwitchSettings& settings );
	static void DrawAdditiveBlend( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationAdditiveBlendSettings& settings );
	static void DrawInputConstants( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node );
	static void DrawStateMachine( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationStateMachineSettings& settings );
	/** Draws the settings of a Blend1D or AdditiveBlend1D node. */
	template <typename Settings>
	void DrawBlend1D( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const Settings& settings );
	/** Draws the settings of a Blend2D or AdditiveBlend2D node. */
	template <typename Settings>
	void DrawBlend2D( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const Settings& settings );
	/** Draws the settings of the x or y axis of a Blend2D or AdditiveBlend2D node as a group. apply sets the edited
	* settings on the node and applyGrid the edited grid. */
	template <typename Settings>
	void DrawBlend2DAxis( EditorSession& session, bool yAxis, const Settings& settings, Settings& edited, BlendGrid& grid, const std::function<void()>& apply, const std::function<void()>& applyGrid );
	/** Draws the properties in a state machine view: of the selected state or transition, or of the node. */
	void DrawStateMachineView( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node );
	void DrawState( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, uint32_t state );
	void DrawTransition( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, uint32_t index );
	/** Draws the signal and guard of a transition with a Signal condition; apply sets the edited transition. */
	void DrawSignalCondition( AppContext& context, cmf::AnimationTransition transition, uint32_t index, const std::function<void( const cmf::AnimationTransition& )>& apply );
	/** Draws the name, arguments and actions of a signal of the network. */
	void DrawSignal( AppContext& context, uint32_t index );
	/** Draws the actions of a signal; apply sets the edited signal. */
	void DrawSignalActions( AppContext& context, const cmf::AnimationSignal& signal, const std::function<void( const cmf::AnimationSignal& )>& apply );

	/** Text being edited, so that it is applied when editing ends. Keyed by field. */
	std::map<std::string, std::string> m_text;
	std::string m_expressionError;
	/** Expression and inputs text of the shown Expression node that the node rejected. They stay in the fields until
	* they are fixed, so that the other field can still be edited. */
	std::optional<std::string> m_rejectedExpression;
	std::optional<std::string> m_rejectedInputs;
	cmf::AnimationNodeId m_shownNode;
};

/** The animations of the open blend space node as a table: file, animation and position of each one, and the base
* pose of the animations of additive nodes. */
class BlendSpaceEntriesPanel
{
public:
	void Draw( AppContext& context );

private:
	/** Draws the table for the settings of a blend space node. */
	template <typename Settings>
	void DrawTable( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, Settings edited );
	/** Draws the row of an animation, applying changes to edited and the node. Returns true if the animation is to be
	* removed. */
	template <typename Settings>
	bool DrawRow( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, Settings& edited, uint32_t i );
	/** Draws the base pose and base time columns of an animation of an additive node, applying changes with apply. */
	template <typename Entry, typename Apply>
	static void DrawBaseColumns( AppContext& context, Entry& entry, const Apply& apply );

	/** Text being edited, so that it is applied when editing ends. Keyed by field. */
	std::map<std::string, std::string> m_text;
};

/** Control parameters: their definitions and preview values. */
class ParametersPanel
{
public:
	void Draw( AppContext& context );

private:
	void DrawParameterRow( AppContext& context, uint32_t index, std::optional<uint32_t>& removed );
	static void DrawParameterDefinition( AppContext& context, uint32_t index, const cmf::AnimationParameter& parameter, std::optional<uint32_t>& removed );
	void DrawAddParameter( AppContext& context );

	std::string m_newName;
	/** Names being edited, keyed by field. */
	std::map<std::string, std::string> m_text;
};

/** Signals of the network: selecting one shows it in the properties panel, and Fire triggers it in the preview with
* the argument values of its row. Signals of referenced networks that the network doesn't declare can be fired too. */
class SignalsPanel
{
public:
	void Draw( AppContext& context );

private:
	/** Draws the argument values and the Fire button of a signal in the current table row. */
	void DrawFireColumns( AppContext& context, const std::string& name, const std::vector<std::string>& argumentNames );
	void DrawAddSignal( AppContext& context );

	std::string m_newName;
	/** Argument values to fire the signals with, by signal name. */
	std::map<std::string, std::array<float, cmf::can::MAX_SIGNAL_ARGUMENTS>> m_arguments;
};

/** Problems of the network and its assets, and embedded assets. */
class AssetsPanel
{
public:
	static void Draw( AppContext& context );

private:
	static void DrawNestedNetworks( AppContext& context );
};

}
