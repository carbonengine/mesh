// Copyright © 2026 CCP ehf.

#pragma once

#include "document.h"

#include <nlohmann/json.hpp>

#include <set>
#include <string>
#include <vector>

namespace canedit
{

/** What graph JSON is written for. */
enum class GraphJsonMode : uint8_t
{
	/** Copied nodes: Parameter nodes store the parameter definition, so that they can be pasted into another
	* network. */
	Clipboard,
	/** A whole document: Parameter nodes reference network parameters by name, and graphs store their view. */
	Document,
};

/** Writes nodes of a graph as JSON: their settings, input constants, positions, the contents of Subgraph nodes, the
* states and transitions of StateMachine nodes and the edges between the given nodes. Nodes are stored in the given order; edges reference them by index. */
[[nodiscard]] nlohmann::json WriteGraphJson( const Document& document, const cmf::AnimationGraphBuilder& graph, const std::vector<cmf::AnimationNodeId>& nodes, GraphJsonMode mode );

/** Creates the nodes and edges written by WriteGraphJson in a graph.
*
* Parts that can't be applied (an unknown node type, an edge between incompatible sockets, ...) are skipped and
* reported as warnings. JSON of the wrong structure throws nlohmann::json::exception.
*/
class GraphJsonReader
{
public:
	GraphJsonReader( Document& document, std::vector<std::string>& warnings, GraphJsonMode mode );

	/** Adds the nodes and edges to a graph; node positions are moved by offset. Returns the handles of the created
	* nodes in stored order, unset for nodes that were skipped. */
	std::vector<cmf::AnimationNodeId> ReadGraph( cmf::AnimationGraphBuilder& graph, const nlohmann::json& contents, Vec2 offset );

private:
	cmf::AnimationNodeId ReadNode( cmf::AnimationGraphBuilder& graph, const nlohmann::json& json, Vec2 offset );
	void ReadStateMachine( cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId id, const nlohmann::json& json );
	void ApplySettings( cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId id, cmf::AnimationNodeType type, const nlohmann::json& json );
	/** Reads a smoothing mode of a Blend1D or Blend2D node from the key, reporting unknown modes. */
	cmf::AnimationBlendSmoothing ReadSmoothing( const nlohmann::json& json, const char* key, cmf::AnimationBlendSmoothing fallback );
	/** Reads the additive space of an additive node; a missing value is Local, an unknown one is reported. */
	cmf::AnimationAdditiveSpace ReadAdditiveSpace( const nlohmann::json& json );
	/** Reads the settings of a blend space node. */
	template <typename Settings>
	Settings ReadBlendSpace( const nlohmann::json& json );
	/** Reads the grid of a blend space node; Blend1D and AdditiveBlend1D nodes only have an x grid. */
	void ReadBlendGrid( cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId id, bool twoDimensional, const nlohmann::json& json );
	/** Reads the grid of an axis, reporting values that are not counts and limiting them to MAX_BLEND_GRID. */
	uint32_t ReadGridCount( const nlohmann::json& json, const char* key );
	uint32_t FindParameter( const nlohmann::json& json );
	uint32_t FindOrAddParameter( const nlohmann::json& json );
	/** Returns the signal a transition references by name, reporting unknown signals. */
	uint32_t FindSignal( const std::string& name );
	/** Adds a signal stored by a copied state machine unless the network has a signal with its name. */
	void FindOrAddSignal( const nlohmann::json& json );
	void Check( const cmf::ValidationResult& result );

	Document* m_document;
	std::vector<std::string>* m_warnings;
	GraphJsonMode m_mode;
};

/** Converts parameters to and from JSON. Non-finite limits are stored as null, because JSON has no infinity. */
[[nodiscard]] nlohmann::json WriteParameterJson( const cmf::AnimationParameter& parameter );
[[nodiscard]] cmf::AnimationParameter ReadParameterJson( const nlohmann::json& json );

/** Converts signals to and from JSON. Actions reference parameters by name; an action whose parameter the network
* doesn't have keeps no parameter (can::NO_INDEX) and is reported as a warning, like an action of an unknown type,
* which is skipped. */
[[nodiscard]] nlohmann::json WriteSignalJson( const cmf::AnimationSignal& signal, const cmf::AnimationNetworkBuilder& network );
[[nodiscard]] cmf::AnimationSignal ReadSignalJson( const nlohmann::json& json, const cmf::AnimationNetworkBuilder& network, std::vector<std::string>& warnings );

/** Returns the identifiers in an expression, for example the parameter names it may use. */
[[nodiscard]] std::set<std::string> GetExpressionIdentifiers( const std::string& expression );

}
