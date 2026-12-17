// Copyright © 2026 CCP ehf.

#include "testutils.h"

#include "transitionActivity.h"

namespace canedittest
{
namespace
{

using View = cmf::AnimationNetworkDebugView;
using Activity = canedit::TransitionActivity;

constexpr uint32_t BLENDED = 3;
constexpr uint32_t IMMEDIATE = 5;
constexpr float QUARTER = 0.25f;
constexpr double QUARTER_FADE = Activity::FADE_TIME * 0.25;
constexpr double EPSILON = 0.0001;
/** Times of the updates, in seconds. */
constexpr double SECOND = 2.0;
constexpr double THIRD = 3.0;
constexpr double FOURTH = 4.0;

/** State of a machine in its start state, with transitionCount transitions taken. */
View::StateMachineState MakeState( uint32_t transitionCount = 0, uint32_t lastTransition = View::INVALID_TRANSITION )
{
	View::StateMachineState state;
	state.layerCount = 1;
	state.layers[0] = { 0, lastTransition, 1.f };
	state.weight = 1.f;
	state.lastTransition = lastTransition;
	state.transitionCount = transitionCount;
	return state;
}

/** State of a machine blending into another state by a transition. */
View::StateMachineState MakeBlendingState( uint32_t transition, float progress, uint32_t transitionCount )
{
	auto state = MakeState( transitionCount, transition );
	state.layers[0].transition = View::INVALID_TRANSITION;
	state.layers[1] = { 1, transition, progress };
	state.layerCount = 2;
	return state;
}

struct TransitionActivityFixture : public ::testing::Test
{
	networktest::FakeLoader loader;
	cmf::AnimationNetworkBuilder network{ loader };
	cmf::AnimationGraphBuilder& graph = network.GetRootGraph();
	cmf::AnimationNodeId machine = graph.AddNode( cmf::AnimationNodeType::StateMachine );
	Activity activity;

	void Update( const View::StateMachineState& state, double time, uint64_t replayCount = 0 )
	{
		activity.Update( graph, machine, replayCount, &state, time );
	}
};

}

TEST_F( TransitionActivityFixture, BlendingTransitionsReportTheirProgress )
{
	Update( MakeState(), 0.0 );
	Update( MakeBlendingState( BLENDED, QUARTER, 1 ), 1.0 );
	const auto highlight = activity.Get( BLENDED, 1.0 );
	EXPECT_TRUE( highlight.blending );
	EXPECT_FLOAT_EQ( highlight.progress, QUARTER );
	EXPECT_FALSE( activity.Get( IMMEDIATE, 1.0 ).blending );
	EXPECT_EQ( activity.Get( IMMEDIATE, 1.0 ).fade, 0.f );
}

TEST_F( TransitionActivityFixture, FinishedTransitionsFadeOut )
{
	Update( MakeState(), 0.0 );
	Update( MakeBlendingState( BLENDED, QUARTER, 1 ), 1.0 );
	Update( MakeState( 1, BLENDED ), SECOND );
	EXPECT_FALSE( activity.Get( BLENDED, SECOND ).blending );
	EXPECT_NEAR( activity.Get( BLENDED, SECOND ).fade, 1.0, EPSILON );
	EXPECT_NEAR( activity.Get( BLENDED, SECOND + QUARTER_FADE ).fade, 0.75, EPSILON );
	Update( MakeState( 1, BLENDED ), SECOND + Activity::FADE_TIME );
	EXPECT_EQ( activity.Get( BLENDED, SECOND + Activity::FADE_TIME ).fade, 0.f );
}

TEST_F( TransitionActivityFixture, TransitionsWithoutDurationFadeOutWhenTaken )
{
	Update( MakeState(), 0.0 );
	Update( MakeState( 1, IMMEDIATE ), 1.0 );
	EXPECT_FALSE( activity.Get( IMMEDIATE, 1.0 ).blending );
	EXPECT_NEAR( activity.Get( IMMEDIATE, 1.0 ).fade, 1.0, EPSILON );

	// Taking the transition again restarts the fade
	Update( MakeState( 2, IMMEDIATE ), 1.0 + QUARTER_FADE );
	EXPECT_NEAR( activity.Get( IMMEDIATE, 1.0 + QUARTER_FADE ).fade, 1.0, EPSILON );
	Update( MakeState( 2, IMMEDIATE ), 1.0 + QUARTER_FADE * 2 );
	EXPECT_NEAR( activity.Get( IMMEDIATE, 1.0 + QUARTER_FADE * 2 ).fade, 0.75, EPSILON );
}

TEST_F( TransitionActivityFixture, TransitionsTakenBeforeTrackingStartsAreNotShown )
{
	Update( MakeState( 1, IMMEDIATE ), 0.0 );
	EXPECT_EQ( activity.Get( IMMEDIATE, 0.0 ).fade, 0.f ) << "the first update only records the state";

	Update( MakeState( 2, IMMEDIATE ), 1.0, 1 );
	EXPECT_EQ( activity.Get( IMMEDIATE, 1.0 ).fade, 0.f ) << "transitions taken while the preview replays are not shown";

	const auto other = graph.AddNode( cmf::AnimationNodeType::StateMachine );
	const auto otherState = MakeState( 3, IMMEDIATE );
	activity.Update( graph, other, 1, &otherState, SECOND );
	EXPECT_EQ( activity.Get( IMMEDIATE, SECOND ).fade, 0.f ) << "another machine starts over";
}

TEST_F( TransitionActivityFixture, MachinesThatDontContributeAreNotHighlighted )
{
	Update( MakeState(), 0.0 );
	auto state = MakeBlendingState( BLENDED, QUARTER, 1 );
	state.weight = 0.f;
	Update( state, 1.0 );
	EXPECT_FALSE( activity.Get( BLENDED, 1.0 ).blending );

	// The machine contributes again: what happened meanwhile is not shown
	Update( MakeState( 2, IMMEDIATE ), SECOND );
	EXPECT_EQ( activity.Get( IMMEDIATE, SECOND ).fade, 0.f );

	activity.Update( graph, machine, 0, nullptr, THIRD );
	Update( MakeState( 3, IMMEDIATE ), FOURTH );
	EXPECT_EQ( activity.Get( IMMEDIATE, FOURTH ).fade, 0.f ) << "a machine without state isn't tracked";
}

}
