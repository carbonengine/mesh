// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"

#include "cmf/animationnetworkdebugview.h"
#include "cmf/animationnetworkinstance.h"
#include "networktestutils.h"

#include <string>
#include <utility>

namespace networktest
{
namespace
{

constexpr float EPSILON = 0.0001f;
constexpr float QUARTER = 0.25f;
constexpr float HALF = 0.5f;
constexpr float THREE_QUARTERS = 0.75f;

using View = cmf::AnimationNetworkDebugView;

void ExpectOk( const cmf::ValidationResult& result )
{
	EXPECT_TRUE( result ) << result.error;
}

cmf::AnimationTransition Transition( uint32_t from, uint32_t to, std::string expression, float duration = 0.f )
{
	cmf::AnimationTransition transition;
	transition.fromState = from;
	transition.toState = to;
	transition.condition = cmf::AnimationTransitionCondition::Expression;
	transition.expression = std::move( expression );
	transition.duration = duration;
	return transition;
}

/** Builds a network with the builder, loads it and inspects an instance with a debug view. */
struct DebugViewFixture : public ::testing::Test
{
	TestAsset asset;
	FakeLoader loader;
	cmf::AnimationNetworkBuilder builder{ loader };
	cmf::AnimationGraphBuilder& graph = builder.GetRootGraph();
	cmf::AnimationNodeId output;
	cmf::AnimationNetwork network{ loader };

	DebugViewFixture()
	{
		loader.AddAsset( ASSET_PATH, &asset.data );
		output = SetUpNetwork( builder );
	}

	uint32_t AddParameter( const char* name, float defaultValue = 0.f )
	{
		cmf::AnimationParameter parameter;
		parameter.name = name;
		parameter.defaultValue = defaultValue;
		parameter.minValue = -1000.f; // NOLINT(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers): wide test range
		parameter.maxValue = 1000.f; // NOLINT(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers): wide test range
		return builder.AddParameter( parameter );
	}

	static cmf::AnimationNodeId AddSample( cmf::AnimationGraphBuilder& owner, const char* animation )
	{
		const auto node = owner.AddNode( cmf::AnimationNodeType::AnimationSample );
		ExpectOk( owner.SetAnimation( node, ASSET_PATH, animation ) );
		return node;
	}

	cmf::AnimationNodeId AddParameterNode( uint32_t parameter )
	{
		const auto node = graph.AddNode( cmf::AnimationNodeType::Parameter );
		ExpectOk( graph.SetParameter( node, parameter ) );
		return node;
	}

	void Connect( cmf::AnimationNodeId from, cmf::AnimationNodeId to, uint32_t socket )
	{
		ExpectOk( graph.Connect( { from, 0 }, { to, socket } ) );
	}

	void LoadNetwork( cmf::AnimationNodeId result )
	{
		Connect( result, output, 0 );
		const auto errors = builder.GetErrors();
		EXPECT_TRUE( errors.empty() ) << ( errors.empty() ? "" : errors[0] );
		ExpectOk( network.Load( SaveNetwork( builder ) ) );
		EXPECT_TRUE( network.IsReady() );
	}

	/** Returns the graph and node index of a node in the saved network. */
	[[nodiscard]] std::pair<uint32_t, uint32_t> Locate( const cmf::AnimationGraphBuilder& owner, cmf::AnimationNodeId node ) const
	{
		const auto layout = builder.GetSaveLayout();
		for( uint32_t g = 0; g < layout.size(); ++g )
		{
			for( uint32_t n = 0; layout[g].graph == &owner && n < layout[g].nodes.size(); ++n )
			{
				if( layout[g].nodes[n] == node )
				{
					return { g, n };
				}
			}
		}
		ADD_FAILURE() << "node not saved";
		return { cmf::can::NO_INDEX, cmf::can::NO_INDEX };
	}

	/** Returns the weight of the edge into an input of a node. */
	[[nodiscard]] View::InputWeight GetWeight( const View& view, const cmf::AnimationGraphBuilder& owner, cmf::AnimationNodeId node, uint32_t socket ) const
	{
		const auto [g, n] = Locate( owner, node );
		return view.GetInputWeight( g, n, socket );
	}

	[[nodiscard]] View::InputWeight GetWeight( const View& view, cmf::AnimationNodeId node, uint32_t socket ) const
	{
		return GetWeight( view, graph, node, socket );
	}

	[[nodiscard]] View::StateMachineState GetMachine( const View& view, const cmf::AnimationGraphBuilder& owner, cmf::AnimationNodeId node ) const
	{
		const auto [g, n] = Locate( owner, node );
		View::StateMachineState state;
		EXPECT_TRUE( view.GetStateMachineState( g, n, state ) );
		return state;
	}

	/** Adds a state whose graph plays an animation and returns the Output node of the state graph. */
	static cmf::AnimationNodeId AddSampleState( cmf::AnimationGraphBuilder& owner, cmf::AnimationNodeId machine, const char* name, const char* animation )
	{
		const auto state = owner.AddState( machine, name );
		auto& stateGraph = *owner.GetStateGraph( machine, state );
		const auto stateOutput = stateGraph.AddNode( cmf::AnimationNodeType::Output );
		ExpectOk( stateGraph.Connect( { AddSample( stateGraph, animation ), 0 }, { stateOutput, 0 } ) );
		return stateOutput;
	}
};

void ExpectWeight( const View::InputWeight& actual, float weight, bool evaluated, const char* note = "" )
{
	EXPECT_NEAR( actual.weight, weight, EPSILON ) << note;
	EXPECT_EQ( actual.evaluated, evaluated ) << note;
}

}

TEST_F( DebugViewFixture, EdgeWeightsAreRecordedFromTheNextUpdate )
{
	const auto blend = graph.AddNode( cmf::AnimationNodeType::Blend );
	Connect( AddSample( graph, MOVE_ANIMATION ), blend, 0 );
	Connect( AddSample( graph, LIFT_ANIMATION ), blend, 1 );
	ExpectOk( graph.SetInputConstant( { blend, 2 }, QUARTER ) );
	LoadNetwork( blend );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 0.f );
	const auto view = instance.GetDebugView();
	EXPECT_FALSE( view.HasData() ) << "the update before the view was created isn't recorded";
	ExpectWeight( GetWeight( view, output, 0 ), 0.f, false );

	instance.Update( 0.f );
	EXPECT_TRUE( view.HasData() );
	ExpectWeight( GetWeight( view, output, 0 ), 1.f, true );
	ExpectWeight( GetWeight( view, blend, 0 ), THREE_QUARTERS, true );
	ExpectWeight( GetWeight( view, blend, 1 ), QUARTER, true );
	ExpectWeight( GetWeight( view, blend, 2 ), 0.f, false, "unconnected inputs have no edge" );
}

TEST_F( DebugViewFixture, BlendInputsFollowAlpha )
{
	const auto alpha = AddParameter( "alpha" );
	const auto blend = graph.AddNode( cmf::AnimationNodeType::Blend );
	const auto alphaNode = AddParameterNode( alpha );
	Connect( AddSample( graph, MOVE_ANIMATION ), blend, 0 );
	Connect( AddSample( graph, LIFT_ANIMATION ), blend, 1 );
	Connect( alphaNode, blend, 2 );
	LoadNetwork( blend );

	cmf::AnimationNetworkInstance instance( network );
	const auto view = instance.GetDebugView();
	instance.Update( 0.f );
	ExpectWeight( GetWeight( view, blend, 0 ), 1.f, true );
	ExpectWeight( GetWeight( view, blend, 1 ), 0.f, false, "input B isn't evaluated at alpha 0" );
	ExpectWeight( GetWeight( view, blend, 2 ), 0.f, false, "edges carrying floats have no weight" );

	instance.SetParameter( alpha, 1.f );
	instance.Update( 0.f );
	ExpectWeight( GetWeight( view, blend, 0 ), 0.f, false );
	ExpectWeight( GetWeight( view, blend, 1 ), 1.f, true );
}

TEST_F( DebugViewFixture, InputsNeededWithoutWeightAreEvaluated )
{
	const auto blend = graph.AddNode( cmf::AnimationNodeType::Blend );
	const auto mask = graph.AddNode( cmf::AnimationNodeType::NamedBoneWeights );
	ExpectOk( graph.SetBoneMask( mask, MASK_NAME ) );
	Connect( AddSample( graph, MOVE_ANIMATION ), blend, 0 );
	Connect( AddSample( graph, LIFT_ANIMATION ), blend, 1 );
	ExpectOk( graph.SetInputConstant( { blend, 2 }, 1.f ) );
	Connect( mask, blend, 3 );

	const auto additive = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend );
	Connect( blend, additive, 0 );
	Connect( graph.AddNode( cmf::AnimationNodeType::RestPose ), additive, 1 );
	Connect( AddSample( graph, LIFT_ANIMATION ), additive, 2 );
	ExpectOk( graph.SetInputConstant( { additive, 3 }, HALF ) );
	LoadNetwork( additive );

	cmf::AnimationNetworkInstance instance( network );
	const auto view = instance.GetDebugView();
	instance.Update( 0.f );
	ExpectWeight( GetWeight( view, blend, 0 ), 0.f, true, "bone weights keep input A of a Blend node needed" );
	ExpectWeight( GetWeight( view, blend, 1 ), 1.f, true );
	ExpectWeight( GetWeight( view, additive, 0 ), 1.f, true );
	ExpectWeight( GetWeight( view, additive, 1 ), 0.f, true, "the base pose is subtracted" );
	ExpectWeight( GetWeight( view, additive, 2 ), HALF, true );
}

TEST_F( DebugViewFixture, SwitchesWeightOnlyTheSelectedInput )
{
	const auto selector = AddParameter( "selector" );
	const auto switchNode = graph.AddNode( cmf::AnimationNodeType::Switch );
	ExpectOk( graph.SetPoseInputCount( switchNode, 2 ) );
	Connect( AddParameterNode( selector ), switchNode, 0 );
	// The same node feeds both inputs; each edge reports its own contribution
	const auto move = AddSample( graph, MOVE_ANIMATION );
	Connect( move, switchNode, 1 );
	Connect( move, switchNode, 2 );
	LoadNetwork( switchNode );

	cmf::AnimationNetworkInstance instance( network );
	const auto view = instance.GetDebugView();
	instance.Update( 0.f );
	ExpectWeight( GetWeight( view, switchNode, 1 ), 1.f, true );
	ExpectWeight( GetWeight( view, switchNode, 2 ), 0.f, false );

	instance.SetParameter( selector, 1.f );
	instance.Update( 0.f );
	ExpectWeight( GetWeight( view, switchNode, 1 ), 0.f, false );
	ExpectWeight( GetWeight( view, switchNode, 2 ), 1.f, true );
}

TEST_F( DebugViewFixture, EdgesThroughSubgraphsCarryThePoseThatPassesThrough )
{
	// Subgraph blending its pose input with Lift by its alpha input
	const auto subgraphNode = graph.AddNode( cmf::AnimationNodeType::Subgraph );
	auto& sub = *graph.GetSubgraph( subgraphNode );
	const auto poseIn = sub.AddNode( cmf::AnimationNodeType::SubgraphInput );
	const auto alphaIn = sub.AddNode( cmf::AnimationNodeType::SubgraphInput );
	const auto subOutput = sub.AddNode( cmf::AnimationNodeType::Output );
	ExpectOk( sub.SetInterfaceSocket( poseIn, "pose", cmf::AnimationSocketType::Pose ) );
	ExpectOk( sub.SetInterfaceSocket( alphaIn, "alpha", cmf::AnimationSocketType::Float ) );
	ExpectOk( sub.SetInterfaceSocket( subOutput, "result", cmf::AnimationSocketType::Pose ) );
	const auto blend = sub.AddNode( cmf::AnimationNodeType::Blend );
	ExpectOk( sub.Connect( { poseIn, 0 }, { blend, 0 } ) );
	ExpectOk( sub.Connect( { AddSample( sub, LIFT_ANIMATION ), 0 }, { blend, 1 } ) );
	ExpectOk( sub.Connect( { alphaIn, 0 }, { blend, 2 } ) );
	ExpectOk( sub.Connect( { blend, 0 }, { subOutput, 0 } ) );

	Connect( AddSample( graph, MOVE_ANIMATION ), subgraphNode, 0 );
	ExpectOk( graph.SetInputConstant( { subgraphNode, 1 }, QUARTER ) );
	LoadNetwork( subgraphNode );

	cmf::AnimationNetworkInstance instance( network );
	const auto view = instance.GetDebugView();
	instance.Update( 0.f );
	ExpectWeight( GetWeight( view, output, 0 ), 1.f, true );
	ExpectWeight( GetWeight( view, subgraphNode, 0 ), THREE_QUARTERS, true );
	ExpectWeight( GetWeight( view, sub, subOutput, 0 ), 1.f, true );
	ExpectWeight( GetWeight( view, sub, blend, 0 ), THREE_QUARTERS, true );
	ExpectWeight( GetWeight( view, sub, blend, 1 ), QUARTER, true );
}

TEST_F( DebugViewFixture, StateGraphEdgesFollowTheStateWeights )
{
	const auto go = AddParameter( "go" );
	const auto machine = graph.AddNode( cmf::AnimationNodeType::StateMachine );
	const auto walkOutput = AddSampleState( graph, machine, "Walk", MOVE_ANIMATION );
	const auto liftOutput = AddSampleState( graph, machine, "Lift", LIFT_ANIMATION );
	graph.AddTransition( machine, Transition( 0, 1, "go", 1.f ) );
	LoadNetwork( machine );
	const auto& walkGraph = *graph.GetStateGraph( machine, 0 );
	const auto& liftGraph = *graph.GetStateGraph( machine, 1 );

	cmf::AnimationNetworkInstance instance( network );
	const auto view = instance.GetDebugView();
	instance.Update( 0.f );
	ExpectWeight( GetWeight( view, walkGraph, walkOutput, 0 ), 1.f, true );
	ExpectWeight( GetWeight( view, liftGraph, liftOutput, 0 ), 0.f, false );

	instance.SetParameter( go, 1.f );
	instance.Update( 0.f );
	instance.Update( QUARTER );
	ExpectWeight( GetWeight( view, walkGraph, walkOutput, 0 ), THREE_QUARTERS, true );
	ExpectWeight( GetWeight( view, liftGraph, liftOutput, 0 ), QUARTER, true );
}

TEST_F( DebugViewFixture, StateMachinesReportTheirLayersAndTransitions )
{
	const auto go = AddParameter( "go" );
	const auto machine = graph.AddNode( cmf::AnimationNodeType::StateMachine );
	AddSampleState( graph, machine, "Walk", MOVE_ANIMATION );
	AddSampleState( graph, machine, "Lift", LIFT_ANIMATION );
	// Transitions are numbered in the order of the network, not grouped by their source state
	graph.AddTransition( machine, Transition( 1, 0, "go == 0" ) );
	graph.AddTransition( machine, Transition( 0, 1, "go == 1", 1.f ) );
	LoadNetwork( machine );

	cmf::AnimationNetworkInstance instance( network );
	const auto view = instance.GetDebugView();
	View::StateMachineState state;
	EXPECT_FALSE( view.GetStateMachineState( 0, 0, state ) ) << "no state before the first update";
	instance.Update( 0.f );
	state = GetMachine( view, graph, machine );
	ASSERT_EQ( state.layerCount, 1u );
	EXPECT_EQ( state.layers[0].state, 0u );
	EXPECT_EQ( state.layers[0].transition, View::INVALID_TRANSITION ) << "the start state is entered without a transition";
	EXPECT_EQ( state.lastTransition, View::INVALID_TRANSITION );
	EXPECT_EQ( state.transitionCount, 0u );
	EXPECT_FLOAT_EQ( state.weight, 1.f );

	instance.SetParameter( go, 1.f );
	instance.Update( 0.f );
	instance.Update( QUARTER );
	state = GetMachine( view, graph, machine );
	ASSERT_EQ( state.layerCount, 2u );
	EXPECT_EQ( state.layers[1].state, 1u );
	EXPECT_EQ( state.layers[1].transition, 1u );
	EXPECT_NEAR( state.layers[1].progress, QUARTER, EPSILON );
	EXPECT_EQ( state.lastTransition, 1u );
	EXPECT_EQ( state.transitionCount, 1u );

	// The transition back has no duration: it replaces the layers and only the record of the transition is left
	instance.SetParameter( go, 0.f );
	instance.Update( 0.f );
	state = GetMachine( view, graph, machine );
	ASSERT_EQ( state.layerCount, 1u );
	EXPECT_EQ( state.layers[0].state, 0u );
	EXPECT_EQ( state.layers[0].transition, 0u );
	EXPECT_EQ( state.lastTransition, 0u );
	EXPECT_EQ( state.transitionCount, 2u );
}

TEST_F( DebugViewFixture, StateMachinesThatDontContributeHaveNoWeight )
{
	const auto weight = AddParameter( "weight", 1.f );
	const auto machine = graph.AddNode( cmf::AnimationNodeType::StateMachine );
	AddSampleState( graph, machine, "Walk", MOVE_ANIMATION );
	const auto blend = graph.AddNode( cmf::AnimationNodeType::Blend );
	Connect( graph.AddNode( cmf::AnimationNodeType::RestPose ), blend, 0 );
	Connect( machine, blend, 1 );
	Connect( AddParameterNode( weight ), blend, 2 );
	LoadNetwork( blend );

	cmf::AnimationNetworkInstance instance( network );
	const auto view = instance.GetDebugView();
	instance.SetParameter( weight, HALF );
	instance.Update( 0.f );
	EXPECT_FLOAT_EQ( GetMachine( view, graph, machine ).weight, HALF );
	instance.SetParameter( weight, 0.f );
	instance.Update( 0.f );
	const auto state = GetMachine( view, graph, machine );
	EXPECT_EQ( state.weight, 0.f );
	EXPECT_EQ( state.layerCount, 1u ) << "the machine keeps its states";
}

}
