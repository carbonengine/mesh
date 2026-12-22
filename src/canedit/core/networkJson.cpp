// Copyright © 2026 CCP ehf.

#include "networkJson.h"

#include "blendSpaces.h"
#include "syncGroups.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <optional>
#include <set>
#include <type_traits>

namespace canedit
{
namespace
{

using Json = nlohmann::json;

const char* SocketTypeName( cmf::AnimationSocketType type )
{
	switch( type )
	{
	case cmf::AnimationSocketType::Pose:
		return "Pose";
	case cmf::AnimationSocketType::BoneWeights:
		return "BoneWeights";
	case cmf::AnimationSocketType::Float:
		return "Float";
	}
	return "Pose";
}

cmf::AnimationSocketType SocketTypeFromName( const std::string& name )
{
	if( name == "Float" )
	{
		return cmf::AnimationSocketType::Float;
	}
	if( name == "BoneWeights" )
	{
		return cmf::AnimationSocketType::BoneWeights;
	}
	return cmf::AnimationSocketType::Pose;
}

std::optional<cmf::AnimationNodeType> NodeTypeFromName( const std::string& name )
{
	for( const auto type : cmf::ANIMATION_NODE_TYPES )
	{
		if( name == cmf::GetAnimationNodeTypeInfo( type ).name )
		{
			return type;
		}
	}
	return std::nullopt;
}

const char* ConditionName( cmf::AnimationTransitionCondition condition )
{
	switch( condition )
	{
	case cmf::AnimationTransitionCondition::Expression:
		return "Expression";
	case cmf::AnimationTransitionCondition::AnimationFinished:
		return "AnimationFinished";
	case cmf::AnimationTransitionCondition::Timeout:
		return "Timeout";
	case cmf::AnimationTransitionCondition::Signal:
		return "Signal";
	}
	return "Expression";
}

std::optional<cmf::AnimationTransitionCondition> ConditionFromName( const std::string& name )
{
	for( const auto condition : { cmf::AnimationTransitionCondition::Expression, cmf::AnimationTransitionCondition::AnimationFinished, cmf::AnimationTransitionCondition::Timeout, cmf::AnimationTransitionCondition::Signal } )
	{
		if( name == ConditionName( condition ) )
		{
			return condition;
		}
	}
	return std::nullopt;
}

const char* ActionTypeName( cmf::AnimationSignalActionType type )
{
	switch( type )
	{
	case cmf::AnimationSignalActionType::SetParameter:
		return "SetParameter";
	}
	return "SetParameter";
}

}

std::set<std::string> GetExpressionIdentifiers( const std::string& expression )
{
	std::set<std::string> identifiers;
	size_t i = 0;
	while( i < expression.size() )
	{
		const auto c = static_cast<unsigned char>( expression[i] );
		if( std::isalpha( c ) == 0 && c != '_' )
		{
			++i;
			// Skip numbers as a whole, so that exponents such as 1e5 are not taken for identifiers
			while( std::isdigit( c ) != 0 && i < expression.size() && ( std::isalnum( static_cast<unsigned char>( expression[i] ) ) != 0 || expression[i] == '.' ) )
			{
				++i;
			}
			continue;
		}
		const auto start = i;
		while( i < expression.size() && ( std::isalnum( static_cast<unsigned char>( expression[i] ) ) != 0 || expression[i] == '_' ) )
		{
			++i;
		}
		identifiers.insert( expression.substr( start, i - start ) );
	}
	return identifiers;
}

namespace
{

// JSON has no infinity: non-finite values are stored as null
Json WriteFloat( float value )
{
	return std::isfinite( value ) ? Json( value ) : Json( nullptr );
}

float ReadFloat( const Json& json, float fallback )
{
	return json.is_number() ? json.get<float>() : fallback;
}

const char* SmoothingName( cmf::AnimationBlendSmoothing smoothing )
{
	// Every smoothing mode needs a case; there is deliberately no default case
	switch( smoothing )
	{
	case cmf::AnimationBlendSmoothing::Linear:
		return "Linear";
	case cmf::AnimationBlendSmoothing::EaseInOut:
		return "EaseInOut";
	}
	return "Linear";
}

std::optional<cmf::AnimationBlendSmoothing> SmoothingFromName( const std::string& name )
{
	for( const auto smoothing : { cmf::AnimationBlendSmoothing::Linear, cmf::AnimationBlendSmoothing::EaseInOut } )
	{
		if( name == SmoothingName( smoothing ) )
		{
			return smoothing;
		}
	}
	return std::nullopt;
}

const char* Blend2DModeName( cmf::AnimationBlend2DMode mode )
{
	// Every blend mode needs a case; there is deliberately no default case
	switch( mode )
	{
	case cmf::AnimationBlend2DMode::Triangulation:
		return "Triangulation";
	}
	return "Triangulation";
}

const char* BasePoseName( cmf::AnimationAdditiveBasePose basePose )
{
	// Every base pose needs a case; there is deliberately no default case
	switch( basePose )
	{
	case cmf::AnimationAdditiveBasePose::RestPose:
		return "RestPose";
	case cmf::AnimationAdditiveBasePose::AnimationFrame:
		return "AnimationFrame";
	}
	return "";
}

std::optional<cmf::AnimationAdditiveBasePose> BasePoseFromName( const std::string& name )
{
	for( const auto basePose : { cmf::AnimationAdditiveBasePose::RestPose, cmf::AnimationAdditiveBasePose::AnimationFrame } )
	{
		if( name == BasePoseName( basePose ) )
		{
			return basePose;
		}
	}
	return std::nullopt;
}

const char* AdditiveSpaceName( cmf::AnimationAdditiveSpace space )
{
	// Every additive space needs a case; there is deliberately no default case
	switch( space )
	{
	case cmf::AnimationAdditiveSpace::Local:
		return "Local";
	case cmf::AnimationAdditiveSpace::ModelRotation:
		return "ModelRotation";
	case cmf::AnimationAdditiveSpace::ModelTransform:
		return "ModelTransform";
	}
	return "";
}

std::optional<cmf::AnimationAdditiveSpace> AdditiveSpaceFromName( const std::string& name )
{
	for( const auto space : { cmf::AnimationAdditiveSpace::Local, cmf::AnimationAdditiveSpace::ModelRotation, cmf::AnimationAdditiveSpace::ModelTransform } )
	{
		if( name == AdditiveSpaceName( space ) )
		{
			return space;
		}
	}
	return std::nullopt;
}

// Writes the additive space of an additive node; written only when it is not Local, so that documents written before
// the setting existed don't change
void WriteAdditiveSpace( cmf::AnimationAdditiveSpace space, Json& json )
{
	if( space != cmf::AnimationAdditiveSpace::Local )
	{
		json["additiveSpace"] = AdditiveSpaceName( space );
	}
}

std::optional<cmf::AnimationBlend2DMode> Blend2DModeFromName( const std::string& name )
{
	if( name == Blend2DModeName( cmf::AnimationBlend2DMode::Triangulation ) )
	{
		return cmf::AnimationBlend2DMode::Triangulation;
	}
	return std::nullopt;
}

// Writes the settings of a blend space node
template <typename Settings>
void WriteBlendSpace( const Settings& blend, Json& json )
{
	auto& entries = json["animations"];
	entries = Json::array();
	for( const auto& entry : blend.entries )
	{
		Json entryJson = { { "asset", entry.assetPath }, { "animation", entry.animationName }, { "x", entry.x } };
		if constexpr( IS_BLEND_2D_SPACE<Settings> )
		{
			entryJson["y"] = entry.y;
		}
		if constexpr( IS_ADDITIVE_BLEND_SPACE<Settings> )
		{
			entryJson["basePose"] = BasePoseName( entry.basePose );
			entryJson["baseTime"] = WriteFloat( entry.baseTime );
		}
		entries.push_back( std::move( entryJson ) );
	}
	if constexpr( IS_ADDITIVE_BLEND_SPACE<Settings> )
	{
		WriteAdditiveSpace( blend.additiveSpace, json );
	}
	json["minX"] = blend.minX;
	json["maxX"] = blend.maxX;
	json["synchronized"] = blend.synchronized;
	json["extrapolateSpeed"] = blend.extrapolateSpeed;
	if constexpr( IS_BLEND_2D_SPACE<Settings> )
	{
		json["inputNameX"] = blend.inputNameX;
		json["inputNameY"] = blend.inputNameY;
		json["minY"] = blend.minY;
		json["maxY"] = blend.maxY;
		json["smoothingX"] = SmoothingName( blend.smoothingX );
		json["smoothingY"] = SmoothingName( blend.smoothingY );
		json["smoothingTimeX"] = blend.smoothingTimeX;
		json["smoothingTimeY"] = blend.smoothingTimeY;
		json["mode"] = Blend2DModeName( blend.mode );
	}
	else
	{
		json["inputName"] = blend.inputName;
		json["smoothing"] = SmoothingName( blend.smoothing );
		json["smoothingTime"] = blend.smoothingTime;
	}
}

// Bone and scalar curve weights are stored as [name, weight] pairs
Json WriteNamedWeights( const std::vector<cmf::AnimationNamedBoneWeight>& weights )
{
	auto list = Json::array();
	for( const auto& weight : weights )
	{
		list.push_back( { weight.bone, weight.weight } );
	}
	return list;
}

std::vector<cmf::AnimationNamedBoneWeight> ReadNamedWeights( const Json& list )
{
	std::vector<cmf::AnimationNamedBoneWeight> weights;
	for( const auto& weight : list )
	{
		weights.push_back( { weight.at( 0 ).get<std::string>(), weight.at( 1 ).get<float>() } );
	}
	return weights;
}

Json WriteSettings( const cmf::AnimationNetworkBuilder& network, const cmf::AnimationNodeSettings& settings, GraphJsonMode mode )
{
	Json json = Json::object();
	if( const auto* interfaceSettings = std::get_if<cmf::AnimationInterfaceSettings>( &settings ) )
	{
		json["socketName"] = interfaceSettings->name;
		json["socketType"] = SocketTypeName( interfaceSettings->type );
	}
	else if( const auto* parameter = std::get_if<cmf::AnimationParameterSettings>( &settings ) )
	{
		const auto& parameters = network.GetParameters();
		if( parameter->parameterIndex < parameters.size() )
		{
			const auto& definition = parameters[parameter->parameterIndex];
			json["parameter"] = mode == GraphJsonMode::Document ? Json( definition.name ) : WriteParameterJson( definition );
		}
	}
	else if( const auto* sample = std::get_if<cmf::AnimationSampleSettings>( &settings ) )
	{
		json["asset"] = sample->assetPath;
		json["animation"] = sample->animationName;
		// Written only when set, so that documents without sync groups don't change
		if( !sample->syncGroup.empty() )
		{
			json["syncGroup"] = sample->syncGroup;
		}
		if( sample->syncRole != cmf::AnimationSyncRole::WeightedLeader )
		{
			json["syncRole"] = GetSyncRoleName( sample->syncRole );
		}
	}
	else if( const auto* switchSettings = std::get_if<cmf::AnimationSwitchSettings>( &settings ) )
	{
		json["poseInputs"] = switchSettings->poseInputCount;
	}
	else if( const auto* random = std::get_if<cmf::AnimationRandomSwitchSettings>( &settings ) )
	{
		json["poseInputs"] = random->poseInputCount;
		json["weights"] = random->weights;
		json["reroll"] = random->rerollOnActivate;
	}
	else if( const auto* additive = std::get_if<cmf::AnimationAdditiveBlendSettings>( &settings ) )
	{
		WriteAdditiveSpace( additive->additiveSpace, json );
	}
	else if( const auto* mask = std::get_if<cmf::AnimationNamedBoneWeightsSettings>( &settings ) )
	{
		json["mask"] = mask->maskName;
		json["curveWeight"] = mask->curveWeight;
	}
	else if( const auto* weights = std::get_if<cmf::AnimationBoneWeightsSettings>( &settings ) )
	{
		json["default"] = weights->defaultWeight;
		json["weights"] = WriteNamedWeights( weights->weights );
		json["curveDefault"] = weights->curveDefaultWeight;
		json["curveWeights"] = WriteNamedWeights( weights->curveWeights );
	}
	else if( const auto* expression = std::get_if<cmf::AnimationExpressionSettings>( &settings ) )
	{
		json["expression"] = expression->expression;
		json["inputs"] = expression->inputNames;
	}
	else if( const auto* stateMachine = std::get_if<cmf::AnimationStateMachineSettings>( &settings ) )
	{
		json["startState"] = stateMachine->startState;
		json["resume"] = stateMachine->resumeOnActivate;
	}
	else if( const auto* reference = std::get_if<cmf::AnimationNetworkReferenceSettings>( &settings ) )
	{
		json["network"] = reference->networkPath;
		auto& inputs = json["inputs"];
		inputs = Json::array();
		for( const auto& input : reference->inputs )
		{
			inputs.push_back( { { "name", input.name }, { "overridden", input.overridden } } );
		}
	}
	else
	{
		std::visit(
			[&json]( const auto& other ) {
				using Settings = std::decay_t<decltype( other )>;
				if constexpr( IS_BLEND_SPACE<Settings> )
				{
					WriteBlendSpace( other, json );
				}
				else if constexpr( std::is_same_v<Settings, cmf::AnimationRuntimeAnimationSettings> )
				{
					json["runtimeName"] = other.name;
				}
			},
			settings );
	}
	return json;
}

Json WriteTransition( const cmf::AnimationTransition& transition, const cmf::AnimationNetworkBuilder& network )
{
	Json json;
	json["from"] = transition.fromState;
	json["to"] = transition.toState;
	json["condition"] = ConditionName( transition.condition );
	json["expression"] = transition.expression;
	json["timeout"] = transition.timeout;
	json["duration"] = transition.duration;
	if( transition.condition == cmf::AnimationTransitionCondition::Signal )
	{
		// Signals are referenced by name, like parameters
		const auto& signals = network.GetSignals();
		json["signal"] = transition.signal < signals.size() ? Json( signals[transition.signal].name ) : Json( nullptr );
	}
	return json;
}

// Writes the states (with their graphs) and transitions of a StateMachine node
void WriteStateMachine( const Document& document, const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId id, const cmf::AnimationStateMachineSettings& settings, GraphJsonMode mode, Json& json ) // NOLINT(misc-no-recursion): see WriteNode
{
	auto& states = json["states"];
	states = Json::array();
	for( uint32_t state = 0; state < settings.stateNames.size(); ++state )
	{
		const auto& stateGraph = *graph.GetStateGraph( id, state );
		const auto position = document.GetStatePosition( stateGraph ).value_or( Vec2{} );
		Json stateJson;
		stateJson["name"] = settings.stateNames[state];
		stateJson["position"] = { position.x, position.y };
		stateJson["graph"] = WriteGraphJson( document, stateGraph, stateGraph.GetNodes(), mode );
		states.push_back( std::move( stateJson ) );
	}
	auto& transitions = json["transitions"];
	transitions = Json::array();
	const auto& network = graph.GetNetwork();
	for( const auto& transition : settings.transitions )
	{
		transitions.push_back( WriteTransition( transition, network ) );
	}
	if( mode == GraphJsonMode::Document )
	{
		const auto view = document.GetStateMachineView( graph, id );
		json["stateView"] = { view.pan.x, view.pan.y, view.zoom };
		return;
	}
	// Copied state machines take the parameters and signals their transitions use along, like Parameter nodes, and the
	// parameters the actions of the signals use
	std::set<std::string> identifiers;
	std::set<uint32_t> signals;
	for( const auto& transition : settings.transitions )
	{
		if( transition.condition == cmf::AnimationTransitionCondition::Expression || transition.condition == cmf::AnimationTransitionCondition::Signal )
		{
			const auto used = GetExpressionIdentifiers( transition.expression );
			identifiers.insert( used.begin(), used.end() );
		}
		if( transition.condition == cmf::AnimationTransitionCondition::Signal && transition.signal < network.GetSignals().size() )
		{
			signals.insert( transition.signal );
		}
	}
	auto& signalsJson = json["signals"];
	signalsJson = Json::array();
	for( const auto index : signals )
	{
		const auto& signal = network.GetSignals()[index];
		signalsJson.push_back( WriteSignalJson( signal, network ) );
		for( const auto& action : signal.actions )
		{
			if( action.parameterIndex < network.GetParameters().size() )
			{
				identifiers.insert( network.GetParameters()[action.parameterIndex].name );
			}
			const auto used = GetExpressionIdentifiers( action.expression );
			identifiers.insert( used.begin(), used.end() );
		}
	}
	auto& parameters = json["parameters"];
	parameters = Json::array();
	for( const auto& parameter : network.GetParameters() )
	{
		if( identifiers.count( parameter.name ) != 0 )
		{
			parameters.push_back( WriteParameterJson( parameter ) );
		}
	}
}

// Subgraphs are written recursively; the depth is the nesting depth of subgraphs in the network

Json WriteNode( const Document& document, const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId id, GraphJsonMode mode ) // NOLINT(misc-no-recursion): see above
{
	const auto& node = *graph.GetNode( id );
	Json json;
	json["type"] = cmf::GetAnimationNodeTypeInfo( node.type ).name;
	json["name"] = node.name;
	auto& inputs = json["inputs"];
	inputs = Json::array();
	for( const auto value : node.inputConstants )
	{
		inputs.push_back( WriteFloat( value ) );
	}
	const auto position = document.GetNodePosition( graph, id ).value_or( Vec2{} );
	json["position"] = { position.x, position.y };
	json["settings"] = WriteSettings( graph.GetNetwork(), node.settings, mode );
	// The grid of blend views is editor state; automatic grids are left out
	const auto dimensions = GetBlendSpaceDimensions( node.type );
	const bool blend1D = dimensions == 1;
	if( dimensions != 0 )
	{
		const auto grid = document.GetBlendGrid( graph, id );
		if( grid.x != 0 )
		{
			json["gridX"] = grid.x;
		}
		if( !blend1D && grid.y != 0 )
		{
			json["gridY"] = grid.y;
		}
	}
	if( const auto* subgraph = graph.GetSubgraph( id ) )
	{
		json["graph"] = WriteGraphJson( document, *subgraph, subgraph->GetNodes(), mode );
	}
	if( const auto* stateMachine = std::get_if<cmf::AnimationStateMachineSettings>( &node.settings ) )
	{
		WriteStateMachine( document, graph, id, *stateMachine, mode, json );
	}
	return json;
}

}

Json WriteGraphJson( const Document& document, const cmf::AnimationGraphBuilder& graph, const std::vector<cmf::AnimationNodeId>& nodes, GraphJsonMode mode ) // NOLINT(misc-no-recursion): see WriteNode
{
	Json json;
	if( mode == GraphJsonMode::Document )
	{
		const auto view = document.GetView( graph );
		json["view"] = { view.pan.x, view.pan.y, view.zoom };
	}
	auto& nodeList = json["nodes"];
	nodeList = Json::array();
	for( const auto id : nodes )
	{
		nodeList.push_back( WriteNode( document, graph, id, mode ) );
	}
	auto& edgeList = json["edges"];
	edgeList = Json::array();
	const auto indexOf = [&nodes]( cmf::AnimationNodeId id ) { return static_cast<size_t>( std::find( nodes.begin(), nodes.end(), id ) - nodes.begin() ); };
	for( const auto& edge : graph.GetEdges() )
	{
		const auto from = indexOf( edge.from.node );
		const auto to = indexOf( edge.to.node );
		if( from < nodes.size() && to < nodes.size() )
		{
			edgeList.push_back( { from, edge.from.socket, to, edge.to.socket } );
		}
	}
	return json;
}

Json WriteParameterJson( const cmf::AnimationParameter& parameter )
{
	return { { "name", parameter.name }, { "default", WriteFloat( parameter.defaultValue ) }, { "min", WriteFloat( parameter.minValue ) }, { "max", WriteFloat( parameter.maxValue ) } };
}

Json WriteSignalJson( const cmf::AnimationSignal& signal, const cmf::AnimationNetworkBuilder& network )
{
	Json actions = Json::array();
	for( const auto& action : signal.actions )
	{
		const auto& parameters = network.GetParameters();
		Json parameter = action.parameterIndex < parameters.size() ? Json( parameters[action.parameterIndex].name ) : Json( nullptr );
		actions.push_back( { { "type", ActionTypeName( action.type ) }, { "parameter", std::move( parameter ) }, { "value", action.expression } } );
	}
	return { { "name", signal.name }, { "arguments", signal.argumentNames }, { "actions", std::move( actions ) } };
}

cmf::AnimationSignal ReadSignalJson( const Json& json, const cmf::AnimationNetworkBuilder& network, std::vector<std::string>& warnings )
{
	cmf::AnimationSignal signal;
	signal.name = json.value( "name", "" );
	signal.argumentNames = json.value( "arguments", std::vector<std::string>() );
	for( const auto& actionJson : json.value( "actions", Json::array() ) )
	{
		const auto type = actionJson.value( "type", "SetParameter" );
		if( type != ActionTypeName( cmf::AnimationSignalActionType::SetParameter ) )
		{
			warnings.push_back( "Signal '" + signal.name + "': action of unknown type '" + type + "' skipped" );
			continue;
		}
		cmf::AnimationSignalAction action;
		action.expression = actionJson.value( "value", "" );
		const auto parameter = actionJson.find( "parameter" );
		if( parameter != actionJson.end() && parameter->is_string() )
		{
			const auto name = parameter->get<std::string>();
			const auto index = network.FindParameter( name );
			if( index == cmf::AnimationNetworkBuilder::INVALID_PARAMETER )
			{
				warnings.push_back( "Signal '" + signal.name + "': action sets unknown parameter '" + name + "'" );
			}
			else
			{
				action.parameterIndex = index;
			}
		}
		signal.actions.push_back( std::move( action ) );
	}
	return signal;
}

cmf::AnimationParameter ReadParameterJson( const Json& json )
{
	cmf::AnimationParameter parameter;
	parameter.name = json.value( "name", "" );
	parameter.defaultValue = ReadFloat( json.value( "default", Json() ), 0.f );
	parameter.minValue = ReadFloat( json.value( "min", Json() ), -std::numeric_limits<float>::infinity() );
	parameter.maxValue = ReadFloat( json.value( "max", Json() ), std::numeric_limits<float>::infinity() );
	return parameter;
}

GraphJsonReader::GraphJsonReader( Document& document, std::vector<std::string>& warnings, GraphJsonMode mode ) :
	m_document( &document ),
	m_warnings( &warnings ),
	m_mode( mode )
{
}

// Subgraphs are read recursively; the depth is the nesting depth of subgraphs in the JSON
std::vector<cmf::AnimationNodeId> GraphJsonReader::ReadGraph( cmf::AnimationGraphBuilder& graph, const Json& contents, Vec2 offset ) // NOLINT(misc-no-recursion): see above
{
	if( m_mode == GraphJsonMode::Document )
	{
		const auto view = contents.find( "view" );
		if( view != contents.end() )
		{
			m_document->SetView( graph, { { view->at( 0 ).get<float>(), view->at( 1 ).get<float>() }, view->at( 2 ).get<float>() } );
		}
	}
	std::vector<cmf::AnimationNodeId> ids;
	for( const auto& node : contents.at( "nodes" ) )
	{
		ids.push_back( ReadNode( graph, node, offset ) );
	}
	for( const auto& edge : contents.at( "edges" ) )
	{
		const auto from = edge.at( 0 ).get<size_t>();
		const auto to = edge.at( 2 ).get<size_t>();
		if( from >= ids.size() || to >= ids.size() || !ids[from].IsSet() || !ids[to].IsSet() )
		{
			continue;
		}
		const auto result = graph.Connect( { ids[from], edge.at( 1 ).get<uint32_t>() }, { ids[to], edge.at( 3 ).get<uint32_t>() } );
		if( !result )
		{
			m_warnings->push_back( "Edge skipped: " + result.error );
		}
	}
	return ids;
}

cmf::AnimationNodeId GraphJsonReader::ReadNode( cmf::AnimationGraphBuilder& graph, const Json& json, Vec2 offset ) // NOLINT(misc-no-recursion): see ReadGraph
{
	const auto typeName = json.at( "type" ).get<std::string>();
	const auto type = NodeTypeFromName( typeName );
	if( !type )
	{
		m_warnings->push_back( "Unknown node type '" + typeName + "'" );
		return {};
	}
	const auto id = graph.AddNode( *type );
	if( !id.IsSet() )
	{
		m_warnings->push_back( typeName + " node can't be added to this graph" );
		return {};
	}
	static_cast<void>( graph.SetNodeName( id, json.value( "name", "" ) ) );
	const auto position = json.find( "position" );
	if( position != json.end() )
	{
		m_document->SetNodePosition( graph, id, { position->at( 0 ).get<float>() + offset.x, position->at( 1 ).get<float>() + offset.y } );
	}
	ApplySettings( graph, id, *type, json.value( "settings", Json::object() ) );
	if( GetBlendSpaceDimensions( *type ) != 0 )
	{
		ReadBlendGrid( graph, id, GetBlendSpaceDimensions( *type ) == 2, json );
	}
	const auto subgraphContents = json.find( "graph" );
	if( subgraphContents != json.end() )
	{
		if( auto* subgraph = graph.GetSubgraph( id ) )
		{
			// The contents define the interface of the subgraph, so they are read before the input constants
			ReadGraph( *subgraph, *subgraphContents, {} );
		}
	}
	if( *type == cmf::AnimationNodeType::StateMachine )
	{
		ReadStateMachine( graph, id, json );
	}
	const auto inputs = json.value( "inputs", Json::array() );
	for( uint32_t socket = 0; socket < inputs.size() && socket < graph.GetInputCount( id ); ++socket )
	{
		if( graph.GetInputType( { id, socket } ) == cmf::AnimationSocketType::Float )
		{
			const auto value = ReadFloat( inputs[socket], std::numeric_limits<float>::quiet_NaN() );
			if( !std::isnan( value ) )
			{
				static_cast<void>( graph.SetInputConstant( { id, socket }, value ) );
			}
		}
	}
	return id;
}

// State graphs are read recursively, see ReadGraph
void GraphJsonReader::ReadStateMachine( cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId id, const Json& json ) // NOLINT(misc-no-recursion): see above
{
	if( m_mode == GraphJsonMode::Clipboard )
	{
		for( const auto& parameter : json.value( "parameters", Json::array() ) )
		{
			FindOrAddParameter( parameter );
		}
		for( const auto& signal : json.value( "signals", Json::array() ) )
		{
			FindOrAddSignal( signal );
		}
	}
	for( const auto& state : json.value( "states", Json::array() ) )
	{
		const auto index = graph.AddState( id, state.value( "name", "" ) );
		auto& stateGraph = *graph.GetStateGraph( id, index );
		const auto position = state.find( "position" );
		if( position != state.end() )
		{
			m_document->SetStatePosition( stateGraph, { position->at( 0 ).get<float>(), position->at( 1 ).get<float>() } );
		}
		const auto contents = state.find( "graph" );
		if( contents != state.end() )
		{
			ReadGraph( stateGraph, *contents, {} );
		}
	}
	for( const auto& transitionJson : json.value( "transitions", Json::array() ) )
	{
		cmf::AnimationTransition transition;
		transition.fromState = transitionJson.at( "from" ).get<uint32_t>();
		transition.toState = transitionJson.at( "to" ).get<uint32_t>();
		const auto conditionName = transitionJson.value( "condition", "Expression" );
		const auto condition = ConditionFromName( conditionName );
		if( !condition )
		{
			m_warnings->push_back( "Transition skipped: unknown condition '" + conditionName + "'" );
			continue;
		}
		transition.condition = *condition;
		transition.expression = transitionJson.value( "expression", "" );
		transition.timeout = ReadFloat( transitionJson.value( "timeout", Json() ), 0.f );
		transition.duration = ReadFloat( transitionJson.value( "duration", Json() ), 0.f );
		const auto signal = transitionJson.find( "signal" );
		if( transition.condition == cmf::AnimationTransitionCondition::Signal && signal != transitionJson.end() && signal->is_string() )
		{
			transition.signal = FindSignal( signal->get<std::string>() );
		}
		// AddTransition only reports failure; ValidateTransition tells why
		const auto result = graph.ValidateTransition( id, transition );
		if( graph.AddTransition( id, transition ) == cmf::AnimationGraphBuilder::INVALID_INDEX )
		{
			m_warnings->push_back( "Transition skipped: " + result.error );
		}
	}
	const auto settings = json.value( "settings", Json::object() );
	const auto startState = settings.value( "startState", 0u );
	if( startState != 0 )
	{
		Check( graph.SetStartState( id, startState ) );
	}
	Check( graph.SetResumeOnActivate( id, settings.value( "resume", false ) ) );
	if( m_mode == GraphJsonMode::Document )
	{
		const auto view = json.find( "stateView" );
		if( view != json.end() )
		{
			m_document->SetStateMachineView( graph, id, { { view->at( 0 ).get<float>(), view->at( 1 ).get<float>() }, view->at( 2 ).get<float>() } );
		}
	}
	m_document->PlaceUnpositionedStates( graph, id );
}

void GraphJsonReader::Check( const cmf::ValidationResult& result )
{
	if( !result )
	{
		m_warnings->push_back( result.error );
	}
}

cmf::AnimationBlendSmoothing GraphJsonReader::ReadSmoothing( const Json& json, const char* key, cmf::AnimationBlendSmoothing fallback )
{
	const auto name = json.value( key, std::string( SmoothingName( fallback ) ) );
	if( const auto smoothing = SmoothingFromName( name ) )
	{
		return *smoothing;
	}
	m_warnings->push_back( "Unknown smoothing mode '" + name + "'" );
	return fallback;
}

void GraphJsonReader::ReadBlendGrid( cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId id, bool twoDimensional, const Json& json )
{
	BlendGrid grid;
	grid.x = ReadGridCount( json, "gridX" );
	grid.y = twoDimensional ? ReadGridCount( json, "gridY" ) : 0;
	m_document->SetBlendGrid( graph, id, grid );
}

uint32_t GraphJsonReader::ReadGridCount( const Json& json, const char* key )
{
	const auto it = json.find( key );
	if( it == json.end() )
	{
		return 0;
	}
	if( !it->is_number_unsigned() )
	{
		m_warnings->push_back( std::string( "Invalid grid '" ) + it->dump() + "'" );
		return 0;
	}
	const auto count = it->get<uint64_t>();
	if( count > MAX_BLEND_GRID )
	{
		m_warnings->push_back( "Grid " + std::to_string( count ) + " is limited to " + std::to_string( MAX_BLEND_GRID ) );
		return MAX_BLEND_GRID;
	}
	return static_cast<uint32_t>( count );
}

uint32_t GraphJsonReader::FindParameter( const Json& json )
{
	const auto name = json.get<std::string>();
	const auto index = m_document->GetNetwork().FindParameter( name );
	if( index == cmf::AnimationNetworkBuilder::INVALID_PARAMETER )
	{
		m_warnings->push_back( "Parameter node references unknown parameter '" + name + "'" );
	}
	return index;
}

uint32_t GraphJsonReader::FindOrAddParameter( const Json& json )
{
	auto& network = m_document->GetNetwork();
	const auto parameter = ReadParameterJson( json );
	const auto existing = network.FindParameter( parameter.name );
	if( existing != cmf::AnimationNetworkBuilder::INVALID_PARAMETER )
	{
		return existing;
	}
	const auto index = network.AddParameter( parameter );
	if( index == cmf::AnimationNetworkBuilder::INVALID_PARAMETER )
	{
		m_warnings->push_back( "Parameter '" + parameter.name + "' couldn't be added" );
	}
	return index;
}

uint32_t GraphJsonReader::FindSignal( const std::string& name )
{
	const auto index = m_document->GetNetwork().FindSignal( name );
	if( index == cmf::AnimationNetworkBuilder::INVALID_SIGNAL )
	{
		m_warnings->push_back( "Transition references unknown signal '" + name + "'" );
		return cmf::can::NO_INDEX;
	}
	return index;
}

void GraphJsonReader::FindOrAddSignal( const Json& json )
{
	auto& network = m_document->GetNetwork();
	const auto signal = ReadSignalJson( json, network, *m_warnings );
	if( network.FindSignal( signal.name ) != cmf::AnimationNetworkBuilder::INVALID_SIGNAL )
	{
		return;
	}
	if( network.AddSignal( signal ) == cmf::AnimationNetworkBuilder::INVALID_SIGNAL )
	{
		m_warnings->push_back( "Signal '" + signal.name + "' couldn't be added" );
	}
}

void GraphJsonReader::ApplySettings( cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId id, cmf::AnimationNodeType type, const Json& json )
{
	switch( type )
	{
	case cmf::AnimationNodeType::Output:
	case cmf::AnimationNodeType::SubgraphInput:
		Check( graph.SetInterfaceSocket( id, json.value( "socketName", "" ), SocketTypeFromName( json.value( "socketType", "Pose" ) ) ) );
		break;
	case cmf::AnimationNodeType::Parameter: {
		const auto parameter = json.find( "parameter" );
		if( parameter != json.end() )
		{
			const auto index = parameter->is_string() ? FindParameter( *parameter ) : FindOrAddParameter( *parameter );
			if( index != cmf::AnimationNetworkBuilder::INVALID_PARAMETER )
			{
				Check( graph.SetParameter( id, index ) );
			}
		}
		break;
	}
	case cmf::AnimationNodeType::AnimationSample: {
		Check( graph.SetAnimation( id, json.value( "asset", "" ), json.value( "animation", "" ) ) );
		Check( graph.SetSyncGroup( id, json.value( "syncGroup", "" ) ) );
		const auto roleName = json.value( "syncRole", GetSyncRoleName( cmf::AnimationSyncRole::WeightedLeader ) );
		if( const auto role = FindSyncRole( roleName ) )
		{
			Check( graph.SetSyncRole( id, *role ) );
		}
		else
		{
			m_warnings->push_back( "Unknown sync role '" + roleName + "'" );
		}
		break;
	}
	case cmf::AnimationNodeType::Switch:
		Check( graph.SetPoseInputCount( id, json.value( "poseInputs", 2u ) ) );
		break;
	case cmf::AnimationNodeType::RandomSwitch:
		Check( graph.SetPoseInputCount( id, json.value( "poseInputs", 2u ) ) );
		Check( graph.SetRandomWeights( id, json.value( "weights", std::vector<float>() ) ) );
		Check( graph.SetRerollOnActivate( id, json.value( "reroll", false ) ) );
		break;
	case cmf::AnimationNodeType::NamedBoneWeights:
		Check( graph.SetBoneMask( id, json.value( "mask", "" ) ) );
		Check( graph.SetMaskCurveWeight( id, json.value( "curveWeight", 0.f ) ) );
		break;
	case cmf::AnimationNodeType::BoneWeights:
		Check( graph.SetBoneWeights( id, ReadNamedWeights( json.value( "weights", Json::array() ) ), json.value( "default", 0.f ) ) );
		Check( graph.SetCurveWeights( id, ReadNamedWeights( json.value( "curveWeights", Json::array() ) ), json.value( "curveDefault", 0.f ) ) );
		break;
	case cmf::AnimationNodeType::Expression: {
		const auto expression = json.value( "expression", "" );
		if( !expression.empty() )
		{
			Check( graph.SetExpression( id, expression, json.value( "inputs", std::vector<std::string>() ) ) );
		}
		break;
	}
	case cmf::AnimationNodeType::AdditiveBlend:
		Check( graph.SetAdditiveBlend( id, { ReadAdditiveSpace( json ) } ) );
		break;
	case cmf::AnimationNodeType::RestPose:
	case cmf::AnimationNodeType::Blend:
	case cmf::AnimationNodeType::Subgraph:
	case cmf::AnimationNodeType::StateMachine: // The state machine settings refer to the states, which are created by ReadStateMachine
		break;
	case cmf::AnimationNodeType::NetworkReference: {
		Check( graph.SetNetworkReference( id, json.value( "network", "" ) ) );
		// The stored inputs are kept even if the referenced network changed, so that edges to them are restored
		std::vector<cmf::AnimationReferenceInput> inputs;
		for( const auto& input : json.value( "inputs", Json::array() ) )
		{
			inputs.push_back( { input.value( "name", "" ), input.value( "overridden", false ) } );
		}
		Check( graph.SetReferenceInputs( id, std::move( inputs ) ) );
		break;
	}
	case cmf::AnimationNodeType::Blend1D:
		Check( SetBlendSpaceSettings( graph, id, ReadBlendSpace<cmf::AnimationBlend1DSettings>( json ) ) );
		break;
	case cmf::AnimationNodeType::Blend2D:
		Check( SetBlendSpaceSettings( graph, id, ReadBlendSpace<cmf::AnimationBlend2DSettings>( json ) ) );
		break;
	case cmf::AnimationNodeType::AdditiveBlend1D:
		Check( SetBlendSpaceSettings( graph, id, ReadBlendSpace<cmf::AnimationAdditiveBlend1DSettings>( json ) ) );
		break;
	case cmf::AnimationNodeType::AdditiveBlend2D:
		Check( SetBlendSpaceSettings( graph, id, ReadBlendSpace<cmf::AnimationAdditiveBlend2DSettings>( json ) ) );
		break;
	case cmf::AnimationNodeType::RuntimeAnimation:
		Check( graph.SetRuntimeAnimationName( id, json.value( "runtimeName", "" ) ) );
		break;
	}
}

cmf::AnimationAdditiveSpace GraphJsonReader::ReadAdditiveSpace( const Json& json )
{
	const auto name = json.value( "additiveSpace", std::string( AdditiveSpaceName( cmf::AnimationAdditiveSpace::Local ) ) );
	if( const auto space = AdditiveSpaceFromName( name ) )
	{
		return *space;
	}
	m_warnings->push_back( "Unknown additive space '" + name + "'" );
	return cmf::AnimationAdditiveSpace::Local;
}

template <typename Settings>
Settings GraphJsonReader::ReadBlendSpace( const Json& json )
{
	Settings settings;
	for( const auto& entryJson : json.value( "animations", Json::array() ) )
	{
		auto& entry = settings.entries.emplace_back();
		entry.assetPath = entryJson.value( "asset", "" );
		entry.animationName = entryJson.value( "animation", "" );
		entry.x = entryJson.value( "x", 0.f );
		if constexpr( IS_BLEND_2D_SPACE<Settings> )
		{
			entry.y = entryJson.value( "y", 0.f );
		}
		if constexpr( IS_ADDITIVE_BLEND_SPACE<Settings> )
		{
			const auto basePoseName = entryJson.value( "basePose", std::string( BasePoseName( entry.basePose ) ) );
			if( const auto basePose = BasePoseFromName( basePoseName ) )
			{
				entry.basePose = *basePose;
			}
			else
			{
				m_warnings->push_back( "Unknown base pose '" + basePoseName + "'" );
			}
			entry.baseTime = ReadFloat( entryJson.value( "baseTime", Json() ), entry.baseTime );
		}
	}
	if constexpr( IS_ADDITIVE_BLEND_SPACE<Settings> )
	{
		settings.additiveSpace = ReadAdditiveSpace( json );
	}
	settings.minX = json.value( "minX", settings.minX );
	settings.maxX = json.value( "maxX", settings.maxX );
	settings.synchronized = json.value( "synchronized", settings.synchronized );
	settings.extrapolateSpeed = json.value( "extrapolateSpeed", settings.extrapolateSpeed );
	if constexpr( IS_BLEND_2D_SPACE<Settings> )
	{
		settings.inputNameX = json.value( "inputNameX", settings.inputNameX );
		settings.inputNameY = json.value( "inputNameY", settings.inputNameY );
		settings.minY = json.value( "minY", settings.minY );
		settings.maxY = json.value( "maxY", settings.maxY );
		settings.smoothingTimeX = json.value( "smoothingTimeX", settings.smoothingTimeX );
		settings.smoothingTimeY = json.value( "smoothingTimeY", settings.smoothingTimeY );
		settings.smoothingX = ReadSmoothing( json, "smoothingX", settings.smoothingX );
		settings.smoothingY = ReadSmoothing( json, "smoothingY", settings.smoothingY );
		const auto modeName = json.value( "mode", std::string( Blend2DModeName( settings.mode ) ) );
		if( const auto blendMode = Blend2DModeFromName( modeName ) )
		{
			settings.mode = *blendMode;
		}
		else
		{
			m_warnings->push_back( "Unknown blend mode '" + modeName + "'" );
		}
	}
	else
	{
		settings.inputName = json.value( "inputName", settings.inputName );
		settings.smoothingTime = json.value( "smoothingTime", settings.smoothingTime );
		settings.smoothing = ReadSmoothing( json, "smoothing", settings.smoothing );
	}
	return settings;
}
}
