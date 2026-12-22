// Copyright © 2026 CCP ehf.

#include "animationnetworkcompiled.h"

#include "animationinternal.h"
#include "animationnetworkformat.h"
#include "cmf/animationmarkers.h"
#include "posekernels.h"

#include "cmf/transforms.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <numeric>
#include <set>
#include <tuple>

namespace cmf::detail
{
namespace
{

/** A node in the flattened network: a node of one of the graphs of the network played in a scope. */
struct NodeRef
{
	/** Index in Compiler::m_scopes. */
	uint32_t scope = 0;
	uint32_t graph = can::NO_INDEX;
	uint32_t node = can::NO_INDEX;

	bool operator==( const NodeRef& other ) const
	{
		return scope == other.scope && graph == other.graph && node == other.node;
	}
};

/** An instance of a network in the flattened network: the root network, or a network played by a NetworkReference
* node. Every NetworkReference node gets its own scope, so that its nodes have their own state. */
struct Scope // NOLINT(bugprone-exception-escape): the implicit move constructor of std::map is not noexcept in some standard libraries
{
	/** Index of the network in the networks loaded by the AnimationNetwork. */
	uint32_t network = 0;
	const can::NetworkData* data = nullptr;
	/** The NetworkReference node playing the network, or a scope of can::NO_INDEX for the root scope. */
	NodeRef reference = { can::NO_INDEX, can::NO_INDEX, can::NO_INDEX };
	/** For each node, the index of its pose operation, float slot or bone weight array, depending on its type. */
	std::vector<std::vector<uint32_t>> results;
	/** For each subgraph, the Subgraph node that contains it (graph and node index). */
	std::vector<std::pair<uint32_t, uint32_t>> parents;
	/** Scope of each NetworkReference node (graph and node index) whose network is played. */
	std::map<std::pair<uint32_t, uint32_t>, uint32_t> children;
	/** Referenced networks: index in Compiler::m_overrides of each parameter a signal action sets. */
	std::map<uint32_t, uint32_t> overrides;
	/** Index in Compiler::m_signals of each signal of the network. */
	std::vector<uint32_t> signals;
};

/** A parameter of a referenced network that signal actions set. It gets its own float slot, a copy of the input that
* feeds the parameter, so that an action can replace the value for one update. */
struct ParameterOverride
{
	uint32_t scope = 0;
	uint32_t parameter = 0;
	/** Float slot of the copy, or NO_INDEX until it is created. */
	uint32_t slot = can::NO_INDEX;
};

/** An expression of a signal action or transition guard waiting to be parsed. */
struct PendingExpression
{
	std::string text;
	/** Names of the arguments of the signal. */
	std::vector<std::string> arguments;
};

/** Where the value of an input socket comes from after inlining subgraphs. */
struct Source
{
	enum class Kind : uint8_t
	{
		/** The input is not connected and has no constant (pose and bone weight inputs). */
		None,
		/** The input is not connected; it uses a constant. */
		Constant,
		/** The input is connected to the output of a node. */
		Node,
		/** The input is fed by a parameter of a referenced network that signal actions set; see ParameterOverride. */
		Override,
	};

	Kind kind = Kind::None;
	NodeRef node;
	float constant = 0.f;
	/** The constant is the value of a parameter of a referenced network. Like the parameters of the root network, it
	* counts as a connected value, for example for the time input of AnimationSample nodes. */
	bool parameter = false;
	/** Override: index in Compiler::m_overrides. */
	uint32_t override = can::NO_INDEX;
};

std::vector<std::string> GetSignalArgumentNames( const can::Signal& signal )
{
	std::vector<std::string> names;
	names.reserve( signal.argumentNames.size() );
	for( const auto& name : signal.argumentNames )
	{
		names.push_back( ToStdString( name ) );
	}
	return names;
}

/** The markers an animation is played with, from a CAM file. */
struct MarkerSource
{
	/** Markers of the animation, or nullptr if the animation isn't played with a CAM file or the file has no markers
	* for it. */
	const cam::AnimationMarkers* markers = nullptr;
	/** Path of the CAM file. */
	std::string_view path;
};

/** Collects the operations and data of the network before they are copied into the memory block. */
class Compiler
{
public:
	Compiler( const AnimationNetwork& network, std::vector<std::string>& errors ) :
		m_network( &network ),
		m_data( network.GetData() ),
		m_skeleton( network.GetSkeleton() ),
		m_boneCount( m_skeleton ? static_cast<uint32_t>( m_skeleton->bones.size() ) : 0 ),
		m_parameterCount( static_cast<uint32_t>( m_data->parameters.size() ) ),
		m_errors( &errors )
	{
		AddScope( 0, { can::NO_INDEX, can::NO_INDEX, can::NO_INDEX } );
		CollectScalarCurves();
	}

	std::unique_ptr<CompiledNetwork> Compile()
	{
		CollectSignals();
		const auto& root = m_data->graphs[0];
		std::vector<DebugEdge> outputEdges;
		const auto output = ResolveInput( { 0, 0, root.interfaceOutputs[0] }, 0, &outputEdges );
		VisitDependencies( output.node );
		m_debugOutputLink = AddDebugLink( outputEdges, output.node );
		AddSignalActions();
		const auto firstExpressionSlot = m_parameterCount + static_cast<uint32_t>( m_constants.size() );
		ResolveExpressionSlots( firstExpressionSlot );
		const auto firstStateTimeSlot = firstExpressionSlot + static_cast<uint32_t>( m_floatOps.size() );
		for( uint32_t i = 0; i < m_stateMachines.size(); ++i )
		{
			m_stateMachines[i].stateTimeSlot = firstStateTimeSlot + i;
		}
		m_networkTimeSlot = firstStateTimeSlot + static_cast<uint32_t>( m_stateMachines.size() );
		m_signalArgumentSlot = m_networkTimeSlot + 1;
		ParseExpressions();
		ParseTransitionExpressions();
		ParseActionExpressions();
		if( !m_errors->empty() )
		{
			return nullptr;
		}
		AssignPoseSlots();
		return Build();
	}

private:
	const AnimationNetwork* m_network;
	/** The root network. */
	const can::NetworkData* m_data;
	/** The network skeleton, or nullptr for networks without one. */
	const Skeleton* m_skeleton;
	uint32_t m_boneCount;
	/** Scalar curves animated by the network, sorted (see ScalarCurveId). */
	std::vector<ScalarCurveKey> m_scalarCurveKeys;
	uint32_t m_scalarCurveCount = 0;
	/** Number of parameters of the root network; they occupy the first float slots. */
	uint32_t m_parameterCount;
	std::vector<std::string>* m_errors;

	std::vector<Scope> m_scopes;

	std::vector<float> m_constants;
	std::vector<NodeRef> m_expressionNodes;
	std::vector<std::vector<uint32_t>> m_expressionInputs;
	/** Float slot holding the network time; it follows the state time slots. */
	uint32_t m_networkTimeSlot = 0;
	/** First float slot holding the arguments of a signal; they follow the network time slot. */
	uint32_t m_signalArgumentSlot = 0;
	std::vector<ParameterOverride> m_overrides;
	std::vector<SignalInfo> m_signals;
	/** Index in m_signals of each signal by name. */
	std::map<std::string_view, uint32_t> m_signalIndices;
	std::vector<SignalActionInfo> m_signalActions;
	/** Value expression of each action in m_signalActions and the parameters of the network of the action, bound to
	* their float slots. */
	std::vector<PendingExpression> m_actionExpressions;
	std::vector<std::vector<std::pair<std::string, uint32_t>>> m_actionVariables;
	std::vector<PoseOp> m_poseOps;
	std::vector<uint32_t> m_switchInputs;
	/** Debugging: the edges of the root network that carry poses, in the order they were found, and the index of each
	* edge. */
	std::vector<DebugEdge> m_debugEdges;
	std::map<DebugEdge, uint32_t> m_debugEdgeIndices;
	std::vector<DebugLink> m_debugLinks;
	std::vector<uint32_t> m_debugLinkEdges;
	/** Index in m_debugLinks of the fixed pose inputs of each operation in m_poseOps and of each entry of
	* m_switchInputs. */
	std::vector<std::array<uint32_t, POSE_OP_INPUT_COUNT>> m_debugOpInputLinks;
	std::vector<uint32_t> m_debugSwitchInputLinks;
	uint32_t m_debugOutputLink = can::NO_INDEX;
	/** Edges (indices in m_debugEdges) followed by the pose input that a node without an operation of its own passes
	* through, by scope, graph and node index. */
	std::map<std::tuple<uint32_t, uint32_t, uint32_t>, std::vector<uint32_t>> m_passThroughEdges;
	std::vector<SampleInfo> m_samples;
	/** Index of each sync group by name. */
	std::map<std::string, uint32_t> m_syncGroups;
	std::vector<CurveBinding<Vector3>> m_vectorCurves;
	std::vector<CurveBinding<Vector4>> m_quaternionCurves;
	std::vector<CurveBinding<float>> m_floatCurves;
	std::vector<MarkerSetInfo> m_markerSets;
	std::vector<MarkerInfo> m_markers;
	std::vector<RangeInfo> m_ranges;
	/** Index in m_markerSets of the markers of each animation of a CAM file, by CAM file path and animation name. */
	std::map<std::pair<std::string, std::string>, uint32_t> m_markerSetsByAnimation;
	uint32_t m_rangeStateCount = 0;
	std::vector<RandomSwitchInfo> m_randomSwitches;
	std::vector<float> m_randomThresholds;
	/** Bone weight arrays, GetWeightStride() values each. */
	std::vector<float> m_boneWeights;
	/** Number of arrays in m_boneWeights; they are empty in networks without bones and scalar curves. */
	uint32_t m_boneWeightCount = 0;
	/** Weight of each array in m_boneWeights for scalar curves it doesn't list. */
	std::vector<float> m_curveDefaultWeights;
	std::vector<CcpParser::Program> m_programs;
	std::vector<FloatOp> m_floatOps;
	std::vector<StateMachineInfo> m_stateMachines;
	std::vector<RuntimeNodeInfo> m_runtimeNodes;
	std::vector<BlendSpaceInfo> m_blendSpaces;
	std::vector<BlendSpaceEntryInfo> m_blendSpaceEntries;
	std::vector<float> m_blendSpacePositions;
	std::vector<Blend2DLayout> m_blend2DLayouts;
	std::vector<Transform> m_additiveBases;
	/** Scalar curve values of the base poses in m_additiveBases. */
	std::vector<float> m_additiveBaseCurves;
	/** Number of base poses in m_additiveBases and m_additiveBaseCurves. */
	uint32_t m_additiveBaseCount = 0;
	/** Index in m_additiveBases of the rest pose prepared for each additive space an animation uses. */
	std::map<can::AdditiveSpace, uint32_t> m_restBases;
	/** True once an operation computes additive differences in model space. */
	bool m_modelSpaceAdditive = false;
	std::vector<StateInfo> m_states;
	std::vector<TransitionInfo> m_transitions;
	/** Expression text of each Expression transition and of each Signal transition with a guard in m_transitions, with
	* the index of its state machine. */
	std::vector<std::pair<uint32_t, PendingExpression>> m_transitionExpressions;
	std::vector<uint32_t> m_transitionExpressionTargets;
	/** Variables of the transition expressions of each state machine: the parameters of its network and their float
	* slots. */
	std::vector<std::vector<std::pair<std::string, uint32_t>>> m_transitionVariables;
	uint32_t m_poseSlotCount = 0;

	// Adds the scope of a network and, recursively, the scopes of the networks its NetworkReference nodes play
	uint32_t AddScope( uint32_t network, const NodeRef& reference ) // NOLINT(misc-no-recursion): references form no cycles in networks that compile
	{
		const auto index = static_cast<uint32_t>( m_scopes.size() );
		const auto& data = NetworkAccess::GetData( *m_network, network );
		Scope scope;
		scope.network = network;
		scope.data = &data;
		scope.reference = reference;
		// Parameters of the root network have their own float slots; the others are fed by the inputs of their
		// NetworkReference node, so the parameters that actions set get a copy
		for( const auto& signal : data.signals )
		{
			for( const auto& action : signal.actions )
			{
				if( index != 0 && scope.overrides.find( action.parameterIndex ) == scope.overrides.end() )
				{
					scope.overrides[action.parameterIndex] = static_cast<uint32_t>( m_overrides.size() );
					m_overrides.push_back( { index, action.parameterIndex, can::NO_INDEX } );
				}
			}
		}
		scope.results.resize( data.graphs.size() );
		scope.parents.resize( data.graphs.size(), { can::NO_INDEX, can::NO_INDEX } );
		std::vector<std::pair<uint32_t, uint32_t>> references;
		for( uint32_t g = 0; g < data.graphs.size(); ++g )
		{
			const auto& graph = data.graphs[g];
			scope.results[g].assign( graph.nodes.size(), can::NO_INDEX );
			for( uint32_t n = 0; n < graph.nodes.size(); ++n )
			{
				if( graph.nodes[n].type == can::NodeType::Subgraph )
				{
					scope.parents[GetNodeData<can::SubgraphNode>( graph, graph.nodes[n] ).graphIndex] = { g, n };
				}
				else if( graph.nodes[n].type == can::NodeType::NetworkReference )
				{
					references.emplace_back( g, n );
				}
			}
		}
		m_scopes.push_back( std::move( scope ) );
		// The network has no reference cycles (they are errors), so the recursion ends
		for( const auto& [g, n] : references )
		{
			const auto& graph = data.graphs[g];
			const auto played = NetworkAccess::GetPlayedNetwork( *m_network, network, GetNodeData<can::NetworkReferenceNode>( graph, graph.nodes[n] ) );
			if( played != can::NO_INDEX )
			{
				const auto child = AddScope( played, { index, g, n } );
				m_scopes[index].children[{ g, n }] = child;
			}
		}
		return index;
	}

	// Collects the scalar curves animated by the animations of all nodes of all scopes, whether the nodes contribute to
	// the output or not, so that the set doesn't depend on the parameters or connections of the network
	void CollectScalarCurves()
	{
		// The names point into the animations, which outlive the compiler
		std::set<ScalarCurveId> ids;
		const auto add = [this, &ids]( uint32_t network, uint32_t assetIndex, const Animation* animation ) {
			if( animation == nullptr )
			{
				return;
			}
			ForEachScalarCurve( *animation, FindMarkers( network, assetIndex, *animation ), [&ids]( const ScalarCurveId& id, const AnimationCurve& /*curve*/ ) { ids.insert( id ); } );
		};
		for( const auto& scope : m_scopes )
		{
			for( const auto& graph : scope.data->graphs )
			{
				for( const auto& node : graph.animationSampleNodes )
				{
					add( scope.network, node.assetIndex, NetworkAccess::GetAnimation( *m_network, scope.network, node ) );
				}
				AddEntryScalarCurves( scope.network, graph.blend1DNodes, add );
				AddEntryScalarCurves( scope.network, graph.blend2DNodes, add );
				AddEntryScalarCurves( scope.network, graph.additiveBlend1DNodes, add );
				AddEntryScalarCurves( scope.network, graph.additiveBlend2DNodes, add );
			}
		}
		for( const auto& id : ids )
		{
			m_scalarCurveKeys.push_back( { id.type, std::string( id.name ) } );
		}
		m_scalarCurveCount = static_cast<uint32_t>( m_scalarCurveKeys.size() );
	}

	template <typename Node, typename Add>
	void AddEntryScalarCurves( uint32_t network, const Span<Node>& nodes, const Add& add ) const
	{
		for( const auto& node : nodes )
		{
			for( const auto& entry : node.entries )
			{
				add( network, entry.assetIndex, NetworkAccess::GetAnimation( *m_network, network, entry ) );
			}
		}
	}

	[[nodiscard]] uint32_t FindScalarCurve( const ScalarCurveId& id ) const
	{
		return detail::FindScalarCurve( m_scalarCurveKeys, id );
	}

	[[nodiscard]] uint32_t FindSkeletonBone( std::string_view name ) const
	{
		return m_skeleton ? FindBone( *m_skeleton, name ) : can::NO_INDEX;
	}

	// Number of values in each bone weight array: the weights of the bones followed by the weights of the scalar curves
	[[nodiscard]] size_t GetWeightStride() const
	{
		return static_cast<size_t>( m_boneCount ) + m_scalarCurveCount;
	}

	[[nodiscard]] const can::NetworkData& GetData( const NodeRef& ref ) const
	{
		return *m_scopes[ref.scope].data;
	}

	[[nodiscard]] const can::Graph& GetGraph( const NodeRef& ref ) const
	{
		return GetData( ref ).graphs[ref.graph];
	}

	[[nodiscard]] const can::Node& GetNode( const NodeRef& ref ) const
	{
		return GetGraph( ref ).nodes[ref.node];
	}

	[[nodiscard]] uint32_t& Result( const NodeRef& ref )
	{
		return m_scopes[ref.scope].results[ref.graph][ref.node];
	}

	[[nodiscard]] uint32_t Result( const NodeRef& ref ) const
	{
		return m_scopes[ref.scope].results[ref.graph][ref.node];
	}

	[[nodiscard]] static bool IsConnected( const can::Graph& graph, uint32_t node, uint32_t socket )
	{
		return std::any_of( graph.edges.begin(), graph.edges.end(), [node, socket]( const can::Edge& edge ) { return edge.to.node == node && edge.to.socket == socket; } );
	}

	// Follows edges through SubgraphInput, Subgraph, Output and NetworkReference nodes and the parameters of referenced
	// networks to the node producing the value of an input. If edges isn't nullptr, the edges of the root network
	// followed on the way are appended to it.
	[[nodiscard]] Source ResolveInput( NodeRef node, uint32_t socket, std::vector<DebugEdge>* edges = nullptr ) const // NOLINT(misc-no-recursion): recurses only through ResolveParameter, which continues in the parent scope
	{
		while( true )
		{
			const auto& graph = GetGraph( node );
			const auto* edge = std::find_if( graph.edges.begin(), graph.edges.end(), [&node, socket]( const can::Edge& candidate ) { return candidate.to.node == node.node && candidate.to.socket == socket; } );
			if( edges != nullptr && edge != graph.edges.end() && node.scope == 0 )
			{
				edges->push_back( { node.graph, node.node, socket } );
			}
			if( edge == graph.edges.end() )
			{
				const auto& target = GetNode( node );
				if( GetInputType( GetData( node ), graph, target, socket ) != can::SocketType::Float )
				{
					return {};
				}
				return { Source::Kind::Constant, {}, target.inputConstants[socket] };
			}
			const NodeRef from = { node.scope, node.graph, edge->from.node };
			const auto& fromNode = GetNode( from );
			const auto& scope = m_scopes[node.scope];
			if( fromNode.type == can::NodeType::SubgraphInput )
			{
				// Continue with the matching input of the Subgraph node in the parent graph
				const auto& inputs = graph.interfaceInputs;
				socket = static_cast<uint32_t>( std::find( inputs.begin(), inputs.end(), from.node ) - inputs.begin() );
				const auto& [parentGraph, parentNode] = scope.parents[node.graph];
				node = { node.scope, parentGraph, parentNode };
			}
			else if( fromNode.type == can::NodeType::Subgraph )
			{
				// Continue with the Output node of the subgraph
				const auto subgraphIndex = GetNodeData<can::SubgraphNode>( graph, fromNode ).graphIndex;
				node = { node.scope, subgraphIndex, scope.data->graphs[subgraphIndex].interfaceOutputs[edge->from.socket] };
				socket = 0;
			}
			else if( const auto child = scope.children.find( { from.graph, from.node } ); fromNode.type == can::NodeType::NetworkReference && child != scope.children.end() )
			{
				// Continue with the Output node of the root graph of the played network
				const auto& childData = *m_scopes[child->second].data;
				node = { child->second, 0, childData.graphs[0].interfaceOutputs[0] };
				socket = 0;
			}
			else if( fromNode.type == can::NodeType::Parameter && node.scope != 0 )
			{
				return ResolveParameter( node.scope, GetNodeData<can::ParameterNode>( graph, fromNode ).parameterIndex );
			}
			else
			{
				return { Source::Kind::Node, from, 0.f };
			}
		}
	}

	// Returns the source of a parameter of a referenced network: its copy if signal actions set it, otherwise the
	// source of its input (see ResolveParameterInput)
	[[nodiscard]] Source ResolveParameter( uint32_t scopeIndex, uint32_t parameterIndex ) const // NOLINT(misc-no-recursion): each step continues in the parent scope, which ends at the root
	{
		const auto& overrides = m_scopes[scopeIndex].overrides;
		if( const auto it = overrides.find( parameterIndex ); it != overrides.end() )
		{
			Source source;
			source.kind = Source::Kind::Override;
			source.parameter = true;
			source.override = it->second;
			return source;
		}
		return ResolveParameterInput( scopeIndex, parameterIndex );
	}

	// Returns the source of the input feeding a parameter of a referenced network: the input of the NetworkReference
	// node with the same name if it is connected or overridden, otherwise the default value of the parameter
	[[nodiscard]] Source ResolveParameterInput( uint32_t scopeIndex, uint32_t parameterIndex ) const // NOLINT(misc-no-recursion): each step continues in the parent scope, which ends at the root
	{
		const auto& scope = m_scopes[scopeIndex];
		const auto& parameter = scope.data->parameters[parameterIndex];
		const auto& reference = scope.reference;
		const auto& referenceGraph = GetGraph( reference );
		const auto& referenceNode = GetNode( reference );
		const auto& inputs = GetNodeData<can::NetworkReferenceNode>( referenceGraph, referenceNode ).inputs;
		const auto name = ToStdStringView( parameter.name );
		const auto* input = std::find_if( inputs.begin(), inputs.end(), [name]( const can::ReferenceInput& candidate ) { return ToStdStringView( candidate.name ) == name; } );
		if( input != inputs.end() )
		{
			const auto socket = static_cast<uint32_t>( input - inputs.begin() );
			if( IsConnected( referenceGraph, reference.node, socket ) )
			{
				auto source = ResolveInput( reference, socket );
				source.parameter = source.parameter || source.kind == Source::Kind::Constant;
				return source;
			}
			if( ( input->flags & can::REFERENCE_INPUT_OVERRIDDEN ) != 0 )
			{
				return { Source::Kind::Constant, {}, referenceNode.inputConstants[socket], true };
			}
		}
		return { Source::Kind::Constant, {}, parameter.defaultValue, true };
	}

	// Number of inputs whose sources a node depends on
	[[nodiscard]] uint32_t GetDependencyCount( const NodeRef& ref ) const
	{
		const auto& node = GetNode( ref );
		// The inputs of NetworkReference nodes are read by the parameters of the played network instead
		if( node.type == can::NodeType::NetworkReference )
		{
			return 0;
		}
		return GetInputCount( GetData( ref ), GetGraph( ref ), node );
	}

	// Visits the producers of the output and their dependencies; producers are processed after their dependencies
	void VisitDependencies( const NodeRef& output )
	{
		struct Frame
		{
			NodeRef node;
			uint32_t nextInput = 0;
		};
		std::vector<Frame> stack = { { output, 0 } };
		while( !stack.empty() )
		{
			auto& frame = stack.back();
			if( frame.nextInput < GetDependencyCount( frame.node ) )
			{
				const auto source = ResolveInput( frame.node, frame.nextInput++ );
				if( source.kind == Source::Kind::Node && Result( source.node ) == can::NO_INDEX )
				{
					stack.push_back( { source.node, 0 } );
				}
				continue;
			}
			const auto node = frame.node;
			stack.pop_back();
			if( Result( node ) == can::NO_INDEX )
			{
				Result( node ) = AddProducer( node );
			}
		}
	}

	// Returns the float slot holding a value, compiling the node producing it if needed
	uint32_t GetFloatSlot( const Source& source ) // NOLINT(misc-no-recursion): overrides continue with the source of their input, which isn't an override of the same parameter
	{
		if( source.kind == Source::Kind::Node )
		{
			if( Result( source.node ) == can::NO_INDEX )
			{
				VisitDependencies( source.node );
			}
			return Result( source.node );
		}
		if( source.kind == Source::Kind::Override )
		{
			if( m_overrides[source.override].slot == can::NO_INDEX )
			{
				const auto& entry = m_overrides[source.override];
				const auto inputSlot = GetFloatSlot( ResolveParameterInput( entry.scope, entry.parameter ) );
				// The copy is added after the operations its input depends on, so it is evaluated after them
				const auto index = static_cast<uint32_t>( m_floatOps.size() );
				m_floatOps.push_back( { can::NO_INDEX, index, inputSlot, source.override } );
				m_overrides[source.override].slot = EXPRESSION_SLOT_FLAG | index;
			}
			return m_overrides[source.override].slot;
		}
		m_constants.push_back( source.constant );
		return m_parameterCount + static_cast<uint32_t>( m_constants.size() - 1 );
	}

	// Returns the float slot holding the value of an input
	uint32_t GetFloatSlot( const NodeRef& node, uint32_t socket )
	{
		return GetFloatSlot( ResolveInput( node, socket ) );
	}

	/** A pose input: the operation producing the pose and the index of its debug link in m_debugLinks, or NO_INDEX if
	* it follows no edge of the root network. */
	struct PoseInput
	{
		uint32_t op = can::NO_INDEX;
		uint32_t link = can::NO_INDEX;
	};

	// Returns the operation producing the pose of an input, whose producer is compiled, and records its debug link
	PoseInput GetPoseInput( const NodeRef& node, uint32_t socket )
	{
		std::vector<DebugEdge> edges;
		const auto source = ResolveInput( node, socket, &edges );
		return { Result( source.node ), AddDebugLink( edges, source.node ) };
	}

	// Adds a debug link following the edges to a compiled producer and the edges of the input the producer passes
	// through if it has no operation of its own, and returns its index, or NO_INDEX if there are no edges
	uint32_t AddDebugLink( const std::vector<DebugEdge>& edges, const NodeRef& producer )
	{
		DebugLink link;
		link.firstEdge = static_cast<uint32_t>( m_debugLinkEdges.size() );
		for( const auto& edge : edges )
		{
			const auto [it, added] = m_debugEdgeIndices.emplace( edge, static_cast<uint32_t>( m_debugEdges.size() ) );
			if( added )
			{
				m_debugEdges.push_back( edge );
			}
			m_debugLinkEdges.push_back( it->second );
		}
		if( const auto it = m_passThroughEdges.find( { producer.scope, producer.graph, producer.node } ); it != m_passThroughEdges.end() )
		{
			m_debugLinkEdges.insert( m_debugLinkEdges.end(), it->second.begin(), it->second.end() );
		}
		link.edgeCount = static_cast<uint32_t>( m_debugLinkEdges.size() ) - link.firstEdge;
		if( link.edgeCount == 0 )
		{
			return can::NO_INDEX;
		}
		m_debugLinks.push_back( link );
		return static_cast<uint32_t>( m_debugLinks.size() - 1 );
	}

	// Returns the operation producing the pose that a node without an operation of its own passes through, and
	// remembers the edges it follows for the links to the node
	uint32_t PassThrough( const NodeRef& ref, uint32_t socket )
	{
		const auto input = GetPoseInput( ref, socket );
		if( input.link != can::NO_INDEX )
		{
			const auto& link = m_debugLinks[input.link];
			const auto first = m_debugLinkEdges.begin() + link.firstEdge;
			m_passThroughEdges[{ ref.scope, ref.graph, ref.node }].assign( first, first + link.edgeCount );
		}
		return input.op;
	}

	// Appends an entry to m_switchInputs with its debug link
	void AddSwitchInput( const PoseInput& input )
	{
		m_switchInputs.push_back( input.op );
		m_debugSwitchInputLinks.push_back( input.link );
	}

	[[nodiscard]] uint32_t GetBoneWeights( const NodeRef& node, uint32_t socket ) const
	{
		const auto source = ResolveInput( node, socket );
		return source.kind == Source::Kind::Node ? Result( source.node ) : can::NO_INDEX;
	}

	/** Creates the operation or data of a node whose dependencies are processed and returns its result index: a
	* float slot, a pose operation or a bone weight array, depending on the node type. */
	using Handler = uint32_t ( Compiler::* )( const NodeRef& );

	static Handler GetHandler( can::NodeType type )
	{
		// Every node type needs a case; there is deliberately no default case
		switch( type )
		{
		case can::NodeType::Parameter:
			return &Compiler::AddParameter;
		case can::NodeType::Expression:
			return &Compiler::AddExpression;
		case can::NodeType::NamedBoneWeights:
			return &Compiler::AddNamedBoneWeights;
		case can::NodeType::BoneWeights:
			return &Compiler::AddBoneWeights;
		case can::NodeType::AnimationSample:
			return &Compiler::AddSampleOp;
		case can::NodeType::RestPose:
		case can::NodeType::NetworkReference:
			// NetworkReference nodes whose network is played are followed by ResolveInput; the others play the rest pose
			return &Compiler::AddRestPoseOp;
		case can::NodeType::Blend:
			return &Compiler::AddBlendOp;
		case can::NodeType::AdditiveBlend:
			return &Compiler::AddAdditiveBlendOp;
		case can::NodeType::Switch:
			return &Compiler::AddSwitchOp;
		case can::NodeType::RandomSwitch:
			return &Compiler::AddRandomSwitchOp;
		case can::NodeType::StateMachine:
			return &Compiler::AddStateMachineOp;
		case can::NodeType::Blend1D:
			return &Compiler::AddBlend1DOp<can::Blend1DNode>;
		case can::NodeType::Blend2D:
			return &Compiler::AddBlend2DOp<can::Blend2DNode>;
		case can::NodeType::AdditiveBlend1D:
			return &Compiler::AddBlend1DOp<can::AdditiveBlend1DNode>;
		case can::NodeType::AdditiveBlend2D:
			return &Compiler::AddBlend2DOp<can::AdditiveBlend2DNode>;
		case can::NodeType::RuntimeAnimation:
			return &Compiler::AddRuntimeAnimationOp;
		case can::NodeType::Output:
		case can::NodeType::SubgraphInput:
		case can::NodeType::Subgraph:
			// Interface and Subgraph nodes are followed by ResolveInput and never produce values themselves
			break;
		}
		return nullptr;
	}

	uint32_t AddProducer( const NodeRef& ref )
	{
		const auto handler = GetHandler( GetNode( ref ).type );
		return handler ? ( this->*handler )( ref ) : can::NO_INDEX;
	}

	uint32_t AddParameter( const NodeRef& ref )
	{
		// Parameters of the root network occupy the first float slots; parameter nodes of referenced networks are
		// followed by ResolveInput
		return GetNodeData<can::ParameterNode>( GetGraph( ref ), GetNode( ref ) ).parameterIndex;
	}

	uint32_t AddExpression( const NodeRef& ref )
	{
		const auto& data = GetNodeData<can::ExpressionNode>( GetGraph( ref ), GetNode( ref ) );
		std::vector<uint32_t> inputSlots;
		inputSlots.reserve( data.inputNames.size() );
		for( uint32_t i = 0; i < data.inputNames.size(); ++i )
		{
			inputSlots.push_back( GetFloatSlot( ref, i ) );
		}
		// Expressions are parsed once the final float slot indices are known, see ParseExpressions
		const auto index = static_cast<uint32_t>( m_floatOps.size() );
		const auto program = static_cast<uint32_t>( m_expressionNodes.size() );
		m_expressionNodes.push_back( ref );
		m_expressionInputs.push_back( std::move( inputSlots ) );
		m_floatOps.push_back( { program, index } );
		return EXPRESSION_SLOT_FLAG | index;
	}

	// Parses the expressions with variables bound to the float slots of their inputs
	void ParseExpressions()
	{
		m_programs.resize( m_expressionNodes.size() );
		for( size_t e = 0; e < m_expressionNodes.size(); ++e )
		{
			const auto& data = GetNodeData<can::ExpressionNode>( GetGraph( m_expressionNodes[e] ), GetNode( m_expressionNodes[e] ) );
			std::vector<std::string> names;
			std::vector<CcpParser::Variable> variables;
			names.reserve( data.inputNames.size() );
			variables.reserve( data.inputNames.size() + 1 );
			bool networkTimeHidden = false;
			for( uint32_t i = 0; i < data.inputNames.size(); ++i )
			{
				names.push_back( ToStdString( data.inputNames[i] ) );
				networkTimeHidden = networkTimeHidden || names.back() == NETWORK_TIME_VARIABLE;
				variables.push_back( { names.back().c_str(), 0, static_cast<CcpParser::OffsetType>( m_expressionInputs[e][i] * sizeof( float ) ) } );
			}
			// An input with the same name hides the built-in variable
			if( !networkTimeHidden )
			{
				variables.push_back( { NETWORK_TIME_VARIABLE, 0, static_cast<CcpParser::OffsetType>( m_networkTimeSlot * sizeof( float ) ) } );
			}
			std::array<CcpParser::VariableView, 1> variableViews;
			variableViews[0] = variables;
			CcpParser::Externals externals;
			externals.variables.data = variableViews.data();
			externals.variables.count = variableViews.size();

			const auto text = ToStdString( data.expression );
			const auto result = CcpParser::Parse( text.c_str(), externals, m_programs[e] );
			if( !result )
			{
				m_errors->push_back( "Invalid expression '" + text + "': " + CcpParser::ToString( result, text.c_str() ) );
			}
		}
	}

	// Adds a bone weight array with the bone weights set to boneWeight and the scalar curve weights set to
	// curveWeight, and returns its index
	uint32_t AddWeightArray( float boneWeight, float curveWeight )
	{
		const auto offset = m_boneWeights.size();
		m_boneWeights.resize( offset + m_boneCount, boneWeight );
		m_boneWeights.resize( offset + GetWeightStride(), curveWeight );
		m_curveDefaultWeights.push_back( curveWeight );
		return m_boneWeightCount++;
	}

	[[nodiscard]] float& WeightArrayValue( uint32_t array, size_t value )
	{
		return m_boneWeights[array * GetWeightStride() + value];
	}

	uint32_t AddNamedBoneWeights( const NodeRef& ref )
	{
		const auto& data = GetNodeData<can::NamedBoneWeightsNode>( GetGraph( ref ), GetNode( ref ) );
		const auto* mask = m_skeleton ? FindBoneMask( *m_skeleton, ToStdStringView( data.maskName ) ) : nullptr;
		// A missing mask weights all bones fully, like an unconnected weights input; the scalar curves always have the
		// weight of the node
		const auto index = AddWeightArray( mask == nullptr ? 1.f : 0.f, data.curveWeight );
		if( mask != nullptr )
		{
			for( const auto& weight : mask->weights )
			{
				if( weight.index < m_boneCount )
				{
					WeightArrayValue( index, weight.index ) = weight.weight;
				}
			}
		}
		return index;
	}

	uint32_t AddBoneWeights( const NodeRef& ref )
	{
		const auto& data = GetNodeData<can::BoneWeightsNode>( GetGraph( ref ), GetNode( ref ) );
		const auto index = AddWeightArray( data.defaultWeight, data.curveDefaultWeight );
		for( const auto& weight : data.weights )
		{
			const auto bone = FindSkeletonBone( ToStdStringView( weight.bone ) );
			// Weights of bones that are not in the skeleton are ignored
			if( bone != can::NO_INDEX )
			{
				WeightArrayValue( index, bone ) = weight.weight;
			}
		}
		for( const auto& weight : data.curveWeights )
		{
			// A weight applies to the scalar curves of every type with its name; weights of scalar curves that the
			// network doesn't animate are ignored
			for( const auto type : { AnimationChannelTargetType::MorphTarget, AnimationChannelTargetType::Other } )
			{
				const auto curve = FindScalarCurve( { type, ToStdStringView( weight.bone ) } );
				if( curve != can::NO_INDEX )
				{
					WeightArrayValue( index, m_boneCount + curve ) = weight.weight;
				}
			}
		}
		return index;
	}

	uint32_t PushPoseOp( const PoseOp& op, const std::array<uint32_t, POSE_OP_INPUT_COUNT>& links = { can::NO_INDEX, can::NO_INDEX, can::NO_INDEX } )
	{
		m_poseOps.push_back( op );
		m_debugOpInputLinks.push_back( links );
		return static_cast<uint32_t>( m_poseOps.size() - 1 );
	}

	uint32_t AddSampleOp( const NodeRef& ref )
	{
		const auto& data = GetNodeData<can::AnimationSampleNode>( GetGraph( ref ), GetNode( ref ) );
		if( GetAnimation( ref.scope, data ) == nullptr )
		{
			// Animations that are not set, failed to load or are missing play the rest pose
			return AddRestPoseOp( ref );
		}
		PoseOp op;
		op.type = PoseOpType::Sample;
		op.data = AddSample( ref );
		const auto opIndex = PushPoseOp( op );
		m_samples[op.data].poseOp = opIndex;
		return opIndex;
	}

	// Adds a Blend1D or AdditiveBlend1D node: its animations are sorted by position
	template <typename Node>
	uint32_t AddBlend1DOp( const NodeRef& ref )
	{
		const auto& data = GetNodeData<Node>( GetGraph( ref ), GetNode( ref ) );
		if( data.entries.empty() )
		{
			return AddEmptyBlendSpaceOp( ref );
		}
		BlendSpaceInfo info;
		info.dimensions = 1;
		info.xSlot = GetFloatSlot( ref, BLEND_1D_X_INPUT );
		info.loopSlot = GetFloatSlot( ref, BLEND_1D_LOOP_INPUT );
		info.speedSlot = GetFloatSlot( ref, BLEND_1D_SPEED_INPUT );
		info.minX = data.minX;
		info.maxX = data.maxX;
		info.smoothingX = data.smoothing;
		info.smoothingTimeX = data.smoothingTime;
		info.synchronized = ( data.flags & can::BLEND_1D_SYNCHRONIZED ) != 0;
		info.extrapolateSpeed = ( data.flags & can::BLEND_1D_EXTRAPOLATE_SPEED ) != 0;

		// Files written by the builder are sorted already; positions are unique in networks without errors
		std::vector<uint32_t> order( data.entries.size() );
		std::iota( order.begin(), order.end(), 0u );
		std::stable_sort( order.begin(), order.end(), [&data]( uint32_t a, uint32_t b ) { return data.entries[a].x < data.entries[b].x; } );
		const auto space = GetAdditiveSpace( data );
		std::vector<const Animation*> animations;
		std::vector<uint32_t> bases;
		std::vector<MarkerSource> markers;
		for( const auto e : order )
		{
			const auto& entry = data.entries[e];
			animations.push_back( NetworkAccess::GetAnimation( *m_network, m_scopes[ref.scope].network, entry ) );
			bases.push_back( AddBase( ref.scope, entry, animations.back(), space ) );
			markers.push_back( animations.back() ? GetMarkerSource( ref.scope, entry.assetIndex, *animations.back() ) : MarkerSource{} );
			m_blendSpacePositions.push_back( entry.x );
		}
		return AddBlendSpaceOp( ref, info, animations, bases, markers, space );
	}

	// Adds a Blend2D or AdditiveBlend2D node: its animations keep their order, and their scaled positions are
	// triangulated
	template <typename Node>
	uint32_t AddBlend2DOp( const NodeRef& ref )
	{
		const auto& data = GetNodeData<Node>( GetGraph( ref ), GetNode( ref ) );
		if( data.entries.empty() )
		{
			return AddEmptyBlendSpaceOp( ref );
		}
		BlendSpaceInfo info;
		info.dimensions = 2;
		info.xSlot = GetFloatSlot( ref, BLEND_2D_X_INPUT );
		info.ySlot = GetFloatSlot( ref, BLEND_2D_Y_INPUT );
		info.loopSlot = GetFloatSlot( ref, BLEND_2D_LOOP_INPUT );
		info.speedSlot = GetFloatSlot( ref, BLEND_2D_SPEED_INPUT );
		info.minX = data.minX;
		info.maxX = data.maxX;
		info.minY = data.minY;
		info.maxY = data.maxY;
		info.smoothingX = data.smoothingX;
		info.smoothingY = data.smoothingY;
		info.smoothingTimeX = data.smoothingTimeX;
		info.smoothingTimeY = data.smoothingTimeY;
		info.synchronized = ( data.flags & can::BLEND_2D_SYNCHRONIZED ) != 0;
		info.extrapolateSpeed = ( data.flags & can::BLEND_2D_EXTRAPOLATE_SPEED ) != 0;

		const auto space = GetAdditiveSpace( data );
		std::vector<const Animation*> animations;
		std::vector<uint32_t> bases;
		std::vector<MarkerSource> markers;
		std::vector<Blend2DPoint> points;
		for( const auto& entry : data.entries )
		{
			animations.push_back( NetworkAccess::GetAnimation( *m_network, m_scopes[ref.scope].network, entry ) );
			bases.push_back( AddBase( ref.scope, entry, animations.back(), space ) );
			markers.push_back( animations.back() ? GetMarkerSource( ref.scope, entry.assetIndex, *animations.back() ) : MarkerSource{} );
			points.push_back( ScaleBlend2DPoint( entry.x, entry.y, data.minX, data.maxX, data.minY, data.maxY ) );
			m_blendSpacePositions.push_back( 0.f );
		}
		info.layout = static_cast<uint32_t>( m_blend2DLayouts.size() );
		m_blend2DLayouts.push_back( BuildBlend2DLayout( std::move( points ) ) );
		return AddBlendSpaceOp( ref, info, animations, bases, markers, space );
	}

	// Index of the pose input of an AdditiveBlend1D or AdditiveBlend2D node; the alpha and weights inputs follow it
	[[nodiscard]] uint32_t GetAdditivePoseInput( const NodeRef& ref ) const
	{
		return GetBlendSpaceDimensions( GetNode( ref ).type ) == 1 ? ADDITIVE_BLEND_1D_POSE_INPUT : ADDITIVE_BLEND_2D_POSE_INPUT;
	}

	// A blend space without animations plays the rest pose; an additive one adds nothing to its pose input
	uint32_t AddEmptyBlendSpaceOp( const NodeRef& ref )
	{
		if( IsAdditiveBlendSpace( GetNode( ref ).type ) )
		{
			return PassThrough( ref, GetAdditivePoseInput( ref ) );
		}
		return AddRestPoseOp( ref );
	}

	// The additive space of a blend space node; Blend1D and Blend2D nodes are not additive
	template <typename Node>
	static can::AdditiveSpace GetAdditiveSpace( const Node& data )
	{
		if constexpr( std::is_same_v<Node, can::AdditiveBlend1DNode> || std::is_same_v<Node, can::AdditiveBlend2DNode> )
		{
			return data.additiveSpace;
		}
		else
		{
			return can::AdditiveSpace::Local;
		}
	}

	// The animations of Blend1D and Blend2D nodes have no base pose
	static uint32_t AddBase( uint32_t /*scope*/, const can::Blend1DEntry& /*entry*/, const Animation* /*animation*/, can::AdditiveSpace /*space*/ )
	{
		return can::NO_INDEX;
	}

	static uint32_t AddBase( uint32_t /*scope*/, const can::Blend2DEntry& /*entry*/, const Animation* /*animation*/, can::AdditiveSpace /*space*/ )
	{
		return can::NO_INDEX;
	}

	// Adds the base pose of an animation of an additive blend space, prepared for the additive space of the node (see
	// AddBasePose), and its scalar curve values, and returns its index in m_additiveBases. Missing animations add
	// nothing and have no base pose.
	template <typename Entry>
	uint32_t AddBase( uint32_t scope, const Entry& entry, const Animation* animation, can::AdditiveSpace space )
	{
		if( animation == nullptr )
		{
			return can::NO_INDEX;
		}
		if( entry.basePose == can::AdditiveBasePose::RestPose )
		{
			const auto found = m_restBases.find( space );
			if( found != m_restBases.end() )
			{
				return found->second;
			}
			// The scalar curves are 0 in the rest pose
			const auto restBase = AddBasePose( m_skeleton ? m_skeleton->restTransforms.data() : nullptr, std::vector<float>( m_scalarCurveCount, 0.f ), space );
			m_restBases.emplace( space, restBase );
			return restBase;
		}
		const float time = std::clamp( entry.baseTime, 0.f, animation->duration );
		SkeletonPose pose;
		if( m_skeleton )
		{
			RestPose( pose, *m_skeleton );
			SampleAnimation( pose, *animation, animation->curves, time );
		}
		std::vector<float> weights( m_scalarCurveCount, 0.f );
		ForEachScalarCurve( *animation, FindMarkers( m_scopes[scope].network, entry.assetIndex, *animation ), [this, &weights, time]( const ScalarCurveId& id, const AnimationCurve& curve ) { weights[FindScalarCurve( id )] = SampleScalarCurve( curve, time ); } );
		return AddBasePose( pose.boneTransforms.data(), weights, space );
	}

	// Adds a base pose and its scalar curve values and returns its index in m_additiveBases. The pose is stored
	// inverted for the local space, and prepared with MakeModelAdditiveBases for the model space modes. Networks
	// without a skeleton have no bones to store.
	uint32_t AddBasePose( const Transform* pose, const std::vector<float>& weights, can::AdditiveSpace space )
	{
		if( space == can::AdditiveSpace::Local || m_skeleton == nullptr )
		{
			for( uint32_t b = 0; b < m_boneCount; ++b )
			{
				m_additiveBases.push_back( cmf::Inverse( pose[b] ) );
			}
		}
		else
		{
			std::vector<Transform> models( m_boneCount );
			const auto first = m_additiveBases.size();
			m_additiveBases.resize( first + m_boneCount );
			detail::MakeModelAdditiveBases( m_additiveBases.data() + first, models.data(), pose, m_skeleton->parents.data(), m_boneCount, space == can::AdditiveSpace::ModelTransform );
		}
		m_additiveBaseCurves.insert( m_additiveBaseCurves.end(), weights.begin(), weights.end() );
		return m_additiveBaseCount++;
	}

	// Adds a Sample operation for each animation of a blend space, followed by the BlendSpace operation blending them.
	// Missing animations play the rest pose. bases holds the base pose of each animation of an additive blend space (see
	// AddBase), markers the CAM file each animation is played with and space the additive space of the node.
	uint32_t AddBlendSpaceOp( const NodeRef& ref, BlendSpaceInfo info, const std::vector<const Animation*>& animations, const std::vector<uint32_t>& bases, const std::vector<MarkerSource>& markers, can::AdditiveSpace space )
	{
		info.additive = IsAdditiveBlendSpace( GetNode( ref ).type );
		// Nodes of referenced networks can't be identified by the graph and node index of the root network
		info.graph = ref.scope == 0 ? ref.graph : can::NO_INDEX;
		info.node = ref.scope == 0 ? ref.node : can::NO_INDEX;
		const auto index = static_cast<uint32_t>( m_blendSpaces.size() );
		info.firstEntry = static_cast<uint32_t>( m_blendSpaceEntries.size() );
		info.entryCount = static_cast<uint32_t>( animations.size() );
		std::vector<uint32_t> inputs;
		for( size_t i = 0; i < animations.size(); ++i )
		{
			const auto* animation = animations[i];
			BlendSpaceEntryInfo entryInfo;
			entryInfo.base = bases[i];
			if( animation == nullptr )
			{
				inputs.push_back( AddRestPoseOp( ref ) );
			}
			else
			{
				SampleInfo sample;
				sample.loopSlot = info.loopSlot;
				sample.speedSlot = info.speedSlot;
				// The time slot is never read, because the sample uses its playhead
				sample.timeSlot = info.speedSlot;
				sample.blendSpace = index;
				entryInfo.sample = AddSample( *animation, sample, markers[i] );
				entryInfo.duration = animation->duration;
				PoseOp op;
				op.type = PoseOpType::Sample;
				op.data = entryInfo.sample;
				inputs.push_back( PushPoseOp( op ) );
				m_samples[op.data].poseOp = inputs.back();
			}
			m_blendSpaceEntries.push_back( entryInfo );
		}
		m_blendSpaces.push_back( info );

		PoseOp op;
		op.type = PoseOpType::BlendSpace;
		op.data = index;
		op.firstInput = static_cast<uint32_t>( m_switchInputs.size() );
		op.inputCount = static_cast<uint32_t>( inputs.size() );
		for( const auto input : inputs )
		{
			// The animations of the node follow no edges
			AddSwitchInput( { input, can::NO_INDEX } );
		}
		std::array<uint32_t, POSE_OP_INPUT_COUNT> links = { can::NO_INDEX, can::NO_INDEX, can::NO_INDEX };
		if( info.additive )
		{
			const auto poseInput = GetAdditivePoseInput( ref );
			const auto input = GetPoseInput( ref, poseInput );
			op.inputs[0] = input.op;
			links[0] = input.link;
			op.floatSlot = GetFloatSlot( ref, poseInput + 1 );
			op.boneWeights = GetBoneWeights( ref, poseInput + 2 );
			SetAdditiveSpace( op, space );
		}
		return PushPoseOp( op, links );
	}

	// RuntimeAnimation nodes of the root network get an operation that plays the animations of the node over its pose
	// input; the ones of referenced networks can't be played and pass their pose input through
	uint32_t AddRuntimeAnimationOp( const NodeRef& ref )
	{
		if( ref.scope != 0 )
		{
			return PassThrough( ref, RUNTIME_ANIMATION_POSE_INPUT );
		}
		const auto input = GetPoseInput( ref, RUNTIME_ANIMATION_POSE_INPUT );
		PoseOp op;
		op.type = PoseOpType::RuntimeAnimation;
		op.inputs[0] = input.op;
		op.data = static_cast<uint32_t>( m_runtimeNodes.size() );
		const auto opIndex = PushPoseOp( op, { input.link, can::NO_INDEX, can::NO_INDEX } );
		RuntimeNodeInfo info;
		info.name = ToStdStringView( GetNodeData<can::RuntimeAnimationNode>( GetGraph( ref ), GetNode( ref ) ).name );
		info.graph = ref.graph;
		info.node = ref.node;
		info.poseOp = opIndex;
		m_runtimeNodes.push_back( info );
		return opIndex;
	}

	uint32_t AddRestPoseOp( const NodeRef& /*ref*/ )
	{
		PoseOp op;
		op.type = PoseOpType::RestPose;
		op.outputSlot = REST_POSE_SLOT;
		return PushPoseOp( op );
	}

	uint32_t AddBlendOp( const NodeRef& ref )
	{
		PoseOp op;
		op.type = PoseOpType::Blend;
		const auto a = GetPoseInput( ref, BLEND_POSE_A_INPUT );
		const auto b = GetPoseInput( ref, BLEND_POSE_B_INPUT );
		op.inputs[0] = a.op;
		op.inputs[1] = b.op;
		op.floatSlot = GetFloatSlot( ref, BLEND_ALPHA_INPUT );
		op.boneWeights = GetBoneWeights( ref, BLEND_WEIGHTS_INPUT );
		return PushPoseOp( op, { a.link, b.link, can::NO_INDEX } );
	}

	uint32_t AddAdditiveBlendOp( const NodeRef& ref )
	{
		PoseOp op;
		op.type = PoseOpType::AdditiveBlend;
		const auto pose = GetPoseInput( ref, ADDITIVE_POSE_INPUT );
		const auto base = GetPoseInput( ref, ADDITIVE_BASE_INPUT );
		const auto additive = GetPoseInput( ref, ADDITIVE_ADDITIVE_INPUT );
		op.inputs = { pose.op, base.op, additive.op };
		op.floatSlot = GetFloatSlot( ref, ADDITIVE_ALPHA_INPUT );
		op.boneWeights = GetBoneWeights( ref, ADDITIVE_WEIGHTS_INPUT );
		SetAdditiveSpace( op, GetNodeData<can::AdditiveBlendNode>( GetGraph( ref ), GetNode( ref ) ).additiveSpace );
		return PushPoseOp( op, { pose.link, base.link, additive.link } );
	}

	// Sets the additive space of an AdditiveBlend or additive BlendSpace operation. Networks without bones always
	// blend in local space: model space only changes bones.
	void SetAdditiveSpace( PoseOp& op, can::AdditiveSpace space )
	{
		op.additiveSpace = m_boneCount == 0 ? can::AdditiveSpace::Local : space;
		m_modelSpaceAdditive = m_modelSpaceAdditive || op.additiveSpace != can::AdditiveSpace::Local;
	}

	uint32_t AddSwitchOp( const NodeRef& ref )
	{
		PoseOp op;
		op.type = PoseOpType::Switch;
		op.floatSlot = GetFloatSlot( ref, SWITCH_SELECTOR_INPUT );
		AddSwitchInputs( ref, op );
		return PushPoseOp( op );
	}

	uint32_t AddRandomSwitchOp( const NodeRef& ref )
	{
		PoseOp op;
		op.type = PoseOpType::RandomSwitch;
		op.data = AddRandomSwitch( GetNodeData<can::RandomSwitchNode>( GetGraph( ref ), GetNode( ref ) ) );
		AddSwitchInputs( ref, op );
		return PushPoseOp( op );
	}

	void AddSwitchInputs( const NodeRef& ref, PoseOp& op )
	{
		const auto shape = GetShape( GetGraph( ref ), GetNode( ref ) );
		op.firstInput = static_cast<uint32_t>( m_switchInputs.size() );
		op.inputCount = shape.poseInputCount;
		const auto firstSocket = GetFirstSwitchPoseInput( shape.type );
		for( uint32_t i = 0; i < shape.poseInputCount; ++i )
		{
			AddSwitchInput( GetPoseInput( ref, firstSocket + i ) );
		}
	}

	uint32_t AddRandomSwitch( const can::RandomSwitchNode& data )
	{
		RandomSwitchInfo info;
		info.firstThreshold = static_cast<uint32_t>( m_randomThresholds.size() );
		info.inputCount = data.poseInputCount;
		info.rerollOnActivate = ( data.flags & can::RANDOM_SWITCH_REROLL_ON_ACTIVATE ) != 0;
		const float total = data.weights.empty() ? static_cast<float>( data.poseInputCount ) : std::accumulate( data.weights.begin(), data.weights.end(), 0.f );
		float sum = 0.f;
		for( uint32_t i = 0; i < data.poseInputCount; ++i )
		{
			sum += data.weights.empty() ? 1.f : data.weights[i];
			m_randomThresholds.push_back( sum / total );
		}
		m_randomSwitches.push_back( info );
		return static_cast<uint32_t>( m_randomSwitches.size() - 1 );
	}

	// Compiles the graphs of all states before the state machine operation, so that they are evaluated first
	uint32_t AddStateMachineOp( const NodeRef& ref )
	{
		const auto& graph = GetGraph( ref );
		const auto& data = GetNodeData<can::StateMachineNode>( graph, GetNode( ref ) );
		// State graphs may contain state machines, which add their own states, so the states of this machine are
		// added once all state graphs are compiled
		std::vector<StateInfo> states;
		std::vector<PoseInput> stateInputs;
		for( const auto& state : data.states )
		{
			uint32_t link = can::NO_INDEX;
			states.push_back( CompileState( ref.scope, state.graphIndex, link ) );
			stateInputs.push_back( { states.back().poseOp, link } );
		}
		auto variables = GetTransitionVariables( ref.scope, data );

		const auto machineIndex = static_cast<uint32_t>( m_stateMachines.size() );
		StateMachineInfo machine;
		// State machines of referenced networks can't be identified by the graph and node index of the root network
		machine.graph = ref.scope == 0 ? ref.graph : can::NO_INDEX;
		machine.node = ref.scope == 0 ? ref.node : can::NO_INDEX;
		machine.firstState = static_cast<uint32_t>( m_states.size() );
		machine.stateCount = static_cast<uint32_t>( data.states.size() );
		machine.startState = data.startState;
		machine.resumeOnActivate = ( data.flags & can::STATE_MACHINE_RESUME_ON_ACTIVATE ) != 0;
		m_stateMachines.push_back( machine );
		m_transitionVariables.push_back( std::move( variables ) );
		m_states.insert( m_states.end(), states.begin(), states.end() );
		// Transitions are grouped by their source state
		for( uint32_t s = 0; s < data.states.size(); ++s )
		{
			auto& state = m_states[machine.firstState + s];
			state.firstTransition = static_cast<uint32_t>( m_transitions.size() );
			for( uint32_t t = 0; t < data.transitions.size(); ++t )
			{
				const auto& transition = data.transitions[t];
				if( transition.fromState != s )
				{
					continue;
				}
				TransitionInfo info;
				info.fileIndex = t;
				info.target = transition.toState;
				info.condition = transition.condition;
				info.duration = transition.duration;
				info.timeout = transition.timeout;
				if( transition.condition == can::TransitionCondition::Expression )
				{
					m_transitionExpressions.emplace_back( machineIndex, PendingExpression{ ToStdString( transition.expression ), {} } );
					m_transitionExpressionTargets.push_back( static_cast<uint32_t>( m_transitions.size() ) );
				}
				else if( transition.condition == can::TransitionCondition::Signal )
				{
					const auto& signal = m_scopes[ref.scope].data->signals[transition.signalIndex];
					info.signal = m_scopes[ref.scope].signals[transition.signalIndex];
					if( !transition.expression.empty() )
					{
						m_transitionExpressions.emplace_back( machineIndex, PendingExpression{ ToStdString( transition.expression ), GetSignalArgumentNames( signal ) } );
						m_transitionExpressionTargets.push_back( static_cast<uint32_t>( m_transitions.size() ) );
					}
				}
				m_transitions.push_back( info );
			}
			state.transitionCount = static_cast<uint32_t>( m_transitions.size() ) - state.firstTransition;
		}

		PoseOp op;
		op.type = PoseOpType::StateMachine;
		op.data = machineIndex;
		op.firstInput = static_cast<uint32_t>( m_switchInputs.size() );
		op.inputCount = static_cast<uint32_t>( stateInputs.size() );
		for( const auto& input : stateInputs )
		{
			AddSwitchInput( input );
		}
		const auto opIndex = PushPoseOp( op );
		m_stateMachines[machineIndex].poseOp = opIndex;
		return opIndex;
	}

	// Returns the variables of the transition expressions of a state machine: the parameters of the network of the
	// scope, bound to their float slots
	std::vector<std::pair<std::string, uint32_t>> GetTransitionVariables( uint32_t scope, const can::StateMachineNode& data )
	{
		const bool hasExpressions = std::any_of( data.transitions.begin(), data.transitions.end(), []( const can::StateMachineTransition& transition ) { return transition.condition == can::TransitionCondition::Expression || ( transition.condition == can::TransitionCondition::Signal && !transition.expression.empty() ); } );
		if( !hasExpressions )
		{
			return {};
		}
		return GetParameterVariables( scope );
	}

	// Returns the parameters of the network of a scope, bound to their float slots
	std::vector<std::pair<std::string, uint32_t>> GetParameterVariables( uint32_t scope )
	{
		std::vector<std::pair<std::string, uint32_t>> variables;
		const auto& parameters = m_scopes[scope].data->parameters;
		for( uint32_t i = 0; i < parameters.size(); ++i )
		{
			const auto slot = scope == 0 ? i : GetFloatSlot( ResolveParameter( scope, i ) );
			variables.emplace_back( ToStdString( parameters[i].name ), slot );
		}
		return variables;
	}

	// Merges the signals of all scopes by name: the signals of the root network first, then the signals of the
	// referenced networks with names not seen before, in scope order
	void CollectSignals()
	{
		for( auto& scope : m_scopes )
		{
			for( const auto& signal : scope.data->signals )
			{
				const auto name = ToStdStringView( signal.name );
				auto [it, added] = m_signalIndices.emplace( name, static_cast<uint32_t>( m_signals.size() ) );
				if( added )
				{
					SignalInfo info;
					info.name = name;
					info.argumentCount = static_cast<uint32_t>( signal.argumentNames.size() );
					for( uint32_t a = 0; a < info.argumentCount; ++a )
					{
						info.argumentNames[a] = ToStdStringView( signal.argumentNames[a] ); // NOLINT(cppcoreguidelines-pro-bounds-constant-array-index): validated networks have at most MAX_SIGNAL_ARGUMENTS arguments
					}
					m_signals.push_back( info );
				}
				scope.signals.push_back( it->second );
			}
		}
	}

	// Adds the actions of the signals of all scopes, grouped by signal
	void AddSignalActions()
	{
		for( uint32_t s = 0; s < m_signals.size(); ++s )
		{
			m_signals[s].firstAction = static_cast<uint32_t>( m_signalActions.size() );
			for( uint32_t scopeIndex = 0; scopeIndex < m_scopes.size(); ++scopeIndex )
			{
				const auto& scope = m_scopes[scopeIndex];
				const auto local = std::find( scope.signals.begin(), scope.signals.end(), s );
				if( local == scope.signals.end() )
				{
					continue;
				}
				const auto& signal = scope.data->signals[static_cast<size_t>( local - scope.signals.begin() )];
				if( signal.actions.empty() )
				{
					continue;
				}
				auto variables = GetParameterVariables( scopeIndex );
				for( const auto& action : signal.actions )
				{
					const auto& parameter = scope.data->parameters[action.parameterIndex];
					SignalActionInfo info;
					info.minValue = parameter.minValue;
					info.maxValue = parameter.maxValue;
					if( scopeIndex == 0 )
					{
						info.parameter = action.parameterIndex;
						info.slot = action.parameterIndex;
					}
					else
					{
						const auto source = ResolveParameter( scopeIndex, action.parameterIndex );
						info.override = source.override;
						info.slot = GetFloatSlot( source );
					}
					m_signalActions.push_back( info );
					m_actionExpressions.push_back( { ToStdString( action.expression ), GetSignalArgumentNames( signal ) } );
					m_actionVariables.push_back( variables );
				}
			}
			m_signals[s].actionCount = static_cast<uint32_t>( m_signalActions.size() ) - m_signals[s].firstAction;
		}
	}

	// Returns the variables of an expression of a signal action or transition: the arguments of the signal bound to
	// the argument slots, the parameters no argument hides and the built-in variables none of them hides. The names
	// point into the arguments and parameters.
	[[nodiscard]] std::vector<CcpParser::Variable> MakeVariables( const PendingExpression& expression, const std::vector<std::pair<std::string, uint32_t>>& parameters, uint32_t stateTimeSlot ) const
	{
		const auto offset = []( uint32_t slot ) { return static_cast<CcpParser::OffsetType>( slot * sizeof( float ) ); };
		std::vector<CcpParser::Variable> variables;
		std::set<std::string_view> names;
		for( uint32_t a = 0; a < expression.arguments.size(); ++a )
		{
			names.insert( expression.arguments[a] );
			variables.push_back( { expression.arguments[a].c_str(), 0, offset( m_signalArgumentSlot + a ) } );
		}
		for( const auto& [name, slot] : parameters )
		{
			if( names.insert( name ).second )
			{
				variables.push_back( { name.c_str(), 0, offset( slot ) } );
			}
		}
		if( stateTimeSlot != can::NO_INDEX && names.insert( STATE_TIME_VARIABLE ).second )
		{
			variables.push_back( { STATE_TIME_VARIABLE, 0, offset( stateTimeSlot ) } );
		}
		if( names.insert( NETWORK_TIME_VARIABLE ).second )
		{
			variables.push_back( { NETWORK_TIME_VARIABLE, 0, offset( m_networkTimeSlot ) } );
		}
		return variables;
	}

	// Parses an expression with the given variables into a new program and returns its index
	uint32_t ParseProgram( const std::string& text, const std::vector<CcpParser::Variable>& variables, const char* kind )
	{
		std::array<CcpParser::VariableView, 1> variableViews;
		variableViews[0] = variables;
		CcpParser::Externals externals;
		externals.variables.data = variableViews.data();
		externals.variables.count = variableViews.size();

		const auto index = static_cast<uint32_t>( m_programs.size() );
		m_programs.emplace_back();
		const auto result = CcpParser::Parse( text.c_str(), externals, m_programs.back() );
		if( !result )
		{
			m_errors->push_back( std::string( "Invalid " ) + kind + " '" + text + "': " + CcpParser::ToString( result, text.c_str() ) );
		}
		return index;
	}

	// Parses the value expressions of the signal actions
	void ParseActionExpressions()
	{
		for( size_t a = 0; a < m_signalActions.size(); ++a )
		{
			const auto variables = MakeVariables( m_actionExpressions[a], m_actionVariables[a], can::NO_INDEX );
			m_signalActions[a].program = ParseProgram( m_actionExpressions[a].text, variables, "signal action expression" );
		}
	}

	// Compiles the graph of a state; link receives the debug link of the pose of the state
	StateInfo CompileState( uint32_t scope, uint32_t graphIndex, uint32_t& link )
	{
		const auto& stateGraph = m_scopes[scope].data->graphs[graphIndex];
		StateInfo state;
		state.firstSample = static_cast<uint32_t>( m_samples.size() );
		state.firstBlendSpace = static_cast<uint32_t>( m_blendSpaces.size() );
		std::vector<DebugEdge> edges;
		const auto output = ResolveInput( { scope, graphIndex, stateGraph.interfaceOutputs[0] }, 0, &edges );
		if( Result( output.node ) == can::NO_INDEX )
		{
			VisitDependencies( output.node );
		}
		state.poseOp = Result( output.node );
		link = AddDebugLink( edges, output.node );
		state.sampleCount = static_cast<uint32_t>( m_samples.size() ) - state.firstSample;
		state.blendSpaceCount = static_cast<uint32_t>( m_blendSpaces.size() ) - state.firstBlendSpace;

		// The state finishes with its animation if its output comes directly from a non-looping sample that uses its
		// playhead, or from a non-looping Blend1D or Blend2D node
		const auto& op = m_poseOps[state.poseOp];
		const auto outputType = GetNode( output.node ).type;
		if( outputType == can::NodeType::AnimationSample && op.type == PoseOpType::Sample )
		{
			const auto loop = ResolveInput( output.node, SAMPLE_LOOP_INPUT );
			if( loop.kind == Source::Kind::Constant && loop.constant == 0.f && !m_samples[op.data].timeConnected )
			{
				state.finishSample = op.data;
			}
		}
		else if( ( outputType == can::NodeType::Blend1D || outputType == can::NodeType::Blend2D ) && op.type == PoseOpType::BlendSpace )
		{
			const auto loop = ResolveInput( output.node, outputType == can::NodeType::Blend1D ? BLEND_1D_LOOP_INPUT : BLEND_2D_LOOP_INPUT );
			if( loop.kind == Source::Kind::Constant && loop.constant == 0.f )
			{
				state.finishBlendSpace = op.data;
			}
		}
		return state;
	}

	// Parses the transition conditions and guards with variables bound to the parameter slots, the state time slot and
	// the argument slots
	void ParseTransitionExpressions()
	{
		for( size_t e = 0; e < m_transitionExpressions.size(); ++e )
		{
			const auto& [machineIndex, expression] = m_transitionExpressions[e];
			const auto variables = MakeVariables( expression, m_transitionVariables[machineIndex], m_stateMachines[machineIndex].stateTimeSlot );
			m_transitions[m_transitionExpressionTargets[e]].program = ParseProgram( expression.text, variables, "transition expression" );
		}
	}

	uint32_t AddSample( const NodeRef& ref )
	{
		const auto& data = GetNodeData<can::AnimationSampleNode>( GetGraph( ref ), GetNode( ref ) );
		const auto& animation = *GetAnimation( ref.scope, data );

		SampleInfo sample;
		const auto time = ResolveInput( ref, SAMPLE_TIME_INPUT );
		sample.timeConnected = time.kind == Source::Kind::Node || time.parameter;
		sample.timeSlot = GetFloatSlot( ref, SAMPLE_TIME_INPUT );
		sample.loopSlot = GetFloatSlot( ref, SAMPLE_LOOP_INPUT );
		sample.speedSlot = GetFloatSlot( ref, SAMPLE_SPEED_INPUT );
		sample.syncRole = data.syncRole;
		// Samples without a duration have no phase to share
		if( !data.syncGroup.empty() && animation.duration > 0.f )
		{
			sample.syncGroup = m_syncGroups.emplace( ToStdString( data.syncGroup ), static_cast<uint32_t>( m_syncGroups.size() ) ).first->second;
		}
		if( ref.scope == 0 )
		{
			sample.graph = ref.graph;
			sample.node = ref.node;
		}
		return AddSample( animation, sample, GetMarkerSource( ref.scope, data.assetIndex, animation ) );
	}

	// Returns the markers of an animation played from an asset. They are found by the name of the animation, not the
	// name the node gives, which is empty for the first animation of the file.
	[[nodiscard]] MarkerSource GetMarkerSource( uint32_t scope, uint32_t assetIndex, const Animation& animation ) const
	{
		const auto network = m_scopes[scope].network;
		const auto* markers = FindMarkers( network, assetIndex, animation );
		return markers ? MarkerSource{ markers, NetworkAccess::GetAssetPath( *m_network, network, assetIndex ) } : MarkerSource{};
	}

	// Returns the markers and curves of an animation played from an asset of a network, or nullptr if the asset isn't
	// a CAM file or has none for the animation
	[[nodiscard]] const cam::AnimationMarkers* FindMarkers( uint32_t network, uint32_t assetIndex, const Animation& animation ) const
	{
		const auto* file = NetworkAccess::GetMarkers( *m_network, network, assetIndex );
		return file ? cam::FindAnimationMarkers( *file, ToStdStringView( animation.name ) ) : nullptr;
	}

	// Returns the index of the marker set of an animation of a CAM file, adding it on first use. Times are clamped to
	// the duration of the animation, which is the same for all samples playing it.
	uint32_t GetMarkerSet( const MarkerSource& source, float duration )
	{
		auto key = std::make_pair( std::string( source.path ), ToStdString( source.markers->animationName ) );
		const auto existing = m_markerSetsByAnimation.find( key );
		if( existing != m_markerSetsByAnimation.end() )
		{
			return existing->second;
		}
		MarkerSetInfo set;
		set.markers = source.markers;
		set.firstMarker = static_cast<uint32_t>( m_markers.size() );
		set.firstRange = static_cast<uint32_t>( m_ranges.size() );
		AppendMarkerInfos( *source.markers, duration, m_markers, m_ranges );
		set.markerCount = static_cast<uint32_t>( m_markers.size() ) - set.firstMarker;
		set.rangeCount = static_cast<uint32_t>( m_ranges.size() ) - set.firstRange;
		const auto index = static_cast<uint32_t>( m_markerSets.size() );
		m_markerSets.push_back( set );
		m_markerSetsByAnimation.emplace( std::move( key ), index );
		return index;
	}

	// Binds the curves of an animation to the skeleton bones and scalar curves and adds the sample; the slots and sync
	// settings of the sample are set by the caller
	uint32_t AddSample( const Animation& animation, SampleInfo sample, const MarkerSource& markers )
	{
		sample.duration = animation.duration;
		if( markers.markers != nullptr )
		{
			sample.markerSet = GetMarkerSet( markers, animation.duration );
			sample.firstRangeState = m_rangeStateCount;
			m_rangeStateCount += m_markerSets[sample.markerSet].rangeCount;
		}
		sample.firstVectorCurve = static_cast<uint32_t>( m_vectorCurves.size() );
		sample.firstQuaternionCurve = static_cast<uint32_t>( m_quaternionCurves.size() );
		sample.firstFloatCurve = static_cast<uint32_t>( m_floatCurves.size() );
		BindAnimationCurves( animation, markers.markers, m_skeleton, m_scalarCurveKeys, m_vectorCurves, m_quaternionCurves, m_floatCurves );
		sample.vectorCurveCount = static_cast<uint32_t>( m_vectorCurves.size() ) - sample.firstVectorCurve;
		sample.quaternionCurveCount = static_cast<uint32_t>( m_quaternionCurves.size() ) - sample.firstQuaternionCurve;
		sample.floatCurveCount = static_cast<uint32_t>( m_floatCurves.size() ) - sample.firstFloatCurve;
		m_samples.push_back( sample );
		return static_cast<uint32_t>( m_samples.size() - 1 );
	}

	[[nodiscard]] const Animation* GetAnimation( uint32_t scope, const can::AnimationSampleNode& data ) const
	{
		return NetworkAccess::GetAnimation( *m_network, m_scopes[scope].network, data );
	}


	template <typename Visitor>
	void ForEachPoseInput( const PoseOp& op, const Visitor& visitor ) const
	{
		for( const auto input : op.inputs )
		{
			if( input != can::NO_INDEX )
			{
				visitor( input );
			}
		}
		for( uint32_t i = 0; i < op.inputCount; ++i )
		{
			visitor( m_switchInputs[op.firstInput + i] );
		}
	}

	// Assigns pose slots so that slots are reused once the poses they hold are no longer needed
	void AssignPoseSlots()
	{
		const auto opCount = static_cast<uint32_t>( m_poseOps.size() );
		// Index of the last operation reading the output of each operation; the output pose is read after all of them
		std::vector<uint32_t> lastUse( opCount, 0 );
		lastUse.back() = opCount;
		for( uint32_t i = 0; i < opCount; ++i )
		{
			ForEachPoseInput( m_poseOps[i], [&lastUse, i]( uint32_t input ) { lastUse[input] = std::max( lastUse[input], i ); } );
		}
		// An operation passing an input through extends the lifetime of that input to its own
		for( uint32_t i = opCount; i-- > 0; )
		{
			if( GetPoseOpTraits( m_poseOps[i].type ).mayPassThrough )
			{
				ForEachPoseInput( m_poseOps[i], [&lastUse, i]( uint32_t input ) { lastUse[input] = std::max( lastUse[input], lastUse[i] ); } );
			}
		}

		std::vector<uint32_t> freeSlots;
		std::vector<std::pair<uint32_t, uint32_t>> usedSlots; // (last use, slot)
		for( uint32_t i = 0; i < opCount; ++i )
		{
			auto& op = m_poseOps[i];
			for( auto it = usedSlots.begin(); it != usedSlots.end(); )
			{
				if( it->first < i )
				{
					freeSlots.push_back( it->second );
					it = usedSlots.erase( it );
				}
				else
				{
					++it;
				}
			}
			if( !GetPoseOpTraits( op.type ).ownsSlot )
			{
				continue;
			}
			if( freeSlots.empty() )
			{
				freeSlots.push_back( m_poseSlotCount++ );
			}
			op.outputSlot = freeSlots.back();
			freeSlots.pop_back();
			usedSlots.emplace_back( lastUse[i], op.outputSlot );
		}
	}

	std::unique_ptr<CompiledNetwork> Build()
	{
		auto result = std::make_unique<CompiledNetwork>();
		auto& compiled = *result;
		compiled.skeleton = m_skeleton;
		compiled.boneCount = m_boneCount;
		compiled.scalarCurveCount = m_scalarCurveCount;
		compiled.scalarCurveKeys = std::move( m_scalarCurveKeys );
		compiled.parameters = m_data->parameters.data();
		compiled.parameterCount = m_parameterCount;
		compiled.constantCount = static_cast<uint32_t>( m_constants.size() );
		compiled.floatSlotCount = m_signalArgumentSlot + can::MAX_SIGNAL_ARGUMENTS;
		compiled.networkTimeSlot = m_networkTimeSlot;
		compiled.signalArgumentSlot = m_signalArgumentSlot;
		compiled.overrideCount = static_cast<uint32_t>( m_overrides.size() );
		compiled.signals = std::move( m_signals );
		compiled.signalActions = std::move( m_signalActions );
		for( const auto& program : m_programs )
		{
			compiled.arenaSize = std::max( compiled.arenaSize, program.GetTempArenaSize() );
		}
		compiled.programs = std::move( m_programs );

		BlockLayout layout;
		const auto constants = layout.Add<float>( m_constants.size() );
		const auto floatOps = layout.Add<FloatOp>( m_floatOps.size() );
		const auto poseOps = layout.Add<PoseOp>( m_poseOps.size() );
		const auto switchInputs = layout.Add<uint32_t>( m_switchInputs.size() );
		const auto samples = layout.Add<SampleInfo>( m_samples.size() );
		const auto vectorCurves = layout.Add<CurveBinding<Vector3>>( m_vectorCurves.size() );
		const auto quaternionCurves = layout.Add<CurveBinding<Vector4>>( m_quaternionCurves.size() );
		const auto floatCurves = layout.Add<CurveBinding<float>>( m_floatCurves.size() );
		const auto markerSets = layout.Add<MarkerSetInfo>( m_markerSets.size() );
		const auto markers = layout.Add<MarkerInfo>( m_markers.size() );
		const auto ranges = layout.Add<RangeInfo>( m_ranges.size() );
		const auto randomSwitches = layout.Add<RandomSwitchInfo>( m_randomSwitches.size() );
		const auto randomThresholds = layout.Add<float>( m_randomThresholds.size() );
		const auto boneWeights = layout.Add<float>( m_boneWeights.size() );
		const auto stateMachines = layout.Add<StateMachineInfo>( m_stateMachines.size() );
		const auto states = layout.Add<StateInfo>( m_states.size() );
		const auto transitions = layout.Add<TransitionInfo>( m_transitions.size() );
		const auto runtimeNodes = layout.Add<RuntimeNodeInfo>( m_runtimeNodes.size() );
		const auto blendSpaces = layout.Add<BlendSpaceInfo>( m_blendSpaces.size() );
		const auto blendSpaceEntries = layout.Add<BlendSpaceEntryInfo>( m_blendSpaceEntries.size() );
		const auto blendSpacePositions = layout.Add<float>( m_blendSpacePositions.size() );
		const auto additiveBases = layout.Add<Transform>( m_additiveBases.size() );
		const auto additiveBaseCurves = layout.Add<float>( m_additiveBaseCurves.size() );
		compiled.block.reset( new std::byte[layout.GetSize()] ); // NOLINT(cppcoreguidelines-owning-memory): raw memory block owned by the unique_ptr

		compiled.constants = Copy( compiled, constants, m_constants );
		compiled.floatOps = Copy( compiled, floatOps, m_floatOps );
		compiled.floatOpCount = static_cast<uint32_t>( m_floatOps.size() );
		compiled.poseOps = Copy( compiled, poseOps, m_poseOps );
		compiled.poseOpCount = static_cast<uint32_t>( m_poseOps.size() );
		compiled.switchInputs = Copy( compiled, switchInputs, m_switchInputs );
		compiled.poseSlotCount = m_poseSlotCount;
		compiled.samples = Copy( compiled, samples, m_samples );
		compiled.sampleCount = static_cast<uint32_t>( m_samples.size() );
		compiled.syncGroupCount = static_cast<uint32_t>( m_syncGroups.size() );
		compiled.vectorCurves = Copy( compiled, vectorCurves, m_vectorCurves );
		compiled.vectorCurveCount = static_cast<uint32_t>( m_vectorCurves.size() );
		compiled.quaternionCurves = Copy( compiled, quaternionCurves, m_quaternionCurves );
		compiled.quaternionCurveCount = static_cast<uint32_t>( m_quaternionCurves.size() );
		compiled.floatCurves = Copy( compiled, floatCurves, m_floatCurves );
		compiled.floatCurveCount = static_cast<uint32_t>( m_floatCurves.size() );
		compiled.markerSets = Copy( compiled, markerSets, m_markerSets );
		compiled.markerSetCount = static_cast<uint32_t>( m_markerSets.size() );
		compiled.markers = Copy( compiled, markers, m_markers );
		compiled.markerCount = static_cast<uint32_t>( m_markers.size() );
		compiled.ranges = Copy( compiled, ranges, m_ranges );
		compiled.rangeCount = static_cast<uint32_t>( m_ranges.size() );
		compiled.rangeStateCount = m_rangeStateCount;
		compiled.randomSwitches = Copy( compiled, randomSwitches, m_randomSwitches );
		compiled.randomSwitchCount = static_cast<uint32_t>( m_randomSwitches.size() );
		compiled.randomThresholds = Copy( compiled, randomThresholds, m_randomThresholds );
		compiled.boneWeights = Copy( compiled, boneWeights, m_boneWeights );
		compiled.curveDefaultWeights = std::move( m_curveDefaultWeights );
		compiled.stateMachines = Copy( compiled, stateMachines, m_stateMachines );
		compiled.stateMachineCount = static_cast<uint32_t>( m_stateMachines.size() );
		compiled.states = Copy( compiled, states, m_states );
		compiled.transitions = Copy( compiled, transitions, m_transitions );
		compiled.runtimeNodes = Copy( compiled, runtimeNodes, m_runtimeNodes );
		compiled.runtimeNodeCount = static_cast<uint32_t>( m_runtimeNodes.size() );
		compiled.blendSpaces = Copy( compiled, blendSpaces, m_blendSpaces );
		compiled.blendSpaceCount = static_cast<uint32_t>( m_blendSpaces.size() );
		compiled.blendSpaceEntries = Copy( compiled, blendSpaceEntries, m_blendSpaceEntries );
		compiled.blendSpacePositions = Copy( compiled, blendSpacePositions, m_blendSpacePositions );
		compiled.blend2DLayouts = std::move( m_blend2DLayouts );
		compiled.additiveBases = Copy( compiled, additiveBases, m_additiveBases );
		compiled.additiveBaseCurves = Copy( compiled, additiveBaseCurves, m_additiveBaseCurves );
		compiled.modelSpaceAdditive = m_modelSpaceAdditive;
		compiled.instanceLayout = ComputeInstanceLayout( compiled );
		BuildDebugData( compiled );
		return result;
	}

	// Moves the debug links to the compiled network with the edges sorted
	void BuildDebugData( CompiledNetwork& compiled )
	{
		std::vector<uint32_t> order( m_debugEdges.size() );
		std::iota( order.begin(), order.end(), 0u );
		std::sort( order.begin(), order.end(), [this]( uint32_t a, uint32_t b ) { return m_debugEdges[a] < m_debugEdges[b]; } );
		std::vector<uint32_t> sortedIndices( order.size() );
		compiled.debugEdges.reserve( order.size() );
		for( uint32_t i = 0; i < order.size(); ++i )
		{
			sortedIndices[order[i]] = i;
			compiled.debugEdges.push_back( m_debugEdges[order[i]] );
		}
		for( auto& edge : m_debugLinkEdges )
		{
			edge = sortedIndices[edge];
		}
		compiled.debugLinks = std::move( m_debugLinks );
		compiled.debugLinkEdges = std::move( m_debugLinkEdges );
		compiled.debugOpInputLinks.reserve( m_debugOpInputLinks.size() * POSE_OP_INPUT_COUNT );
		for( const auto& links : m_debugOpInputLinks )
		{
			compiled.debugOpInputLinks.insert( compiled.debugOpInputLinks.end(), links.begin(), links.end() );
		}
		compiled.debugSwitchInputLinks = std::move( m_debugSwitchInputLinks );
		compiled.debugOutputLink = m_debugOutputLink;
	}

	template <typename T>
	static const T* Copy( CompiledNetwork& compiled, size_t offset, const std::vector<T>& source )
	{
		static_assert( std::is_trivially_destructible_v<T>, "Block arrays are never destroyed" );
		auto* target = reinterpret_cast<T*>( compiled.block.get() + offset ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): the layout reserved properly aligned space for the array
		for( size_t i = 0; i < source.size(); ++i )
		{
			new( target + i ) T( source[i] );
		}
		return target;
	}

	// Replaces the expression slot placeholders with final float slot indices
	void ResolveExpressionSlots( uint32_t firstExpressionSlot )
	{
		const auto resolve = [firstExpressionSlot]( uint32_t& slot ) {
			if( slot != can::NO_INDEX && ( slot & EXPRESSION_SLOT_FLAG ) != 0 )
			{
				slot = firstExpressionSlot + ( slot & ~EXPRESSION_SLOT_FLAG );
			}
		};
		for( auto& op : m_floatOps )
		{
			op.outputSlot += firstExpressionSlot;
			resolve( op.source );
		}
		for( auto& action : m_signalActions )
		{
			resolve( action.slot );
		}
		for( auto& variables : m_actionVariables )
		{
			for( auto& variable : variables )
			{
				resolve( variable.second );
			}
		}
		for( auto& op : m_poseOps )
		{
			resolve( op.floatSlot );
		}
		for( auto& sample : m_samples )
		{
			resolve( sample.timeSlot );
			resolve( sample.loopSlot );
			resolve( sample.speedSlot );
		}
		for( auto& blend : m_blendSpaces )
		{
			resolve( blend.xSlot );
			resolve( blend.ySlot );
			resolve( blend.loopSlot );
			resolve( blend.speedSlot );
		}
		for( auto& inputs : m_expressionInputs )
		{
			std::for_each( inputs.begin(), inputs.end(), resolve );
		}
		for( auto& variables : m_transitionVariables )
		{
			for( auto& variable : variables )
			{
				resolve( variable.second );
			}
		}
	}

	static constexpr uint32_t EXPRESSION_SLOT_FLAG = 0x80000000;
};

}

bool IsScalarCurveChannel( const Animation& animation, const AnimationChannel& channel )
{
	const bool scalarType = channel.targetType == AnimationChannelTargetType::MorphTarget || channel.targetType == AnimationChannelTargetType::Other;
	return scalarType && !channel.target.empty() && channel.curveIndex < animation.curves.size() && animation.curves[channel.curveIndex].valueDimension == 1;
}

uint32_t FindScalarCurve( const std::vector<ScalarCurveKey>& scalarCurveKeys, const ScalarCurveId& id )
{
	const auto it = std::lower_bound( scalarCurveKeys.begin(), scalarCurveKeys.end(), id, []( const ScalarCurveKey& a, const ScalarCurveId& b ) { return a.Id() < b; } );
	return it != scalarCurveKeys.end() && it->Id() == id ? static_cast<uint32_t>( it - scalarCurveKeys.begin() ) : can::NO_INDEX;
}

ScalarCurveId GetScalarCurveId( const AnimationChannel& channel )
{
	return { channel.targetType, ToStdStringView( channel.target ) };
}

void BindAnimationCurves( const Animation& animation, const cam::AnimationMarkers* markers, const Skeleton* skeleton, const std::vector<ScalarCurveKey>& scalarCurveKeys, std::vector<CurveBinding<Vector3>>& vectorCurves, std::vector<CurveBinding<Vector4>>& quaternionCurves, std::vector<CurveBinding<float>>& floatCurves, std::vector<UnboundFloatCurve>* unboundFloatCurves )
{
	ForEachScalarCurve( animation, markers, [&]( const ScalarCurveId& id, const AnimationCurve& curve ) {
		const auto index = FindScalarCurve( scalarCurveKeys, id );
		const CurveBinding<float> binding{ GetKnotStream( curve ), GetValueStream<float>( curve ), curve.interpolation, false, index == can::NO_INDEX ? 0u : index };
		if( index != can::NO_INDEX )
		{
			floatCurves.push_back( binding );
		}
		else if( unboundFloatCurves != nullptr )
		{
			unboundFloatCurves->push_back( { id, binding } );
		}
	} );
	for( const auto& channel : animation.channels )
	{
		if( IsScalarCurveChannel( animation, channel ) )
		{
			continue;
		}
		const auto bone = skeleton ? FindBone( *skeleton, ToStdStringView( channel.target ) ) : can::NO_INDEX;
		if( !IsBoneTarget( channel.targetType ) || bone == can::NO_INDEX || channel.curveIndex >= animation.curves.size() )
		{
			// Channels of bones that are not in the skeleton are ignored
			continue;
		}
		const auto& curve = animation.curves[channel.curveIndex];
		if( channel.targetType == AnimationChannelTargetType::BoneRotation )
		{
			quaternionCurves.push_back( { GetKnotStream( curve ), GetValueStream<Vector4>( curve ), curve.interpolation, false, bone } );
		}
		else
		{
			const bool scale = channel.targetType == AnimationChannelTargetType::BoneScale;
			vectorCurves.push_back( { GetKnotStream( curve ), GetValueStream<Vector3>( curve ), curve.interpolation, scale, bone } );
		}
	}
}

void AppendMarkerInfos( const cam::AnimationMarkers& file, float duration, std::vector<MarkerInfo>& markers, std::vector<RangeInfo>& ranges )
{
	const auto clamp = [duration]( float time ) { return std::clamp( time, 0.f, std::max( duration, 0.f ) ); };
	const auto firstMarker = markers.size();
	for( const auto& track : file.tracks )
	{
		for( const auto& marker : track.markers )
		{
			markers.push_back( { clamp( marker.time ), &marker } );
		}
		for( const auto& range : track.ranges )
		{
			ranges.push_back( { clamp( range.beginTime ), clamp( range.endTime ), &range } );
		}
	}
	// Tracks are sorted on their own; merged, markers at the same time stay in track order
	std::stable_sort( markers.begin() + static_cast<std::ptrdiff_t>( firstMarker ), markers.end(), []( const MarkerInfo& a, const MarkerInfo& b ) { return a.time < b.time; } );
}

namespace
{

// Reports an expression that doesn't parse with the given variable names. Variables are bound to dummy offsets; only
// the syntax and the variable names are checked.
void CheckExpression( const std::string& text, const std::vector<std::string>& names, const std::string& prefix, std::vector<std::string>& errors )
{
	std::vector<CcpParser::Variable> variables;
	variables.reserve( names.size() );
	for( const auto& name : names )
	{
		variables.push_back( { name.c_str(), 0, 0 } );
	}
	std::array<CcpParser::VariableView, 1> variableViews;
	variableViews[0] = variables;
	CcpParser::Externals externals;
	externals.variables.data = variableViews.data();
	externals.variables.count = variableViews.size();
	CcpParser::Program program;
	const auto result = CcpParser::Parse( text.c_str(), externals, program );
	if( !result )
	{
		errors.push_back( prefix + "invalid expression '" + text + "': " + CcpParser::ToString( result, text.c_str() ) );
	}
}

// Reports the transition guards and action values of signals that don't parse
void CollectSignalExpressionErrors( const can::NetworkData& data, const std::vector<std::string>& parameterNames, const std::string& prefix, std::vector<std::string>& errors )
{
	for( const auto& graph : data.graphs )
	{
		for( const auto& stateMachine : graph.stateMachineNodes )
		{
			for( const auto& transition : stateMachine.transitions )
			{
				if( transition.condition == can::TransitionCondition::Signal && !transition.expression.empty() )
				{
					CheckExpression( ToStdString( transition.expression ), GetExpressionVariableNames( GetSignalArgumentNames( data.signals[transition.signalIndex] ), parameterNames, true ), prefix, errors );
				}
			}
		}
	}
	for( const auto& signal : data.signals )
	{
		const auto names = GetExpressionVariableNames( GetSignalArgumentNames( signal ), parameterNames, false );
		for( const auto& action : signal.actions )
		{
			CheckExpression( ToStdString( action.expression ), names, prefix, errors );
		}
	}
}

}

void CollectExpressionErrors( const can::NetworkData& data, const std::string& prefix, std::vector<std::string>& errors )
{
	const auto check = [&errors, &prefix]( const std::string& text, const std::vector<std::string>& names ) { CheckExpression( text, names, prefix, errors ); };
	std::vector<std::string> parameterNames;
	for( const auto& parameter : data.parameters )
	{
		parameterNames.push_back( ToStdString( parameter.name ) );
	}
	const auto rawParameterNames = parameterNames;
	AddBuiltInVariable( parameterNames, STATE_TIME_VARIABLE );
	AddBuiltInVariable( parameterNames, NETWORK_TIME_VARIABLE );
	for( const auto& graph : data.graphs )
	{
		for( const auto& expression : graph.expressionNodes )
		{
			std::vector<std::string> names;
			for( const auto& name : expression.inputNames )
			{
				names.push_back( ToStdString( name ) );
			}
			AddBuiltInVariable( names, NETWORK_TIME_VARIABLE );
			if( !expression.expression.empty() )
			{
				check( ToStdString( expression.expression ), names );
			}
		}
		for( const auto& stateMachine : graph.stateMachineNodes )
		{
			for( const auto& transition : stateMachine.transitions )
			{
				if( transition.condition == can::TransitionCondition::Expression && !transition.expression.empty() )
				{
					check( ToStdString( transition.expression ), parameterNames );
				}
			}
		}
	}
	CollectSignalExpressionErrors( data, rawParameterNames, prefix, errors );
}

InstanceLayout ComputeInstanceLayout( const CompiledNetwork& compiled )
{
	BlockLayout layout;
	InstanceLayout result;
	result.parameters = layout.Add<float>( compiled.parameterCount );
	result.floatSlots = layout.Add<float>( compiled.floatSlotCount );
	result.playheads = layout.Add<Playhead>( compiled.sampleCount );
	result.vectorCaches = layout.Add<CurveEvaluationCache<Vector3>>( compiled.vectorCurveCount );
	result.quaternionCaches = layout.Add<CurveEvaluationCache<Vector4>>( compiled.quaternionCurveCount );
	result.floatCurveCaches = layout.Add<CurveEvaluationCache<float>>( compiled.floatCurveCount );
	result.randomStates = layout.Add<RandomSwitchState>( compiled.randomSwitchCount );
	result.stateMachineStates = layout.Add<StateMachineState>( compiled.stateMachineCount );
	result.stateMachineLayers = layout.Add<StateMachineLayer>( static_cast<size_t>( compiled.stateMachineCount ) * MAX_STATE_MACHINE_LAYERS );
	result.blendSpaceStates = layout.Add<BlendSpaceState>( compiled.blendSpaceCount );
	result.opOutputs = layout.Add<uint32_t>( compiled.poseOpCount );
	result.opFlags = layout.Add<uint8_t>( compiled.poseOpCount );
	result.opSelections = layout.Add<uint32_t>( compiled.poseOpCount );
	result.opWeights = layout.Add<float>( compiled.poseOpCount );
	result.syncGroups = layout.Add<SyncGroupState>( compiled.syncGroupCount );
	result.poseSlots = layout.Add<Transform>( static_cast<size_t>( compiled.poseSlotCount ) * compiled.boneCount );
	// Networks without markers don't track events
	result.sampleEventStates = layout.Add<SampleEventState>( compiled.markerSetCount > 0 ? compiled.sampleCount : 0 );
	result.rangeStates = layout.Add<uint8_t>( compiled.rangeStateCount );
	result.rangeCounts = layout.Add<uint32_t>( compiled.rangeCount );
	result.overrides = layout.Add<uint8_t>( compiled.overrideCount );
	result.arena = layout.Add<std::byte>( compiled.arenaSize );
	result.size = layout.GetSize();
	return result;
}

std::unique_ptr<CompiledNetwork> CompileNetwork( const AnimationNetwork& network, std::vector<std::string>& errors )
{
	Compiler compiler( network, errors );
	return compiler.Compile();
}

}
