// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"

#include "cmf/animation.h"
#include "cmf/animationnetworkinstance.h"
#include "networktestutils.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace networktest
{
namespace
{

constexpr float EPSILON = 0.0001f;
constexpr float QUARTER = 0.25f;
constexpr float HALF = 0.5f;
constexpr float THREE_QUARTERS = 0.75f;
constexpr float ONE_AND_A_HALF = 1.5f;
constexpr float TRIPLE_SPEED = 3.f;
constexpr float TWO = 2.f;
constexpr uint32_t MOVE_INDEX = 0;
constexpr uint32_t SLOW_INDEX = 2;
constexpr const char* GROUP = "locomotion";
constexpr const char* CHILD_PATH = "networks/child.can";

bool NearlyEqual( const cmf::Transform& a, const cmf::Transform& b )
{
	const auto isNear = []( float x, float y ) { return std::abs( x - y ) < EPSILON; };
	return isNear( a.position.x, b.position.x ) && isNear( a.position.y, b.position.y ) && isNear( a.position.z, b.position.z ) && isNear( a.rotation.x, b.rotation.x ) && isNear( a.rotation.y, b.rotation.y ) && isNear( a.rotation.z, b.rotation.z ) && isNear( a.rotation.w, b.rotation.w ) && isNear( a.scale.x, b.scale.x ) && isNear( a.scale.y, b.scale.y ) && isNear( a.scale.z, b.scale.z );
}

void ExpectPose( const cmf::AnimationNetworkInstance& instance, const cmf::SkeletonPose& expected )
{
	const auto* actual = instance.GetLocalTransforms();
	ASSERT_NE( actual, nullptr );
	ASSERT_EQ( instance.GetBoneCount(), expected.boneTransforms.size() );
	for( uint32_t i = 0; i < instance.GetBoneCount(); ++i )
	{
		EXPECT_TRUE( NearlyEqual( actual[i], expected.boneTransforms[i] ) ) << "bone " << i;
	}
}

void ExpectOk( const cmf::ValidationResult& result )
{
	EXPECT_TRUE( result ) << result.error;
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

bool Contains( const std::vector<std::string>& messages, const std::string& text )
{
	return std::any_of( messages.begin(), messages.end(), [&text]( const std::string& message ) { return message.find( text ) != std::string::npos; } );
}

/** Adds an AnimationSample node in a sync group to a graph. */
cmf::AnimationNodeId AddGroupSample( cmf::AnimationGraphBuilder& graph, const char* animation, cmf::AnimationSyncRole role, const char* group = GROUP )
{
	const auto node = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
	ExpectOk( graph.SetAnimation( node, ASSET_PATH, animation ) );
	ExpectOk( graph.SetSyncGroup( node, group ) );
	ExpectOk( graph.SetSyncRole( node, role ) );
	return node;
}

/** Builds networks with sync groups and evaluates them. The Move animation moves the Child bone along x by its local
* time and lasts 2 seconds, the Slow animation moves the Root bone along z by its local time and lasts 4 seconds, so
* the pose shows the playhead of both. */
struct SyncGroupFixture : public ::testing::Test
{
	TestAsset asset;
	FakeLoader loader;
	cmf::AnimationNetworkBuilder builder{ loader };
	cmf::AnimationGraphBuilder& graph = builder.GetRootGraph();
	cmf::AnimationNodeId output;
	cmf::AnimationNetwork network{ loader };

	SyncGroupFixture()
	{
		loader.AddAsset( ASSET_PATH, &asset.data );
		output = SetUpNetwork( builder );
	}

	uint32_t AddParameter( const char* name, float defaultValue )
	{
		cmf::AnimationParameter parameter;
		parameter.name = name;
		parameter.defaultValue = defaultValue;
		parameter.minValue = -1000.f; // NOLINT(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers): wide test range
		parameter.maxValue = 1000.f; // NOLINT(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers): wide test range
		return builder.AddParameter( parameter );
	}

	static cmf::AnimationNodeId AddParameterNode( cmf::AnimationGraphBuilder& owner, uint32_t parameter )
	{
		const auto node = owner.AddNode( cmf::AnimationNodeType::Parameter );
		ExpectOk( owner.SetParameter( node, parameter ) );
		return node;
	}

	/** Adds a Blend node mixing a and b by a new parameter. */
	cmf::AnimationNodeId AddBlend( cmf::AnimationNodeId a, cmf::AnimationNodeId b, float alpha, const char* parameter = "alpha" )
	{
		const auto blend = graph.AddNode( cmf::AnimationNodeType::Blend );
		ExpectOk( graph.Connect( { a, 0 }, { blend, 0 } ) );
		ExpectOk( graph.Connect( { b, 0 }, { blend, 1 } ) );
		ExpectOk( graph.Connect( { AddParameterNode( graph, AddParameter( parameter, alpha ) ), 0 }, { blend, 2 } ) );
		return blend;
	}

	void LoadNetwork( cmf::AnimationNodeId result )
	{
		ExpectOk( graph.Connect( { result, 0 }, { output, 0 } ) );
		const auto errors = builder.GetErrors();
		EXPECT_TRUE( errors.empty() ) << ( errors.empty() ? "" : errors[0] );
		ExpectOk( network.Load( SaveNetwork( builder ) ) );
		const auto runtimeErrors = network.GetErrors();
		EXPECT_TRUE( network.IsReady() ) << ( runtimeErrors.empty() ? "" : runtimeErrors[0] );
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
		return { cmf::can::NO_INDEX, cmf::can::NO_INDEX };
	}

	[[nodiscard]] bool IsLeader( cmf::AnimationNetworkInstance& instance, cmf::AnimationNodeId node ) const
	{
		const auto [g, n] = Locate( graph, node );
		return instance.GetDebugView().IsSyncLeader( g, n );
	}

	[[nodiscard]] cmf::SkeletonPose RestPose() const
	{
		cmf::SkeletonPose pose;
		cmf::RestPose( pose, asset.data.skeletons[0] );
		return pose;
	}

	[[nodiscard]] cmf::SkeletonPose Sample( uint32_t animation, float time ) const
	{
		auto pose = RestPose();
		const auto& data = asset.data.animations[animation];
		cmf::SampleAnimation( pose, data, data.curves, time );
		return pose;
	}

	[[nodiscard]] cmf::SkeletonPose Blend( uint32_t animationA, float timeA, uint32_t animationB, float timeB, float alpha ) const
	{
		cmf::SkeletonPose result;
		cmf::BlendPoses( result, Sample( animationA, timeA ), Sample( animationB, timeB ), alpha );
		return result;
	}
};

}

// Leader selection and phase matching

TEST_F( SyncGroupFixture, FollowersMatchThePhaseOfTheLeader )
{
	const auto move = AddGroupSample( graph, MOVE_ANIMATION, cmf::AnimationSyncRole::WeightedLeader );
	const auto slow = AddGroupSample( graph, SLOW_ANIMATION, cmf::AnimationSyncRole::Follower );
	// The speed of followers is ignored
	ExpectOk( graph.SetInputConstant( { slow, 2 }, TRIPLE_SPEED ) );
	LoadNetwork( AddBlend( move, slow, THREE_QUARTERS ) );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_TRUE( IsLeader( instance, move ) );
	EXPECT_FALSE( IsLeader( instance, slow ) );
	// Move is a quarter through its 2 seconds, so Slow is a quarter through its 4 seconds
	ExpectPose( instance, Blend( MOVE_INDEX, HALF, SLOW_INDEX, 1.f, THREE_QUARTERS ) );

	instance.Update( ONE_AND_A_HALF );
	ASSERT_TRUE( instance.Evaluate() );
	// Move wrapped around to the start, and so did Slow
	ExpectPose( instance, Blend( MOVE_INDEX, 0.f, SLOW_INDEX, 0.f, THREE_QUARTERS ) );
}

TEST_F( SyncGroupFixture, TheWeightedLeaderWithTheLargestWeightLeads )
{
	const auto move = AddGroupSample( graph, MOVE_ANIMATION, cmf::AnimationSyncRole::WeightedLeader );
	const auto slow = AddGroupSample( graph, SLOW_ANIMATION, cmf::AnimationSyncRole::WeightedLeader );
	LoadNetwork( AddBlend( move, slow, QUARTER ) );

	cmf::AnimationNetworkInstance instance( network );
	const auto alpha = instance.FindParameter( "alpha" );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_TRUE( IsLeader( instance, move ) );
	ExpectPose( instance, Blend( MOVE_INDEX, HALF, SLOW_INDEX, 1.f, QUARTER ) );

	// Slow takes over and continues at its own speed from the shared phase
	instance.SetParameter( alpha, THREE_QUARTERS );
	instance.Update( 1.f );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_TRUE( IsLeader( instance, slow ) );
	EXPECT_FALSE( IsLeader( instance, move ) );
	ExpectPose( instance, Blend( MOVE_INDEX, 1.f, SLOW_INDEX, TWO, THREE_QUARTERS ) );
}

TEST_F( SyncGroupFixture, ALeaderLeadsWhateverItsWeight )
{
	const auto move = AddGroupSample( graph, MOVE_ANIMATION, cmf::AnimationSyncRole::Leader );
	const auto slow = AddGroupSample( graph, SLOW_ANIMATION, cmf::AnimationSyncRole::WeightedLeader );
	LoadNetwork( AddBlend( move, slow, THREE_QUARTERS ) );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_TRUE( IsLeader( instance, move ) );
	ExpectPose( instance, Blend( MOVE_INDEX, HALF, SLOW_INDEX, 1.f, THREE_QUARTERS ) );
}

TEST_F( SyncGroupFixture, TiesHaveASingleLeader )
{
	const auto move = AddGroupSample( graph, MOVE_ANIMATION, cmf::AnimationSyncRole::WeightedLeader );
	const auto slow = AddGroupSample( graph, SLOW_ANIMATION, cmf::AnimationSyncRole::WeightedLeader );
	ExpectOk( graph.SetInputConstant( { slow, 2 }, TRIPLE_SPEED ) );
	LoadNetwork( AddBlend( move, slow, HALF ) );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_NE( IsLeader( instance, move ), IsLeader( instance, slow ) );
	if( IsLeader( instance, move ) )
	{
		ExpectPose( instance, Blend( MOVE_INDEX, HALF, SLOW_INDEX, 1.f, HALF ) );
	}
	else
	{
		ExpectPose( instance, Blend( MOVE_INDEX, THREE_QUARTERS, SLOW_INDEX, ONE_AND_A_HALF, HALF ) );
	}
}

TEST_F( SyncGroupFixture, InactiveMembersFollowAndInactiveLeadersDontLead )
{
	// Slow is a Leader but has weight 0, so the Follower leads; Slow stays in phase while it isn't used
	const auto move = AddGroupSample( graph, MOVE_ANIMATION, cmf::AnimationSyncRole::Follower );
	const auto slow = AddGroupSample( graph, SLOW_ANIMATION, cmf::AnimationSyncRole::Leader );
	LoadNetwork( AddBlend( move, slow, 0.f ) );

	cmf::AnimationNetworkInstance instance( network );
	const auto alpha = instance.FindParameter( "alpha" );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_TRUE( IsLeader( instance, move ) );
	ExpectPose( instance, Sample( MOVE_INDEX, HALF ) );

	instance.SetParameter( alpha, HALF );
	instance.Update( 0.f );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_TRUE( IsLeader( instance, slow ) );
	ExpectPose( instance, Blend( MOVE_INDEX, HALF, SLOW_INDEX, 1.f, HALF ) );
}

TEST_F( SyncGroupFixture, GroupsWithoutActiveMembersPlayFreely )
{
	const auto selector = AddParameter( "selector", TWO );
	const auto move = AddGroupSample( graph, MOVE_ANIMATION, cmf::AnimationSyncRole::WeightedLeader );
	const auto slow = AddGroupSample( graph, SLOW_ANIMATION, cmf::AnimationSyncRole::WeightedLeader );
	const auto switchNode = graph.AddNode( cmf::AnimationNodeType::Switch );
	ExpectOk( graph.SetPoseInputCount( switchNode, 3 ) );
	ExpectOk( graph.Connect( { AddParameterNode( graph, selector ), 0 }, { switchNode, 0 } ) );
	ExpectOk( graph.Connect( { move, 0 }, { switchNode, 1 } ) );
	ExpectOk( graph.Connect( { slow, 0 }, { switchNode, 2 } ) );
	ExpectOk( graph.Connect( { graph.AddNode( cmf::AnimationNodeType::RestPose ), 0 }, { switchNode, 3 } ) );
	LoadNetwork( switchNode );

	cmf::AnimationNetworkInstance instance( network );
	const auto selectorIndex = instance.FindParameter( "selector" );
	instance.Update( 1.f );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_FALSE( IsLeader( instance, move ) );
	EXPECT_FALSE( IsLeader( instance, slow ) );

	// Both played at their own speed; once Move is active, Slow takes its phase
	instance.SetParameter( selectorIndex, 0.f );
	instance.Update( 0.f );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPose( instance, Sample( MOVE_INDEX, 1.f ) );
	instance.SetParameter( selectorIndex, 1.f );
	instance.Update( 0.f );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPose( instance, Sample( SLOW_INDEX, TWO ) );
}

TEST_F( SyncGroupFixture, SamplesWithoutAGroupAreNotSynchronized )
{
	const auto move = AddGroupSample( graph, MOVE_ANIMATION, cmf::AnimationSyncRole::WeightedLeader );
	const auto slow = AddGroupSample( graph, SLOW_ANIMATION, cmf::AnimationSyncRole::Follower, "" );
	LoadNetwork( AddBlend( move, slow, HALF ) );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_FALSE( IsLeader( instance, slow ) );
	ExpectPose( instance, Blend( MOVE_INDEX, HALF, SLOW_INDEX, HALF, HALF ) );
}

TEST_F( SyncGroupFixture, TheBaseOfAnAdditiveBlendDoesntLead )
{
	const auto move = AddGroupSample( graph, MOVE_ANIMATION, cmf::AnimationSyncRole::Follower );
	const auto slow = AddGroupSample( graph, SLOW_ANIMATION, cmf::AnimationSyncRole::Leader );
	const auto additive = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend );
	ExpectOk( graph.Connect( { move, 0 }, { additive, 0 } ) );
	ExpectOk( graph.Connect( { slow, 0 }, { additive, 1 } ) );
	const auto lift = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
	ExpectOk( graph.SetAnimation( lift, ASSET_PATH, LIFT_ANIMATION ) );
	ExpectOk( graph.Connect( { lift, 0 }, { additive, 2 } ) );
	ExpectOk( graph.SetInputConstant( { additive, 3 }, 1.f ) );
	LoadNetwork( additive );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_TRUE( IsLeader( instance, move ) );
	EXPECT_FALSE( IsLeader( instance, slow ) );
}

TEST_F( SyncGroupFixture, SamplesDrivenByTheirTimeInputLeadButNeverFollow )
{
	const auto time = AddParameter( "time", 1.f );
	const auto move = AddGroupSample( graph, MOVE_ANIMATION, cmf::AnimationSyncRole::Leader );
	ExpectOk( graph.Connect( { AddParameterNode( graph, time ), 0 }, { move, 0 } ) );
	const auto slow = AddGroupSample( graph, SLOW_ANIMATION, cmf::AnimationSyncRole::WeightedLeader );
	LoadNetwork( AddBlend( move, slow, HALF ) );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_TRUE( IsLeader( instance, move ) );
	ExpectPose( instance, Blend( MOVE_INDEX, 1.f, SLOW_INDEX, TWO, HALF ) );

	// Without the Leader role, Slow leads and the time driven sample keeps its time
	ExpectOk( graph.SetSyncRole( move, cmf::AnimationSyncRole::Follower ) );
	ExpectOk( network.Load( SaveNetwork( builder ) ) );
	cmf::AnimationNetworkInstance follower( network );
	follower.Update( HALF );
	ASSERT_TRUE( follower.Evaluate() );
	EXPECT_TRUE( IsLeader( follower, slow ) );
	ExpectPose( follower, Blend( MOVE_INDEX, 1.f, SLOW_INDEX, HALF, HALF ) );
}

TEST_F( SyncGroupFixture, SamplesEnteringAStateTakeThePhaseOfTheGroup )
{
	AddParameter( "go", 0.f );
	const auto machine = graph.AddNode( cmf::AnimationNodeType::StateMachine );
	cmf::AnimationNodeId walk;
	cmf::AnimationNodeId run;
	for( const auto& [name, animation, node] : { std::make_tuple( "Walk", MOVE_ANIMATION, &walk ), std::make_tuple( "Run", SLOW_ANIMATION, &run ) } )
	{
		const auto state = graph.AddState( machine, name );
		auto& stateGraph = *graph.GetStateGraph( machine, state );
		*node = AddGroupSample( stateGraph, animation, cmf::AnimationSyncRole::WeightedLeader );
		ExpectOk( stateGraph.Connect( { *node, 0 }, { stateGraph.AddNode( cmf::AnimationNodeType::Output ), 0 } ) );
	}
	cmf::AnimationTransition transition;
	transition.fromState = 0;
	transition.toState = 1;
	transition.expression = "go";
	transition.duration = 1.f;
	EXPECT_NE( graph.AddTransition( machine, transition ), cmf::AnimationGraphBuilder::INVALID_INDEX );
	LoadNetwork( machine );

	cmf::AnimationNetworkInstance instance( network );
	// The first update enters the start state, which restarts Walk
	instance.Update( 0.f );
	instance.Update( HALF );
	instance.SetParameter( instance.FindParameter( "go" ), 1.f );
	// Entering Run restarts Slow, which then takes the phase of Walk instead of starting from 0
	instance.Update( QUARTER );
	instance.Update( QUARTER );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPose( instance, Blend( MOVE_INDEX, 1.f, SLOW_INDEX, TWO, QUARTER ) );
}

TEST_F( SyncGroupFixture, NonLoopingFollowersFinishWithTheLeader )
{
	// The state machine plays non-looping Slow until it finishes; Move, a looping Leader outside the machine, sets the
	// phase, so Slow finishes after the 2 seconds of Move instead of its own 4 seconds
	const auto machine = graph.AddNode( cmf::AnimationNodeType::StateMachine );
	const auto playState = graph.AddState( machine, "Play" );
	auto& playGraph = *graph.GetStateGraph( machine, playState );
	const auto slow = AddGroupSample( playGraph, SLOW_ANIMATION, cmf::AnimationSyncRole::Follower );
	ExpectOk( playGraph.SetInputConstant( { slow, 1 }, 0.f ) );
	ExpectOk( playGraph.Connect( { slow, 0 }, { playGraph.AddNode( cmf::AnimationNodeType::Output ), 0 } ) );
	const auto restState = graph.AddState( machine, "Rest" );
	auto& restGraph = *graph.GetStateGraph( machine, restState );
	ExpectOk( restGraph.Connect( { restGraph.AddNode( cmf::AnimationNodeType::RestPose ), 0 }, { restGraph.AddNode( cmf::AnimationNodeType::Output ), 0 } ) );
	cmf::AnimationTransition transition;
	transition.fromState = playState;
	transition.toState = restState;
	transition.condition = cmf::AnimationTransitionCondition::AnimationFinished;
	EXPECT_NE( graph.AddTransition( machine, transition ), cmf::AnimationGraphBuilder::INVALID_INDEX );
	const auto move = AddGroupSample( graph, MOVE_ANIMATION, cmf::AnimationSyncRole::Leader );
	LoadNetwork( AddBlend( machine, move, HALF ) );

	cmf::AnimationNetworkInstance instance( network );
	const auto [machineGraph, machineNode] = Locate( graph, machine );
	instance.Update( 1.f );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPose( instance, Blend( SLOW_INDEX, TWO, MOVE_INDEX, 1.f, HALF ) );
	instance.Update( 1.f );
	ASSERT_TRUE( instance.Evaluate() );
	// Move looped, Slow stopped at its end
	ExpectPose( instance, Blend( SLOW_INDEX, SLOW_DURATION, MOVE_INDEX, 0.f, HALF ) );
	EXPECT_EQ( instance.GetDebugView().GetCurrentState( machineGraph, machineNode ), playState );
	instance.Update( QUARTER );
	EXPECT_EQ( instance.GetDebugView().GetCurrentState( machineGraph, machineNode ), restState );
}

TEST_F( SyncGroupFixture, GroupsSpanReferencedNetworks )
{
	cmf::AnimationNetworkBuilder child( loader );
	const auto childOutput = SetUpNetwork( child );
	auto& childGraph = child.GetRootGraph();
	ExpectOk( childGraph.Connect( { AddGroupSample( childGraph, SLOW_ANIMATION, cmf::AnimationSyncRole::Follower ), 0 }, { childOutput, 0 } ) );
	loader.AddNetwork( CHILD_PATH, SaveNetwork( child ) );

	const auto reference = graph.AddNode( cmf::AnimationNodeType::NetworkReference );
	ExpectOk( graph.SetNetworkReference( reference, CHILD_PATH ) );
	const auto move = AddGroupSample( graph, MOVE_ANIMATION, cmf::AnimationSyncRole::WeightedLeader );
	LoadNetwork( AddBlend( move, reference, THREE_QUARTERS ) );
	EXPECT_FALSE( Contains( builder.GetWarnings(), "Sync group" ) );
	EXPECT_FALSE( Contains( network.GetWarnings(), "Sync group" ) );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_TRUE( IsLeader( instance, move ) );
	ExpectPose( instance, Blend( MOVE_INDEX, HALF, SLOW_INDEX, 1.f, THREE_QUARTERS ) );
}

// Builder and validation

TEST_F( SyncGroupFixture, SyncSettingsAreSavedAndValidated )
{
	const auto move = AddGroupSample( graph, MOVE_ANIMATION, cmf::AnimationSyncRole::Leader );
	const auto* settings = graph.GetSettings<cmf::AnimationSampleSettings>( move );
	ASSERT_NE( settings, nullptr );
	EXPECT_EQ( settings->syncGroup, GROUP );
	EXPECT_EQ( settings->syncRole, cmf::AnimationSyncRole::Leader );
	EXPECT_FALSE( graph.SetSyncRole( move, static_cast<cmf::AnimationSyncRole>( 3 ) ) ); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange): tests that invalid roles are rejected
	EXPECT_EQ( settings->syncRole, cmf::AnimationSyncRole::Leader );
	EXPECT_FALSE( graph.SetSyncGroup( graph.AddNode( cmf::AnimationNodeType::RestPose ), GROUP ) );

	LoadNetwork( move );
	auto file = SaveNetwork( builder );
	const auto& data = GetNetworkData( file );
	const auto [g, n] = Locate( graph, move );
	const auto& node = data.graphs[g].nodes[n];
	const auto& saved = data.graphs[g].animationSampleNodes[node.dataIndex];
	EXPECT_EQ( cmf::ToStdStringView( saved.syncGroup ), GROUP );
	EXPECT_EQ( saved.syncRole, cmf::can::SyncRole::Leader );
}

TEST_F( SyncGroupFixture, SuspiciousGroupsAreReported )
{
	const auto time = AddParameter( "time", 0.f );
	const auto single = AddGroupSample( graph, MOVE_ANIMATION, cmf::AnimationSyncRole::WeightedLeader, "single" );
	const auto followerA = AddGroupSample( graph, MOVE_ANIMATION, cmf::AnimationSyncRole::Follower, "followers" );
	const auto followerB = AddGroupSample( graph, SLOW_ANIMATION, cmf::AnimationSyncRole::Follower, "followers" );
	ExpectOk( graph.Connect( { AddParameterNode( graph, time ), 0 }, { followerB, 0 } ) );
	const auto leaderA = AddGroupSample( graph, MOVE_ANIMATION, cmf::AnimationSyncRole::Leader, "leaders" );
	const auto leaderB = AddGroupSample( graph, SLOW_ANIMATION, cmf::AnimationSyncRole::Leader, "leaders" );
	const auto blend = AddBlend( AddBlend( single, followerA, HALF, "a" ), AddBlend( followerB, AddBlend( leaderA, leaderB, HALF, "b" ), HALF, "c" ), HALF, "d" );
	LoadNetwork( blend );

	for( const auto& warnings : { builder.GetWarnings(), network.GetWarnings() } )
	{
		EXPECT_TRUE( Contains( warnings, "Sync group 'single' has a single animation" ) );
		EXPECT_TRUE( Contains( warnings, "Sync group 'followers' has only Followers" ) );
		EXPECT_TRUE( Contains( warnings, "the Follower never follows sync group 'followers'" ) );
		// Several Leaders are fine as long as only one of them is active at a time
		EXPECT_FALSE( Contains( warnings, "'leaders'" ) );
	}
}

TEST_F( SyncGroupFixture, FilesWithInvalidSyncRolesAreRejected )
{
	LoadNetwork( AddGroupSample( graph, MOVE_ANIMATION, cmf::AnimationSyncRole::WeightedLeader ) );
	auto file = SaveNetwork( builder );
	GetNetworkData( file ).graphs[0].animationSampleNodes[0].syncRole = static_cast<cmf::can::SyncRole>( 3 ); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange): tests that invalid roles are rejected
	UpdateCrc( file );
	EXPECT_EQ( network.Load( file ).error, "Graph 0 node 1: invalid sync role" );
}

}
