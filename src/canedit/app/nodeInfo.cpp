// Copyright © 2026 CCP ehf.

#include "nodeInfo.h"

#include "blendSpaces.h"
#include "runtimeAnimations.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace canedit
{
namespace
{

using Type = cmf::AnimationNodeType;

constexpr size_t SUMMARY_BUFFER_SIZE = 32;

bool HasBoneMask( const cmf::Skeleton& skeleton, const std::string& name )
{
	return std::any_of( skeleton.boneMasks.begin(), skeleton.boneMasks.end(), [&name]( const cmf::BoneMask& mask ) { return cmf::ToStdString( mask.name ) == name; } );
}

bool HasBone( const cmf::Skeleton& skeleton, const std::string& name )
{
	return std::any_of( skeleton.bones.begin(), skeleton.bones.end(), [&name]( const cmf::String& bone ) { return cmf::ToStdString( bone ) == name; } );
}

bool IsValidSmoothingTime( float time )
{
	return std::isfinite( time ) && time >= 0.f;
}

// Adds warnings about an animation that plays the rest pose because it is missing; prefix names the animation
void DiagnoseAnimation( const cmf::AnimationNetworkBuilder& network, const std::string& assetPath, const std::string& animationName, const std::string& prefix, const char* fallback, NodeIssues& issues )
{
	if( assetPath.empty() )
	{
		issues.warnings.push_back( prefix + "No animation is set; " + fallback );
		return;
	}
	const auto* data = network.GetAssetData( assetPath );
	if( data == nullptr )
	{
		if( !network.HasPendingAssets() )
		{
			issues.warnings.push_back( prefix + "'" + assetPath + "' failed to load; " + fallback );
		}
	}
	else if( network.GetAnimation( assetPath, animationName ) == nullptr )
	{
		issues.warnings.push_back( prefix + "Animation '" + animationName + "' not found; " + fallback );
	}
}

void DiagnoseSample( const cmf::AnimationNetworkBuilder& network, const cmf::AnimationSampleSettings& sample, NodeIssues& issues )
{
	DiagnoseAnimation( network, sample.assetPath, sample.animationName, {}, "the node plays the rest pose", issues );
}

// Adds the problems of the base pose of an animation of an additive node; prefix names the animation
template <typename Entry>
void DiagnoseBase( const cmf::AnimationNetworkBuilder& network, const Entry& entry, const std::string& prefix, NodeIssues& issues )
{
	if( !std::isfinite( entry.baseTime ) )
	{
		issues.errors.push_back( prefix + "The base time must be finite" );
		return;
	}
	if( entry.basePose != cmf::AnimationAdditiveBasePose::AnimationFrame || entry.assetPath.empty() )
	{
		return;
	}
	const auto* animation = network.GetAnimation( entry.assetPath, entry.animationName );
	if( animation != nullptr && ( entry.baseTime < 0.f || entry.baseTime > animation->duration ) )
	{
		issues.warnings.push_back( prefix + "The base time is outside the animation; the base pose uses its closest frame" );
	}
}

// Adds the problems of the animations of a blend space node
template <typename Settings>
void DiagnoseBlendEntries( const cmf::AnimationNetworkBuilder& network, const Settings& blend, NodeIssues& issues )
{
	constexpr bool additive = IS_ADDITIVE_BLEND_SPACE<Settings>;
	for( const auto& entry : blend.entries )
	{
		const auto prefix = GetBlendEntryTitle( entry ) + ": ";
		DiagnoseAnimation( network, entry.assetPath, entry.animationName, prefix, additive ? "it adds nothing" : "it plays the rest pose", issues );
		if constexpr( additive )
		{
			DiagnoseBase( network, entry, prefix, issues );
		}
	}
}

// Returns the warning for a blend space node without animations
template <typename Settings>
const char* GetNoAnimationsWarning()
{
	return IS_ADDITIVE_BLEND_SPACE<Settings> ? "No animations are set; the node passes its pose through" : "No animations are set; the node plays the rest pose";
}

template <typename Settings>
void DiagnoseBlend1D( const cmf::AnimationNetworkBuilder& network, const Settings& blend, NodeIssues& issues )
{
	if( !( blend.minX < blend.maxX ) )
	{
		issues.errors.emplace_back( "The minimum x must be less than the maximum x" );
	}
	if( !IsValidSmoothingTime( blend.smoothingTime ) )
	{
		issues.errors.emplace_back( "The smoothing time must not be negative" );
	}
	if( blend.entries.empty() )
	{
		issues.warnings.emplace_back( GetNoAnimationsWarning<Settings>() );
		return;
	}
	std::vector<float> positions;
	for( const auto& entry : blend.entries )
	{
		positions.push_back( entry.x );
	}
	DiagnoseBlendEntries( network, blend, issues );
	std::sort( positions.begin(), positions.end() );
	if( std::adjacent_find( positions.begin(), positions.end() ) != positions.end() )
	{
		issues.errors.emplace_back( "Several animations are at the same x" );
	}
	if( blend.extrapolateSpeed && ( positions.front() < blend.minX || positions.back() > blend.maxX ) )
	{
		issues.warnings.emplace_back( "Animations outside the x range play at an extrapolated speed" );
	}
}

template <typename Settings>
void DiagnoseBlend2DLayout( const Settings& blend, NodeIssues& issues )
{
	std::vector<std::pair<float, float>> positions;
	std::vector<Vector2> points;
	for( const auto& entry : blend.entries )
	{
		positions.emplace_back( entry.x, entry.y );
		points.emplace_back( entry.x, entry.y );
	}
	std::sort( positions.begin(), positions.end() );
	if( std::adjacent_find( positions.begin(), positions.end() ) != positions.end() )
	{
		issues.errors.emplace_back( "Several animations are at the same position" );
	}
	else if( blend.minX < blend.maxX && blend.minY < blend.maxY && points.size() >= 2 && cmf::GetBlend2DTriangles( points, { blend.minX, blend.maxX, blend.minY, blend.maxY } ).empty() )
	{
		issues.warnings.emplace_back( "The animations lie on a line, so the blend only changes along it" );
	}
	const auto outside = [&blend]( const std::pair<float, float>& position ) { return position.first < blend.minX || position.first > blend.maxX || position.second < blend.minY || position.second > blend.maxY; };
	if( blend.extrapolateSpeed && std::any_of( positions.begin(), positions.end(), outside ) )
	{
		issues.warnings.emplace_back( "Animations outside the ranges play at an extrapolated speed" );
	}
}

template <typename Settings>
void DiagnoseBlend2D( const cmf::AnimationNetworkBuilder& network, const Settings& blend, NodeIssues& issues )
{
	if( !( blend.minX < blend.maxX ) )
	{
		issues.errors.emplace_back( "The minimum x must be less than the maximum x" );
	}
	if( !( blend.minY < blend.maxY ) )
	{
		issues.errors.emplace_back( "The minimum y must be less than the maximum y" );
	}
	if( !IsValidSmoothingTime( blend.smoothingTimeX ) )
	{
		issues.errors.emplace_back( "The smoothing time of x must not be negative" );
	}
	if( !IsValidSmoothingTime( blend.smoothingTimeY ) )
	{
		issues.errors.emplace_back( "The smoothing time of y must not be negative" );
	}
	if( blend.entries.empty() )
	{
		issues.warnings.emplace_back( GetNoAnimationsWarning<Settings>() );
		return;
	}
	DiagnoseBlendEntries( network, blend, issues );
	DiagnoseBlend2DLayout( blend, issues );
}

void DiagnoseReference( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationNetworkReferenceSettings& reference, NodeIssues& issues )
{
	if( reference.networkPath.empty() )
	{
		issues.warnings.emplace_back( "No network is set; the node plays the rest pose" );
		return;
	}
	const auto& network = graph.GetNetwork();
	if( network.GetReferencedNetwork( reference.networkPath ) == nullptr )
	{
		if( !network.HasPendingAssets() )
		{
			issues.warnings.push_back( "'" + reference.networkPath + "' failed to load; the node plays the rest pose" );
		}
		return;
	}
	if( graph.AreReferenceInputsOutOfDate( node ) )
	{
		issues.warnings.emplace_back( "The inputs don't match the parameters of the network; use Refresh Inputs" );
	}
}

void DiagnoseInputs( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, NodeIssues& issues )
{
	for( uint32_t socket = 0; socket < graph.GetInputCount( node ); ++socket )
	{
		if( graph.GetInputType( { node, socket } ) == cmf::AnimationSocketType::Pose && !graph.GetConnection( { node, socket } ) )
		{
			issues.errors.push_back( "Input '" + graph.GetInputName( { node, socket } ) + "' is not connected" );
		}
	}
}

void DiagnoseBoneWeights( const cmf::Skeleton* skeleton, const cmf::AnimationBoneWeightsSettings& weights, NodeIssues& issues )
{
	if( skeleton == nullptr )
	{
		return;
	}
	for( const auto& weight : weights.weights )
	{
		if( !HasBone( *skeleton, weight.bone ) )
		{
			issues.warnings.push_back( "Bone '" + weight.bone + "' not found" );
		}
	}
}

void DiagnoseStateMachine( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationStateMachineSettings& stateMachine, NodeIssues& issues )
{
	if( stateMachine.stateNames.empty() )
	{
		issues.errors.emplace_back( "The state machine has no states" );
	}
	for( uint32_t state = 0; state < stateMachine.stateNames.size(); ++state )
	{
		for( const auto& error : DiagnoseState( graph, node, state ) )
		{
			issues.errors.push_back( GetStateTitle( stateMachine, state ) + ": " + error );
		}
	}
	for( const auto& transition : stateMachine.transitions )
	{
		if( const auto error = DiagnoseTransition( graph, node, transition ) )
		{
			issues.errors.push_back( "Transition " + GetStateTitle( stateMachine, transition.fromState ) + " to " + GetStateTitle( stateMachine, transition.toState ) + ": " + *error );
		}
	}
}

/// Returns the file name part of an asset path
std::string GetFileName( const std::string& path )
{
	const auto slash = path.find_last_of( "/\\:" );
	return slash == std::string::npos ? path : path.substr( slash + 1 );
}

std::string GetSampleSummary( const cmf::AnimationSampleSettings& sample )
{
	if( sample.assetPath.empty() )
	{
		return "<no animation>";
	}
	const auto file = GetFileName( sample.assetPath );
	return sample.animationName.empty() ? file : sample.animationName + " (" + file + ")";
}

std::string GetStateMachineSummary( const cmf::AnimationStateMachineSettings& stateMachine )
{
	const auto count = stateMachine.stateNames.size();
	if( count == 0 )
	{
		return "<no states>";
	}
	return std::to_string( count ) + ( count == 1 ? " state, start: " : " states, start: " ) + GetStateTitle( stateMachine, stateMachine.startState );
}
}

const std::vector<NodeCategory>& GetNodeCategories()
{
	static const std::vector<NodeCategory> categories = {
		{ "Interface", IM_COL32( 90, 90, 110, 255 ), { Type::Output, Type::SubgraphInput } },
		{ "Poses", IM_COL32( 150, 105, 40, 255 ), { Type::AnimationSample, Type::RestPose, Type::RuntimeAnimation } },
		{ "Blending", IM_COL32( 160, 70, 60, 255 ), { Type::Blend, Type::Blend1D, Type::Blend2D, Type::AdditiveBlend, Type::AdditiveBlend1D, Type::AdditiveBlend2D, Type::Switch, Type::RandomSwitch } },
		{ "Values", IM_COL32( 60, 120, 70, 255 ), { Type::Parameter, Type::Expression } },
		{ "Bone Weights", IM_COL32( 60, 90, 150, 255 ), { Type::NamedBoneWeights, Type::BoneWeights } },
		{ "Structure", IM_COL32( 110, 70, 140, 255 ), { Type::Subgraph, Type::StateMachine, Type::NetworkReference } },
	};
	return categories;
}

ImU32 GetNodeColor( cmf::AnimationNodeType type )
{
	for( const auto& category : GetNodeCategories() )
	{
		if( std::find( category.types.begin(), category.types.end(), type ) != category.types.end() )
		{
			return category.color;
		}
	}
	return IM_COL32( 90, 90, 90, 255 );
}

ImU32 GetSocketColor( cmf::AnimationSocketType type )
{
	switch( type )
	{
	case cmf::AnimationSocketType::Pose:
		return IM_COL32( 235, 175, 70, 255 );
	case cmf::AnimationSocketType::BoneWeights:
		return IM_COL32( 110, 160, 245, 255 );
	case cmf::AnimationSocketType::Float:
		return IM_COL32( 120, 210, 120, 255 );
	}
	return IM_COL32( 200, 200, 200, 255 );
}

const char* GetSocketTypeName( cmf::AnimationSocketType type )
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
	return "Unknown";
}

const char* GetNodeDescription( cmf::AnimationNodeType type )
{
	switch( type )
	{
	case Type::Output:
		return "Output of the graph. The root graph has one Output node; in subgraphs each Output node is an output socket of the Subgraph node.";
	case Type::SubgraphInput:
		return "Input socket of a subgraph, provided by the Subgraph node in the parent graph.";
	case Type::Parameter:
		return "Value of a control parameter of the network.";
	case Type::AnimationSample:
		return "Plays an animation. The time input overrides the playhead when connected.";
	case Type::RestPose:
		return "The rest pose of the skeleton.";
	case Type::Blend:
		return "Blends two poses by alpha, optionally per bone.";
	case Type::Switch:
		return "Selects one of its pose inputs by the selector value.";
	case Type::RandomSwitch:
		return "Picks a random pose input when the selected one finishes an animation cycle.";
	case Type::AdditiveBlend:
		return "Adds the difference between the additive and base poses to a pose.";
	case Type::NamedBoneWeights:
		return "Bone weights from a bone mask of the skeleton.";
	case Type::BoneWeights:
		return "Bone weights listed per bone.";
	case Type::Subgraph:
		return "A nested graph. Double-click to open it.";
	case Type::Expression:
		return "Computes a value from its inputs, for example 'min( speed / 4, 1 )'.";
	case Type::StateMachine:
		return "Plays one of its states, each a nested graph, and switches between them along transitions. Double-click to open it.";
	case Type::NetworkReference:
		return "Plays another network, from an exported .can file. Its inputs feed the parameters of that network.";
	case Type::Blend1D:
		return "Blends animations placed along an axis by the value of its x input. Double-click to edit the animations.";
	case Type::Blend2D:
		return "Blends animations placed in a plane by the values of its x and y inputs. Double-click to edit the animations.";
	case Type::AdditiveBlend1D:
		return "Blends additive animations placed along an axis by the value of its x input and adds them to a pose, scaled by alpha. Double-click to edit the animations.";
	case Type::AdditiveBlend2D:
		return "Blends additive animations placed in a plane by the values of its x and y inputs and adds them to a pose, scaled by alpha. Double-click to edit the animations.";
	case Type::RuntimeAnimation:
		return "Plays animations the game chooses at runtime over its pose input, found by its name. Passes the pose through while it plays nothing.";
	}
	return "";
}

std::string GetNodeTitle( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node )
{
	const auto* data = graph.GetNode( node );
	if( data == nullptr )
	{
		return {};
	}
	if( !data->name.empty() )
	{
		return data->name;
	}
	return cmf::GetAnimationNodeTypeInfo( data->type ).name;
}

std::string GetNodeSummary( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node )
{
	const auto* data = graph.GetNode( node );
	if( data == nullptr )
	{
		return {};
	}
	if( const auto* sample = std::get_if<cmf::AnimationSampleSettings>( &data->settings ) )
	{
		return GetSampleSummary( *sample );
	}
	if( const auto* parameter = std::get_if<cmf::AnimationParameterSettings>( &data->settings ) )
	{
		const auto& parameters = graph.GetNetwork().GetParameters();
		return parameter->parameterIndex < parameters.size() ? parameters[parameter->parameterIndex].name : "<no parameter>";
	}
	if( const auto* mask = std::get_if<cmf::AnimationNamedBoneWeightsSettings>( &data->settings ) )
	{
		return mask->maskName.empty() ? "<no mask>" : mask->maskName;
	}
	if( const auto* expression = std::get_if<cmf::AnimationExpressionSettings>( &data->settings ) )
	{
		return expression->expression.empty() ? "<no expression>" : expression->expression;
	}
	if( const auto* interfaceSettings = std::get_if<cmf::AnimationInterfaceSettings>( &data->settings ) )
	{
		return interfaceSettings->name;
	}
	if( const auto* reference = std::get_if<cmf::AnimationNetworkReferenceSettings>( &data->settings ) )
	{
		return reference->networkPath.empty() ? "<no network>" : GetFileName( reference->networkPath );
	}
	if( const auto* stateMachine = std::get_if<cmf::AnimationStateMachineSettings>( &data->settings ) )
	{
		return GetStateMachineSummary( *stateMachine );
	}
	if( const auto* runtime = std::get_if<cmf::AnimationRuntimeAnimationSettings>( &data->settings ) )
	{
		return runtime->name.empty() ? "<no name>" : runtime->name;
	}
	size_t count = 0;
	if( !VisitBlendSpace( graph, node, [&count]( const auto& blend ) { count = blend.entries.size(); } ) )
	{
		return {};
	}
	return count == 0 ? std::string( "<no animations>" ) : std::to_string( count ) + ( count == 1 ? " animation" : " animations" );
}

std::string GetBlendEntryTitle( const std::string& assetPath, const std::string& animationName )
{
	if( !animationName.empty() )
	{
		return animationName;
	}
	return assetPath.empty() ? std::string( "<no animation>" ) : GetFileName( assetPath );
}

std::string GetBlendEntryTitle( const cmf::AnimationBlend1DEntry& entry )
{
	return GetBlendEntryTitle( entry.assetPath, entry.animationName );
}

std::string GetBlendEntryTitle( const cmf::AnimationBlend2DEntry& entry )
{
	return GetBlendEntryTitle( entry.assetPath, entry.animationName );
}

ImU32 GetBlendEntryColor( size_t index )
{
	// Hues spaced by the golden ratio stay distinct for any number of animations
	constexpr float goldenRatio = 0.618034f;
	constexpr float saturation = 0.55f;
	constexpr float value = 0.95f;
	const float hue = std::fmod( static_cast<float>( index ) * goldenRatio, 1.f );
	return ImColor::HSV( hue, saturation, value );
}

std::string GetStateTitle( const cmf::AnimationStateMachineSettings& settings, uint32_t state )
{
	if( state >= settings.stateNames.size() )
	{
		return {};
	}
	const auto& name = settings.stateNames[state];
	return name.empty() ? "State #" + std::to_string( state ) : name;
}

std::string GetTransitionSummary( const cmf::AnimationNetworkBuilder& network, const cmf::AnimationTransition& transition )
{
	std::string summary;
	switch( transition.condition )
	{
	case cmf::AnimationTransitionCondition::Expression:
		summary = transition.expression.empty() ? "<no expression>" : transition.expression;
		break;
	case cmf::AnimationTransitionCondition::AnimationFinished:
		summary = "animation finished";
		break;
	case cmf::AnimationTransitionCondition::Timeout: {
		std::array<char, SUMMARY_BUFFER_SIZE> buffer{};
		std::snprintf( buffer.data(), buffer.size(), "after %gs", static_cast<double>( transition.timeout ) ); // NOLINT(cppcoreguidelines-pro-type-vararg): formatting a number
		summary = buffer.data();
		break;
	}
	case cmf::AnimationTransitionCondition::Signal: {
		const auto& signals = network.GetSignals();
		summary = transition.signal < signals.size() ? "signal " + signals[transition.signal].name : "<no signal>";
		if( !transition.expression.empty() )
		{
			summary += " if " + transition.expression;
		}
		break;
	}
	}
	if( transition.duration > 0.f )
	{
		std::array<char, SUMMARY_BUFFER_SIZE> buffer{};
		std::snprintf( buffer.data(), buffer.size(), " (blend %gs)", static_cast<double>( transition.duration ) ); // NOLINT(cppcoreguidelines-pro-type-vararg): formatting a number
		summary += buffer.data();
	}
	return summary;
}

std::vector<std::string> DiagnoseState( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, uint32_t state )
{
	std::vector<std::string> errors;
	const auto* stateGraph = graph.GetStateGraph( node, state );
	if( stateGraph == nullptr )
	{
		return errors;
	}
	const auto output = stateGraph->GetOutputNode();
	if( !output.IsSet() )
	{
		errors.emplace_back( "The state has no Output node" );
	}
	else if( !stateGraph->GetConnection( { output, 0 } ) )
	{
		errors.emplace_back( "The Output node of the state is not connected" );
	}
	return errors;
}

std::optional<std::string> DiagnoseTransition( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationTransition& transition )
{
	if( transition.condition == cmf::AnimationTransitionCondition::Expression && transition.expression.empty() )
	{
		return std::string( "No expression is set" );
	}
	if( transition.condition == cmf::AnimationTransitionCondition::Signal && transition.signal >= graph.GetNetwork().GetSignals().size() )
	{
		return std::string( "No signal is set" );
	}
	const auto result = graph.ValidateTransition( node, transition );
	if( !result )
	{
		return result.error;
	}
	return std::nullopt;
}

NodeIssues DiagnoseNode( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node )
{
	NodeIssues issues;
	const auto* data = graph.GetNode( node );
	if( data == nullptr )
	{
		return issues;
	}
	DiagnoseInputs( graph, node, issues );
	const auto& network = graph.GetNetwork();
	const auto* skeleton = network.GetSkeleton();
	if( const auto* sample = std::get_if<cmf::AnimationSampleSettings>( &data->settings ) )
	{
		DiagnoseSample( network, *sample, issues );
	}
	else if( const auto* mask = std::get_if<cmf::AnimationNamedBoneWeightsSettings>( &data->settings ) )
	{
		if( mask->maskName.empty() || ( skeleton != nullptr && !HasBoneMask( *skeleton, mask->maskName ) ) )
		{
			issues.warnings.emplace_back( "Bone mask not found; all bones are weighted fully" );
		}
	}
	else if( const auto* weights = std::get_if<cmf::AnimationBoneWeightsSettings>( &data->settings ) )
	{
		DiagnoseBoneWeights( skeleton, *weights, issues );
	}
	else if( const auto* expression = std::get_if<cmf::AnimationExpressionSettings>( &data->settings ) )
	{
		if( expression->expression.empty() )
		{
			issues.errors.emplace_back( "No expression is set" );
		}
	}
	else if( const auto* parameter = std::get_if<cmf::AnimationParameterSettings>( &data->settings ) )
	{
		if( parameter->parameterIndex >= network.GetParameters().size() )
		{
			issues.errors.emplace_back( "No parameter is selected" );
		}
	}
	else if( const auto* reference = std::get_if<cmf::AnimationNetworkReferenceSettings>( &data->settings ) )
	{
		DiagnoseReference( graph, node, *reference, issues );
	}
	else if( const auto* runtime = std::get_if<cmf::AnimationRuntimeAnimationSettings>( &data->settings ) )
	{
		if( runtime->name.empty() )
		{
			issues.errors.emplace_back( "No name is set" );
		}
		else if( const auto count = CountRuntimeAnimationNames( network )[runtime->name]; count > 1 )
		{
			issues.errors.push_back( std::to_string( count ) + " RuntimeAnimation nodes are named '" + runtime->name + "'; names must be unique in the network" );
		}
	}
	else if( const auto* stateMachine = std::get_if<cmf::AnimationStateMachineSettings>( &data->settings ) )
	{
		DiagnoseStateMachine( graph, node, *stateMachine, issues );
	}
	else
	{
		VisitBlendSpace( graph, node, [&network, &issues]( const auto& blend ) {
			if constexpr( IS_BLEND_2D_SPACE<std::decay_t<decltype( blend )>> )
			{
				DiagnoseBlend2D( network, blend, issues );
			}
			else
			{
				DiagnoseBlend1D( network, blend, issues );
			}
		} );
	}
	return issues;
}

bool CanAddNode( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeType type )
{
	if( graph.HasInterface() )
	{
		return true;
	}
	if( type == Type::SubgraphInput )
	{
		return false;
	}
	return type != Type::Output || !graph.GetOutputNode().IsSet();
}

}
