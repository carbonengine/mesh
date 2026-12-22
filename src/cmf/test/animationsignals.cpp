// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"

#include "cmf/animationnetworkinstance.h"
#include "networktestutils.h"

#include <algorithm>
#include <cstddef>

namespace networktest
{
namespace
{

constexpr float QUARTER = 0.25f;
constexpr float HALF = 0.5f;
constexpr float THREE_QUARTERS = 0.75f;
constexpr float ONE_AND_A_HALF = 1.5f;
constexpr float TWO = 2.f;
constexpr float THREE = 3.f;
constexpr float RANGE = 10.f;

constexpr const char* CHILD_PATH = "networks/child.can";
constexpr const char* TIME_PARAMETER = "time";

void ExpectOk( const cmf::ValidationResult& result )
{
	EXPECT_TRUE( result ) << result.error;
}

bool Contains( const std::vector<std::string>& messages, const std::string& text )
{
	return std::any_of( messages.begin(), messages.end(), [&text]( const std::string& message ) { return message.find( text ) != std::string::npos; } );
}

std::string Join( const std::vector<std::string>& messages )
{
	std::string result;
	for( const auto& message : messages )
	{
		result += message + "\n";
	}
	return result;
}

cmf::AnimationParameter MakeParameter( const char* name, float defaultValue )
{
	cmf::AnimationParameter parameter;
	parameter.name = name;
	parameter.defaultValue = defaultValue;
	parameter.minValue = -RANGE;
	parameter.maxValue = RANGE;
	return parameter;
}

cmf::AnimationSignalAction SetParameterAction( uint32_t parameterIndex, std::string expression )
{
	cmf::AnimationSignalAction action;
	action.parameterIndex = parameterIndex;
	action.expression = std::move( expression );
	return action;
}

cmf::AnimationSignal MakeSignal( std::string name, std::vector<std::string> argumentNames = {}, std::vector<cmf::AnimationSignalAction> actions = {} )
{
	cmf::AnimationSignal signal;
	signal.name = std::move( name );
	signal.argumentNames = std::move( argumentNames );
	signal.actions = std::move( actions );
	return signal;
}

cmf::AnimationTransition SignalTransition( uint32_t from, uint32_t to, uint32_t signal, std::string guard = {} )
{
	cmf::AnimationTransition transition;
	transition.fromState = from;
	transition.toState = to;
	transition.condition = cmf::AnimationTransitionCondition::Signal;
	transition.signal = signal;
	transition.expression = std::move( guard );
	return transition;
}

cmf::can::Header& GetHeader( std::vector<uint8_t>& file )
{
	return *reinterpret_cast<cmf::can::Header*>( file.data() ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): test access to the file header
}

cmf::can::NetworkData& GetNetworkData( std::vector<uint8_t>& file )
{
	return reinterpret_cast<cmf::can::Networks*>( file.data() + GetHeader( file ).sections[0].offset )->networks[0]; // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): test access to the network section
}

void UpdateCrc( std::vector<uint8_t>& file )
{
	constexpr size_t crcEnd = offsetof( cmf::can::Header, crc32 ) + sizeof( uint32_t );
	GetHeader( file ).crc32 = cmf::ComputeCrc32( file.data() + crcEnd, file.size() - crcEnd );
}

/** Makes the root graph sample the Move animation at the time given by the "time" parameter, so that the x position
* of the Child bone equals the parameter. Returns the index of the parameter. */
uint32_t SetUpTimeSample( cmf::AnimationNetworkBuilder& builder, cmf::AnimationNodeId output )
{
	auto& graph = builder.GetRootGraph();
	const auto parameterIndex = builder.AddParameter( MakeParameter( TIME_PARAMETER, 0.f ) );
	const auto parameter = graph.AddNode( cmf::AnimationNodeType::Parameter );
	ExpectOk( graph.SetParameter( parameter, parameterIndex ) );
	const auto sample = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
	ExpectOk( graph.SetAnimation( sample, ASSET_PATH, MOVE_ANIMATION ) );
	ExpectOk( graph.Connect( { parameter, 0 }, { sample, 0 } ) );
	ExpectOk( graph.Connect( { sample, 0 }, { output, 0 } ) );
	return parameterIndex;
}

/** Returns the x position of the Child bone after evaluating an instance. */
float EvaluateChildPosition( cmf::AnimationNetworkInstance& instance )
{
	EXPECT_TRUE( instance.Evaluate() );
	return instance.GetLocalTransforms()[CHILD_BONE].position.x;
}

struct SignalFixture : public ::testing::Test
{
	TestAsset asset;
	FakeLoader loader;
	cmf::AnimationNetworkBuilder builder{ loader };
	cmf::AnimationGraphBuilder& graph = builder.GetRootGraph();
	cmf::AnimationNodeId output;
	cmf::AnimationNodeId machine;
	cmf::AnimationNetwork network{ loader };

	SignalFixture()
	{
		loader.AddAsset( ASSET_PATH, &asset.data );
		output = SetUpNetwork( builder );
	}

	/** Makes the root graph output a StateMachine node with the states A, playing Move, and B, playing Lift. */
	void SetUpStateMachine()
	{
		machine = graph.AddNode( cmf::AnimationNodeType::StateMachine );
		for( const auto* animation : { MOVE_ANIMATION, LIFT_ANIMATION } )
		{
			const auto state = graph.AddState( machine, animation == MOVE_ANIMATION ? "A" : "B" );
			auto& stateGraph = *graph.GetStateGraph( machine, state );
			const auto stateOutput = stateGraph.AddNode( cmf::AnimationNodeType::Output );
			const auto sample = stateGraph.AddNode( cmf::AnimationNodeType::AnimationSample );
			ExpectOk( stateGraph.SetAnimation( sample, ASSET_PATH, animation ) );
			ExpectOk( stateGraph.Connect( { sample, 0 }, { stateOutput, 0 } ) );
		}
		ExpectOk( graph.Connect( { machine, 0 }, { output, 0 } ) );
	}

	void LoadNetwork()
	{
		const auto errors = builder.GetErrors();
		EXPECT_TRUE( errors.empty() ) << Join( errors );
		ExpectOk( network.Load( SaveNetwork( builder ) ) );
		EXPECT_TRUE( network.IsReady() ) << Join( network.GetErrors() );
	}

	[[nodiscard]] uint32_t GetCurrentState( cmf::AnimationNetworkInstance& instance ) const
	{
		const auto layout = builder.GetSaveLayout();
		const auto& nodes = layout[0].nodes;
		const auto index = static_cast<uint32_t>( std::find( nodes.begin(), nodes.end(), machine ) - nodes.begin() );
		return instance.GetDebugView().GetCurrentState( 0, index );
	}
};

}

// Builder

TEST_F( SignalFixture, SignalsAreValidated )
{
	const auto time = builder.AddParameter( MakeParameter( TIME_PARAMETER, 0.f ) );
	EXPECT_EQ( builder.AddSignal( MakeSignal( "" ) ), cmf::AnimationNetworkBuilder::INVALID_SIGNAL );
	EXPECT_EQ( builder.AddSignal( MakeSignal( "hit", { "strength" }, { SetParameterAction( time, "strength" ) } ) ), 0u );
	EXPECT_EQ( builder.AddSignal( MakeSignal( "hit" ) ), cmf::AnimationNetworkBuilder::INVALID_SIGNAL );
	EXPECT_EQ( builder.AddSignal( MakeSignal( "many", { "a", "b", "c", "d" } ) ), cmf::AnimationNetworkBuilder::INVALID_SIGNAL );
	EXPECT_EQ( builder.AddSignal( MakeSignal( "same", { "a", "a" } ) ), cmf::AnimationNetworkBuilder::INVALID_SIGNAL );
	EXPECT_EQ( builder.AddSignal( MakeSignal( "empty", { "" } ) ), cmf::AnimationNetworkBuilder::INVALID_SIGNAL );
	EXPECT_EQ( builder.AddSignal( MakeSignal( "bad", {}, { SetParameterAction( time + 1, "0" ) } ) ), cmf::AnimationNetworkBuilder::INVALID_SIGNAL );
	EXPECT_EQ( builder.AddSignal( MakeSignal( "unset", { "a", "b", "c" }, { SetParameterAction( cmf::can::NO_INDEX, "bad +" ) } ) ), 1u );

	EXPECT_FALSE( builder.SetSignal( 2, MakeSignal( "other" ) ) );
	EXPECT_FALSE( builder.SetSignal( 1, MakeSignal( "hit" ) ) );
	ExpectOk( builder.SetSignal( 0, MakeSignal( "jump" ) ) );
	EXPECT_EQ( builder.FindSignal( "jump" ), 0u );
	EXPECT_EQ( builder.FindSignal( "hit" ), cmf::AnimationNetworkBuilder::INVALID_SIGNAL );
	ASSERT_EQ( builder.GetSignals().size(), 2u );
	EXPECT_EQ( builder.GetSignals()[1].argumentNames.size(), 3u );

	ExpectOk( builder.ValidateSignalExpression( { "strength" }, "strength * time + networkTime" ) );
	EXPECT_FALSE( builder.ValidateSignalExpression( {}, "strength" ) );
	// Actions are not executed in a state, so they have no state time
	EXPECT_FALSE( builder.ValidateSignalExpression( {}, "stateTime" ) );
	EXPECT_FALSE( builder.ValidateSignalExpression( {}, "time +" ) );

	EXPECT_FALSE( builder.RemoveSignal( 2 ) );
	ExpectOk( builder.RemoveSignal( 0 ) );
	EXPECT_EQ( builder.FindSignal( "unset" ), 0u );
	builder.Clear();
	EXPECT_TRUE( builder.GetSignals().empty() );
}

TEST_F( SignalFixture, RemovingSignalsAndParametersClearsReferences )
{
	const auto time = builder.AddParameter( MakeParameter( TIME_PARAMETER, 0.f ) );
	const auto other = builder.AddParameter( MakeParameter( "other", 0.f ) );
	builder.AddSignal( MakeSignal( "a" ) );
	builder.AddSignal( MakeSignal( "b", {}, { SetParameterAction( other, "1" ), SetParameterAction( time, "2" ) } ) );
	SetUpStateMachine();
	ASSERT_NE( graph.AddTransition( machine, SignalTransition( 0, 1, 1 ) ), cmf::AnimationGraphBuilder::INVALID_INDEX );
	ASSERT_NE( graph.AddTransition( machine, SignalTransition( 1, 0, 0 ) ), cmf::AnimationGraphBuilder::INVALID_INDEX );
	EXPECT_EQ( graph.AddTransition( machine, SignalTransition( 1, 0, 2 ) ), cmf::AnimationGraphBuilder::INVALID_INDEX );
	EXPECT_TRUE( builder.GetErrors().empty() ) << Join( builder.GetErrors() );

	ExpectOk( builder.RemoveSignal( 0 ) );
	const auto& transitions = graph.GetSettings<cmf::AnimationStateMachineSettings>( machine )->transitions;
	EXPECT_EQ( transitions[0].signal, 0u );
	EXPECT_EQ( transitions[1].signal, cmf::can::NO_INDEX );

	ExpectOk( builder.RemoveParameter( other ) );
	const auto& actions = builder.GetSignals()[0].actions;
	EXPECT_EQ( actions[0].parameterIndex, cmf::can::NO_INDEX );
	EXPECT_EQ( actions[1].parameterIndex, time );
	const auto errors = builder.GetErrors();
	EXPECT_TRUE( Contains( errors, "Signal 'b': action 0: no parameter is set" ) ) << Join( errors );
	EXPECT_TRUE( Contains( errors, "no signal is set" ) ) << Join( errors );
	std::vector<uint8_t> file;
	EXPECT_EQ( builder.Save( file ).error, "A transition has a Signal condition without a signal" );
	ExpectOk( graph.RemoveTransition( machine, 1 ) );
	EXPECT_EQ( builder.Save( file ).error, "Signal 'b' has an action without a parameter" );
	EXPECT_TRUE( file.empty() );
}

TEST_F( SignalFixture, SignalProblemsAreReported )
{
	const auto time = SetUpTimeSample( builder, output );
	builder.AddSignal( MakeSignal( "hit", { "strength" }, { SetParameterAction( cmf::can::NO_INDEX, "1" ), SetParameterAction( time, "" ), SetParameterAction( time, "strength +" ), SetParameterAction( time, "strength * time" ) } ) );
	const auto errors = builder.GetErrors();
	EXPECT_EQ( errors.size(), 3u ) << Join( errors );
	EXPECT_TRUE( Contains( errors, "Signal 'hit': action 0: no parameter is set" ) );
	EXPECT_TRUE( Contains( errors, "Signal 'hit': action 1: no value is set" ) );
	EXPECT_TRUE( Contains( errors, "Signal 'hit': action 2: Invalid expression" ) );
}

TEST_F( SignalFixture, SignalTransitionProblemsAreReported )
{
	builder.AddParameter( MakeParameter( "speed", 0.f ) );
	const auto hit = builder.AddSignal( MakeSignal( "hit", { "strength" } ) );
	SetUpStateMachine();
	graph.AddTransition( machine, SignalTransition( 0, 1, cmf::can::NO_INDEX ) );
	graph.AddTransition( machine, SignalTransition( 1, 0, hit, "strength >" ) );
	graph.AddTransition( machine, SignalTransition( 0, 1, hit, "strength > speed && stateTime > networkTime" ) );
	graph.AddTransition( machine, SignalTransition( 1, 0, hit ) );
	const auto errors = builder.GetErrors();
	EXPECT_EQ( errors.size(), 2u ) << Join( errors );
	EXPECT_TRUE( Contains( errors, "transition 0 (state #0 'A' to state #1 'B'): no signal is set" ) ) << Join( errors );
	EXPECT_TRUE( Contains( errors, "transition 1 (state #1 'B' to state #0 'A'): Invalid expression" ) ) << Join( errors );

	ExpectOk( graph.ValidateTransition( machine, SignalTransition( 0, 1, hit, "strength > 1" ) ) );
	EXPECT_FALSE( graph.ValidateTransition( machine, SignalTransition( 0, 1, hit, "unknown > 1" ) ) );
	// Without a signal, its arguments are unknown
	EXPECT_FALSE( graph.ValidateTransition( machine, SignalTransition( 0, 1, cmf::can::NO_INDEX, "strength > 1" ) ) );
	EXPECT_FALSE( graph.ValidateTransition( machine, SignalTransition( 0, 1, 1 ) ) );
	EXPECT_FALSE( graph.SetTransition( machine, 0, SignalTransition( 0, 1, 1 ) ) );
}

TEST_F( SignalFixture, MalformedSignalsAreRejected )
{
	const auto time = SetUpTimeSample( builder, output );
	builder.AddSignal( MakeSignal( "hit", { "strength" }, { SetParameterAction( time, "strength" ) } ) );
	const auto valid = SaveNetwork( builder );

	auto file = valid;
	GetNetworkData( file ).signals[0].actions[0].parameterIndex = 1;
	UpdateCrc( file );
	EXPECT_EQ( network.Load( file ).error, "signal 'hit': invalid parameter index" );

	file = valid;
	GetNetworkData( file ).signals[0].actions[0].type = static_cast<cmf::can::SignalActionType>( 1 ); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange): tests that invalid action types are rejected
	UpdateCrc( file );
	EXPECT_EQ( network.Load( file ).error, "signal 'hit': invalid action type" );

	file = valid;
	GetNetworkData( file ).signals[0].name.byteSize = 0;
	UpdateCrc( file );
	EXPECT_EQ( network.Load( file ).error, "signal names must be unique and not empty" );

	ExpectOk( network.Load( valid ) );
}

TEST_F( SignalFixture, MalformedSignalTransitionsAreRejected )
{
	const auto hit = builder.AddSignal( MakeSignal( "hit" ) );
	SetUpStateMachine();
	graph.AddTransition( machine, SignalTransition( 0, 1, hit ) );
	const auto valid = SaveNetwork( builder );

	auto file = valid;
	auto& transition = GetNetworkData( file ).graphs[0].stateMachineNodes[0].transitions[0];
	EXPECT_EQ( transition.signalIndex, 0u );
	transition.signalIndex = 1;
	UpdateCrc( file );
	EXPECT_EQ( network.Load( file ).error, "Graph 0 node 1: transition references an invalid signal" );

	file = valid;
	GetNetworkData( file ).graphs[0].stateMachineNodes[0].transitions[0].condition = static_cast<cmf::can::TransitionCondition>( 4 ); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange): tests that invalid conditions are rejected
	UpdateCrc( file );
	EXPECT_EQ( network.Load( file ).error, "Graph 0 node 1: invalid transition condition" );

	ExpectOk( network.Load( valid ) );
}

// Evaluation

TEST_F( SignalFixture, NetworksListTheirSignals )
{
	SetUpTimeSample( builder, output );
	EXPECT_EQ( network.GetSignalCount(), 0u );
	builder.AddSignal( MakeSignal( "hit", { "strength", "direction" } ) );
	builder.AddSignal( MakeSignal( "jump" ) );
	LoadNetwork();

	ASSERT_EQ( network.GetSignalCount(), 2u );
	EXPECT_EQ( network.GetSignalName( 0 ), "hit" );
	EXPECT_EQ( network.GetSignalName( 1 ), "jump" );
	EXPECT_EQ( network.GetSignalName( 2 ), "" );
	EXPECT_EQ( network.GetSignalArgumentCount( 0 ), 2u );
	EXPECT_EQ( network.GetSignalArgumentCount( 1 ), 0u );
	EXPECT_EQ( network.GetSignalArgumentCount( 2 ), 0u );
	EXPECT_EQ( network.GetSignalArgumentName( 0, 1 ), "direction" );
	EXPECT_EQ( network.GetSignalArgumentName( 0, 2 ), "" );

	const cmf::AnimationNetworkInstance instance( network );
	EXPECT_EQ( instance.FindSignal( "jump" ), 1u );
	EXPECT_EQ( instance.FindSignal( "unknown" ), cmf::AnimationNetworkInstance::INVALID_SIGNAL );
}

TEST_F( SignalFixture, ActionsSetParameters )
{
	const auto time = SetUpTimeSample( builder, output );
	const auto scale = builder.AddParameter( MakeParameter( "scale", TWO ) );
	builder.AddSignal( MakeSignal( "set", { "value" }, { SetParameterAction( time, "value * scale" ) } ) );
	builder.AddSignal( MakeSignal( "clamp", {}, { SetParameterAction( time, "100" ) } ) );
	// Actions see the values set by the actions before them
	builder.AddSignal( MakeSignal( "chain", {}, { SetParameterAction( scale, "3" ), SetParameterAction( time, "scale" ) } ) );
	// An argument hides the parameter with the same name
	builder.AddSignal( MakeSignal( "hide", { "scale" }, { SetParameterAction( time, "scale" ) } ) );
	builder.AddSignal( MakeSignal( "none" ) );
	LoadNetwork();

	cmf::AnimationNetworkInstance instance( network );
	const auto set = instance.FindSignal( "set" );
	instance.Update( 0.f );
	EXPECT_FLOAT_EQ( EvaluateChildPosition( instance ), 0.f );

	instance.TriggerSignal( set, QUARTER );
	EXPECT_FLOAT_EQ( instance.GetParameter( time ), 0.f );
	instance.Update( 0.f );
	EXPECT_FLOAT_EQ( instance.GetParameter( time ), HALF );
	EXPECT_FLOAT_EQ( EvaluateChildPosition( instance ), HALF );
	// Signals are handled once
	instance.SetParameter( time, QUARTER );
	instance.Update( 0.f );
	EXPECT_FLOAT_EQ( instance.GetParameter( time ), QUARTER );

	// Actions replace the values set before the update
	instance.SetParameter( time, 1.f );
	instance.TriggerSignal( set, THREE_QUARTERS );
	instance.Update( 0.f );
	EXPECT_FLOAT_EQ( instance.GetParameter( time ), ONE_AND_A_HALF );

	instance.TriggerSignal( instance.FindSignal( "clamp" ) );
	instance.Update( 0.f );
	EXPECT_FLOAT_EQ( instance.GetParameter( time ), RANGE );

	instance.TriggerSignal( instance.FindSignal( "chain" ) );
	instance.Update( 0.f );
	EXPECT_FLOAT_EQ( instance.GetParameter( scale ), THREE );
	EXPECT_FLOAT_EQ( instance.GetParameter( time ), THREE );

	instance.TriggerSignal( instance.FindSignal( "hide" ), QUARTER );
	instance.Update( 0.f );
	EXPECT_FLOAT_EQ( instance.GetParameter( time ), QUARTER );

	// Signals are handled in the order they were triggered; arguments the signal doesn't declare are ignored
	instance.TriggerSignal( instance.FindSignal( "set" ), 1.f, TWO, THREE );
	instance.TriggerSignal( instance.FindSignal( "set" ), HALF );
	instance.Update( 0.f );
	EXPECT_FLOAT_EQ( instance.GetParameter( time ), ONE_AND_A_HALF );

	// Unknown signals and signals without actions are ignored
	instance.TriggerSignal( instance.FindSignal( "unknown" ) );
	instance.TriggerSignal( cmf::AnimationNetworkInstance::INVALID_SIGNAL );
	instance.TriggerSignal( instance.FindSignal( "none" ) );
	instance.Update( 0.f );
	EXPECT_FLOAT_EQ( instance.GetParameter( time ), ONE_AND_A_HALF );
}

TEST_F( SignalFixture, SignalTransitionsAreTakenInTheNextUpdate )
{
	const auto go = builder.AddSignal( MakeSignal( "go" ) );
	const auto back = builder.AddSignal( MakeSignal( "back", { "force" } ) );
	SetUpStateMachine();
	graph.AddTransition( machine, SignalTransition( 0, 1, go ) );
	graph.AddTransition( machine, SignalTransition( 1, 0, back, "force > 0.5 && stateTime > 0.25" ) );
	LoadNetwork();

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 0.f );
	EXPECT_EQ( GetCurrentState( instance ), 0u );
	instance.TriggerSignal( go );
	EXPECT_EQ( GetCurrentState( instance ), 0u );
	instance.Update( 0.f );
	EXPECT_EQ( GetCurrentState( instance ), 1u );

	// The guard must hold for one of the times the signal was triggered
	instance.TriggerSignal( back, 1.f );
	instance.Update( 0.f );
	EXPECT_EQ( GetCurrentState( instance ), 1u );
	instance.TriggerSignal( back, QUARTER );
	instance.Update( HALF );
	EXPECT_EQ( GetCurrentState( instance ), 1u );
	instance.TriggerSignal( back, QUARTER );
	instance.TriggerSignal( back, 1.f );
	instance.Update( 0.f );
	EXPECT_EQ( GetCurrentState( instance ), 0u );

	// Signals the current state doesn't react to are not kept for later
	instance.TriggerSignal( back, 1.f );
	instance.Update( 1.f );
	instance.TriggerSignal( go );
	instance.Update( 1.f );
	EXPECT_EQ( GetCurrentState( instance ), 1u );
	instance.Update( 1.f );
	EXPECT_EQ( GetCurrentState( instance ), 1u );
}

TEST_F( SignalFixture, TransitionsSeeTheValuesSetByActions )
{
	const auto speed = builder.AddParameter( MakeParameter( "speed", 0.f ) );
	builder.AddSignal( MakeSignal( "run", {}, { SetParameterAction( speed, "1" ) } ) );
	SetUpStateMachine();
	cmf::AnimationTransition transition;
	transition.fromState = 0;
	transition.toState = 1;
	transition.expression = "speed > 0.5";
	graph.AddTransition( machine, transition );
	LoadNetwork();

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 0.f );
	instance.TriggerSignal( instance.FindSignal( "run" ) );
	instance.Update( 0.f );
	EXPECT_EQ( GetCurrentState( instance ), 1u );
}

TEST_F( SignalFixture, ReferencedNetworksReceiveSignals )
{
	{
		cmf::AnimationNetworkBuilder child( loader );
		const auto childTime = SetUpTimeSample( child, SetUpNetwork( child ) );
		child.AddSignal( MakeSignal( "kick", { "amount" }, { SetParameterAction( childTime, "amount" ) } ) );
		child.AddSignal( MakeSignal( "shared", { "y" }, { SetParameterAction( childTime, "y + 1" ) } ) );
		loader.AddNetwork( CHILD_PATH, SaveNetwork( child ) );
	}
	const auto parentTime = builder.AddParameter( MakeParameter( TIME_PARAMETER, 0.f ) );
	builder.AddSignal( MakeSignal( "shared", { "x" }, { SetParameterAction( parentTime, "x" ) } ) );
	builder.AddSignal( MakeSignal( "rootOnly" ) );
	const auto reference = graph.AddNode( cmf::AnimationNodeType::NetworkReference );
	ExpectOk( graph.SetNetworkReference( reference, CHILD_PATH ) );
	ExpectOk( graph.RefreshReferenceInputs( reference ) );
	ExpectOk( graph.SetInputConstant( { reference, 0 }, QUARTER ) );
	ExpectOk( graph.SetReferenceInputOverridden( { reference, 0 }, true ) );
	ExpectOk( graph.Connect( { reference, 0 }, { output, 0 } ) );
	LoadNetwork();

	// Signals with the same name are merged; the arguments are those of the first declaration
	ASSERT_EQ( network.GetSignalCount(), 3u );
	EXPECT_EQ( network.GetSignalName( 0 ), "shared" );
	EXPECT_EQ( network.GetSignalArgumentName( 0, 0 ), "x" );
	EXPECT_EQ( network.GetSignalName( 1 ), "rootOnly" );
	EXPECT_EQ( network.GetSignalName( 2 ), "kick" );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 0.f );
	EXPECT_FLOAT_EQ( EvaluateChildPosition( instance ), QUARTER );

	// An action replaces the value of the input for one update
	instance.TriggerSignal( instance.FindSignal( "kick" ), ONE_AND_A_HALF );
	instance.Update( 0.f );
	EXPECT_FLOAT_EQ( EvaluateChildPosition( instance ), ONE_AND_A_HALF );
	instance.Update( 0.f );
	EXPECT_FLOAT_EQ( EvaluateChildPosition( instance ), QUARTER );

	// Both networks handle a signal they share
	instance.TriggerSignal( instance.FindSignal( "shared" ), HALF );
	instance.Update( 0.f );
	EXPECT_FLOAT_EQ( EvaluateChildPosition( instance ), ONE_AND_A_HALF );
	EXPECT_FLOAT_EQ( instance.GetParameter( parentTime ), HALF );
}

}
