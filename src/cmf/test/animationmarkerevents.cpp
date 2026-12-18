// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"

#include "networktestutils.h"

#include "cmf/animationnetworkinstance.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace networktest
{
namespace
{

// NOLINTBEGIN(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers): marker times and update steps are arbitrary test values

constexpr const char* CAM_PATH = "markers/move.cam";
constexpr float EPSILON = 1e-5f;

using Log = std::vector<std::string>;

void ExpectOk( const cmf::ValidationResult& result )
{
	EXPECT_TRUE( result ) << result.error;
}

struct TestMarker
{
	const char* name;
	float time;
};

struct TestRange
{
	const char* name;
	float beginTime;
	float endTime;
};

/** Returns a CAM file for the Move animation (2 seconds long) with markers and ranges in one track. The file also has
* markers for the Lift animation, which no test plays from it, so they must never be reported. */
std::vector<uint8_t> MakeCam( const std::vector<TestMarker>& markers, const std::vector<TestRange>& ranges )
{
	cmf::MemoryAllocator allocator;
	cmf::cam::MarkerFile file;
	file.cmfPath = allocator.AllocateString( ASSET_PATH );
	cmf::cam::AnimationMarkers move;
	move.animationName = allocator.AllocateString( MOVE_ANIMATION );
	cmf::cam::Track track;
	track.name = allocator.AllocateString( "Track" );
	for( const auto& marker : markers )
	{
		cmf::cam::Marker data;
		data.name = allocator.AllocateString( marker.name );
		data.time = marker.time;
		data.stringArgument = allocator.AllocateString( "argument" );
		data.numericArgument = 7.f;
		cmf::Modify( track.markers, allocator ).push_back( data );
	}
	for( const auto& range : ranges )
	{
		cmf::cam::MarkerRange data;
		data.name = allocator.AllocateString( range.name );
		data.beginTime = range.beginTime;
		data.endTime = range.endTime;
		cmf::Modify( track.ranges, allocator ).push_back( data );
	}
	cmf::Modify( move.tracks, allocator ).push_back( track );
	cmf::Modify( file.animations, allocator ).push_back( move );

	cmf::cam::AnimationMarkers lift;
	lift.animationName = allocator.AllocateString( LIFT_ANIMATION );
	cmf::cam::Track liftTrack;
	liftTrack.name = allocator.AllocateString( "Track" );
	cmf::cam::Marker liftMarker;
	liftMarker.name = allocator.AllocateString( "LiftOnly" );
	cmf::Modify( liftTrack.markers, allocator ).push_back( liftMarker );
	cmf::cam::MarkerRange liftRange;
	liftRange.name = allocator.AllocateString( "LiftOnly" );
	liftRange.endTime = 1.f;
	cmf::Modify( liftTrack.ranges, allocator ).push_back( liftRange );
	cmf::Modify( lift.tracks, allocator ).push_back( liftTrack );
	cmf::Modify( file.animations, allocator ).push_back( lift );

	std::vector<uint8_t> result;
	ExpectOk( cmf::SaveAnimationMarkers( file, result ) );
	return result;
}

/** Builds networks playing the Move animation with markers, and records the events of an instance: marker names,
* "+name" for range begins and "-name" for range ends. */
struct EventFixture : public ::testing::Test
{
	TestAsset asset;
	FakeLoader loader;
	cmf::AnimationNetworkBuilder builder{ loader };
	cmf::AnimationGraphBuilder& graph = builder.GetRootGraph();
	cmf::AnimationNodeId output;
	cmf::AnimationNetwork network{ loader };
	std::unique_ptr<cmf::AnimationNetworkInstance> instance;
	Log log;
	/** Weights of the marker events, in log order. */
	std::vector<float> weights;
	std::vector<cmf::AnimationMarkerEvent> markerEvents;
	std::vector<cmf::AnimationMarkerRangeEvent> rangeEvents;

	EventFixture()
	{
		loader.AddAsset( ASSET_PATH, &asset.data );
		output = SetUpNetwork( builder );
	}

	void SetMarkers( const std::vector<TestMarker>& markers, const std::vector<TestRange>& ranges = {} )
	{
		loader.AddCam( CAM_PATH, MakeCam( markers, ranges ) );
	}

	/** Adds an AnimationSample node playing the CAM file. */
	static cmf::AnimationNodeId AddSample( cmf::AnimationGraphBuilder& target, bool loop = true, float speed = 1.f )
	{
		const auto sample = target.AddNode( cmf::AnimationNodeType::AnimationSample );
		ExpectOk( target.SetAnimation( sample, CAM_PATH, MOVE_ANIMATION ) );
		ExpectOk( target.SetInputConstant( { sample, 1 }, loop ? 1.f : 0.f ) );
		ExpectOk( target.SetInputConstant( { sample, 2 }, speed ) );
		return sample;
	}

	cmf::AnimationNodeId AddSample( bool loop = true, float speed = 1.f )
	{
		return AddSample( graph, loop, speed );
	}

	cmf::AnimationNodeId AddParameterNode( const char* name, float defaultValue )
	{
		cmf::AnimationParameter parameter;
		parameter.name = name;
		parameter.defaultValue = defaultValue;
		parameter.minValue = -100.f;
		parameter.maxValue = 100.f;
		const auto node = graph.AddNode( cmf::AnimationNodeType::Parameter );
		ExpectOk( graph.SetParameter( node, builder.AddParameter( parameter ) ) );
		return node;
	}

	/** Adds a Blend node of two poses whose alpha is the alpha parameter. */
	cmf::AnimationNodeId AddBlend( cmf::AnimationNodeId poseA, cmf::AnimationNodeId poseB, float alpha )
	{
		const auto blend = graph.AddNode( cmf::AnimationNodeType::Blend );
		ExpectOk( graph.Connect( { poseA, 0 }, { blend, 0 } ) );
		ExpectOk( graph.Connect( { poseB, 0 }, { blend, 1 } ) );
		ExpectOk( graph.Connect( { AddParameterNode( "alpha", alpha ), 0 }, { blend, 2 } ) );
		return blend;
	}

	/** Loads the network outputting a node and creates an instance with listeners recording its events. */
	void Start( cmf::AnimationNodeId result )
	{
		ExpectOk( graph.Connect( { result, 0 }, { output, 0 } ) );
		const auto errors = builder.GetErrors();
		EXPECT_TRUE( errors.empty() ) << ( errors.empty() ? "" : errors[0] );
		ExpectOk( network.Load( SaveNetwork( builder ) ) );
		ASSERT_TRUE( network.IsReady() );
		instance = std::make_unique<cmf::AnimationNetworkInstance>( network );
		instance->AddMarkerListener( [this]( const cmf::AnimationMarkerEvent& event ) {
			log.emplace_back( event.name );
			weights.push_back( event.weight );
			markerEvents.push_back( event );
		} );
		instance->AddRangeBeginListener( [this]( const cmf::AnimationMarkerRangeEvent& event ) {
			log.push_back( "+" + std::string( event.name ) );
			rangeEvents.push_back( event );
		} );
		instance->AddRangeEndListener( [this]( const cmf::AnimationMarkerRangeEvent& event ) { log.push_back( "-" + std::string( event.name ) ); } );
	}

	void SetParameter( const char* name, float value ) const
	{
		instance->SetParameter( instance->FindParameter( name ), value );
	}

	/** Updates the instance and returns the events of the update. */
	Log Update( float deltaTime )
	{
		log.clear();
		weights.clear();
		instance->Update( deltaTime );
		return log;
	}
};

TEST_F( EventFixture, PlaybackCrossesMarkers )
{
	SetMarkers( { { "Start", 0.f }, { "Step", 0.5f }, { "Kick", 1.5f } } );
	Start( AddSample() );
	// The first update crosses the markers at the start
	EXPECT_EQ( Update( 0.25f ), Log{ "Start" } );
	EXPECT_EQ( Update( 0.5f ), Log{ "Step" } );
	EXPECT_EQ( Update( 1.f ), Log{ "Kick" } );
	// Looping crosses the marker at the start again
	EXPECT_EQ( Update( 0.5f ), Log{ "Start" } );
	EXPECT_EQ( Update( 0.f ), Log{} );
}

TEST_F( EventFixture, EventsCarryTheMarkerData )
{
	SetMarkers( { { "Step", 0.5f } }, { { "Window", 0.25f, 1.f } } );
	Start( AddSample() );
	EXPECT_EQ( Update( 0.75f ), ( Log{ "+Window", "Step" } ) );
	ASSERT_EQ( markerEvents.size(), 1u );
	const auto& marker = markerEvents[0];
	EXPECT_EQ( marker.stringArgument, "argument" );
	EXPECT_FLOAT_EQ( marker.numericArgument, 7.f );
	EXPECT_FLOAT_EQ( marker.time, 0.5f );
	EXPECT_FLOAT_EQ( marker.weight, 1.f );
	ASSERT_EQ( rangeEvents.size(), 1u );
	EXPECT_FLOAT_EQ( rangeEvents[0].beginTime, 0.25f );
	EXPECT_FLOAT_EQ( rangeEvents[0].endTime, 1.f );
}

TEST_F( EventFixture, MarkersPastTheEndAreClamped )
{
	SetMarkers( { { "Late", 5.f } } );
	Start( AddSample( true ) );
	EXPECT_EQ( Update( 1.f ), Log{} );
	EXPECT_EQ( Update( 1.5f ), Log{ "Late" } );
	EXPECT_FLOAT_EQ( markerEvents.back().time, ANIMATION_DURATION );
}

TEST_F( EventFixture, AnUpdateCanCrossSeveralCycles )
{
	SetMarkers( { { "Start", 0.f }, { "Step", 0.5f }, { "Kick", 1.5f } } );
	Start( AddSample() );
	EXPECT_EQ( Update( 4.5f ), ( Log{ "Start", "Step", "Kick", "Start", "Step", "Kick", "Start", "Step" } ) );
}

TEST_F( EventFixture, ReversePlaybackCrossesMarkersBackwards )
{
	SetMarkers( { { "Start", 0.f }, { "Step", 0.5f }, { "Kick", 1.5f } }, { { "Window", 0.6f, 1.2f } } );
	Start( AddSample( true, -1.f ) );
	EXPECT_EQ( Update( 0.25f ), Log{ "Start" } );
	// 1.75 to 0.25
	EXPECT_EQ( Update( 0.5f ), Log{ "Kick" } );
	EXPECT_EQ( Update( 0.4f ), Log{ "+Window" } );
	EXPECT_EQ( Update( 0.6f ), ( Log{ "-Window", "Step" } ) );
}

TEST_F( EventFixture, NonLoopingAnimationsStayInsideTheirLastRange )
{
	SetMarkers( { { "End", 2.f } }, { { "Tail", 1.5f, 2.f } } );
	Start( AddSample( false ) );
	EXPECT_EQ( Update( 1.6f ), Log{ "+Tail" } );
	EXPECT_EQ( Update( 1.f ), Log{ "End" } );
	EXPECT_EQ( Update( 1.f ), Log{} );
}

TEST_F( EventFixture, RangesBeginAndEndWithPlayback )
{
	SetMarkers( {}, { { "Window", 0.6f, 1.2f }, { "Instant", 1.f, 1.f } } );
	Start( AddSample() );
	EXPECT_EQ( Update( 0.5f ), Log{} );
	EXPECT_EQ( Update( 0.4f ), Log{ "+Window" } );
	// A range of no length begins and ends when it is crossed
	EXPECT_EQ( Update( 0.4f ), ( Log{ "+Instant", "-Instant", "-Window" } ) );
	// Looping enters the range again: 1.3 to 0.8 in the next cycle
	EXPECT_EQ( Update( 1.5f ), Log{ "+Window" } );
}

TEST_F( EventFixture, ARangeCoveringTheAnimationDoesNotEndWhenItLoops )
{
	SetMarkers( {}, { { "All", 0.f, 2.f } } );
	Start( AddSample() );
	EXPECT_EQ( Update( 0.5f ), Log{ "+All" } );
	EXPECT_EQ( Update( 3.f ), Log{} );
	log.clear();
	instance->EndAllRanges();
	EXPECT_EQ( log, Log{ "-All" } );
	// Active animations begin their ranges again
	EXPECT_EQ( Update( 0.1f ), Log{ "+All" } );
}

TEST_F( EventFixture, AnimationsWithoutWeightReportNothing )
{
	SetMarkers( { { "Step", 0.5f }, { "Late", 0.85f } }, { { "Window", 0.6f, 1.2f } } );
	const auto rest = graph.AddNode( cmf::AnimationNodeType::RestPose );
	Start( AddBlend( rest, AddSample(), 1.f ) );
	EXPECT_EQ( Update( 0.7f ), ( Log{ "Step", "+Window" } ) );
	SetParameter( "alpha", 0.f );
	EXPECT_EQ( Update( 0.1f ), Log{ "-Window" } );
	// Becoming active inside a range begins it, but crosses no markers
	SetParameter( "alpha", 1.f );
	EXPECT_EQ( Update( 0.1f ), Log{ "+Window" } );
	SetParameter( "alpha", 0.25f );
	EXPECT_EQ( Update( 1.f ), Log{ "-Window" } );
	EXPECT_EQ( Update( 0.6f ), Log{ "Step" } );
	ASSERT_EQ( weights.size(), 1u );
	EXPECT_NEAR( weights[0], 0.25f, EPSILON );
}

TEST_F( EventFixture, SharedMarkersAndRangesAreMerged )
{
	SetMarkers( { { "Step", 0.5f } }, { { "Window", 0.6f, 1.2f } } );
	Start( AddBlend( AddSample(), AddSample(), 0.5f ) );
	EXPECT_EQ( Update( 0.7f ), ( Log{ "Step", "+Window" } ) );
	ASSERT_EQ( weights.size(), 1u );
	EXPECT_NEAR( weights[0], 1.f, EPSILON );
	// The second animation is still inside the range
	SetParameter( "alpha", 1.f );
	EXPECT_EQ( Update( 0.1f ), Log{} );
	SetParameter( "alpha", 0.5f );
	EXPECT_EQ( Update( 0.1f ), Log{} );
	// Both leave it
	EXPECT_EQ( Update( 0.5f ), Log{ "-Window" } );
	// Animations that take turns end the range: one leaves at the start of the update, the other enters at its end
	EXPECT_EQ( Update( 1.3f ), ( Log{ "Step", "+Window" } ) );
	SetParameter( "alpha", 1.f );
	EXPECT_EQ( Update( 0.f ), Log{} );
	SetParameter( "alpha", 0.f );
	EXPECT_EQ( Update( 0.f ), ( Log{ "-Window", "+Window" } ) );
}

TEST_F( EventFixture, AdditiveBasesReportNothing )
{
	SetMarkers( { { "Step", 0.5f } } );
	const auto additive = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend );
	ExpectOk( graph.Connect( { graph.AddNode( cmf::AnimationNodeType::RestPose ), 0 }, { additive, 0 } ) );
	ExpectOk( graph.Connect( { AddSample(), 0 }, { additive, 1 } ) );
	ExpectOk( graph.Connect( { graph.AddNode( cmf::AnimationNodeType::RestPose ), 0 }, { additive, 2 } ) );
	Start( additive );
	EXPECT_EQ( Update( 1.f ), Log{} );
}

TEST_F( EventFixture, AdditiveAnimationsReportTheirMarkers )
{
	SetMarkers( { { "Step", 0.5f } } );
	const auto additive = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend );
	ExpectOk( graph.Connect( { graph.AddNode( cmf::AnimationNodeType::RestPose ), 0 }, { additive, 0 } ) );
	ExpectOk( graph.Connect( { graph.AddNode( cmf::AnimationNodeType::RestPose ), 0 }, { additive, 1 } ) );
	ExpectOk( graph.Connect( { AddSample(), 0 }, { additive, 2 } ) );
	Start( additive );
	EXPECT_EQ( Update( 1.f ), Log{ "Step" } );
}

TEST_F( EventFixture, EnteringAStateRestartsItsMarkers )
{
	SetMarkers( { { "Start", 0.f }, { "Step", 0.5f } }, { { "Window", 0.6f, 1.2f } } );
	cmf::AnimationParameter go;
	go.name = "go";
	go.maxValue = 1.f;
	builder.AddParameter( go );
	const auto machine = graph.AddNode( cmf::AnimationNodeType::StateMachine );
	const auto a = graph.AddState( machine, "A" );
	auto& graphA = *graph.GetStateGraph( machine, a );
	ExpectOk( graphA.Connect( { AddSample( graphA ), 0 }, { graphA.AddNode( cmf::AnimationNodeType::Output ), 0 } ) );
	const auto b = graph.AddState( machine, "B" );
	auto& graphB = *graph.GetStateGraph( machine, b );
	ExpectOk( graphB.Connect( { graphB.AddNode( cmf::AnimationNodeType::RestPose ), 0 }, { graphB.AddNode( cmf::AnimationNodeType::Output ), 0 } ) );
	cmf::AnimationTransition toB;
	toB.fromState = a;
	toB.toState = b;
	toB.expression = "go > 0.5";
	graph.AddTransition( machine, toB );
	cmf::AnimationTransition toA;
	toA.fromState = b;
	toA.toState = a;
	toA.expression = "go < 0.5";
	graph.AddTransition( machine, toA );
	Start( machine );

	// The machine enters its start state in the first update, which restarts the animation at 0
	EXPECT_EQ( Update( 0.7f ), Log{ "Start" } );
	EXPECT_EQ( Update( 0.7f ), ( Log{ "Step", "+Window" } ) );
	SetParameter( "go", 1.f );
	EXPECT_EQ( Update( 0.1f ), Log{ "-Window" } );
	SetParameter( "go", 0.f );
	// The animation restarts at 0
	EXPECT_EQ( Update( 0.1f ), Log{ "Start" } );
	EXPECT_EQ( Update( 0.6f ), ( Log{ "Step", "+Window" } ) );
}

TEST_F( EventFixture, SyncGroupFollowersCrossMarkers )
{
	SetMarkers( { { "Start", 0.f }, { "Kick", 1.5f } } );
	const auto leader = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
	ExpectOk( graph.SetAnimation( leader, ASSET_PATH, SLOW_ANIMATION ) );
	ExpectOk( graph.SetSyncGroup( leader, "Walk" ) );
	ExpectOk( graph.SetSyncRole( leader, cmf::AnimationSyncRole::Leader ) );
	const auto follower = AddSample();
	ExpectOk( graph.SetSyncGroup( follower, "Walk" ) );
	ExpectOk( graph.SetSyncRole( follower, cmf::AnimationSyncRole::Follower ) );
	Start( AddBlend( leader, follower, 0.5f ) );
	// The leader lasts 4 seconds, so the follower moves at half speed
	EXPECT_EQ( Update( 1.f ), Log{ "Start" } );
	EXPECT_EQ( Update( 2.f ), Log{ "Kick" } );
	EXPECT_EQ( Update( 1.f ), Log{ "Start" } );
}

TEST_F( EventFixture, TimeInputsCrossMarkers )
{
	SetMarkers( { { "Start", 0.f }, { "Step", 0.5f }, { "Kick", 1.5f } } );
	const auto sample = AddSample();
	ExpectOk( graph.Connect( { AddParameterNode( "t", 0.6f ), 0 }, { sample, 0 } ) );
	Start( sample );
	EXPECT_EQ( Update( 0.f ), ( Log{ "Start", "Step" } ) );
	SetParameter( "t", 1.4f );
	EXPECT_EQ( Update( 0.f ), Log{} );
	// A jump by more than half the animation is a wrap
	SetParameter( "t", 0.1f );
	EXPECT_EQ( Update( 0.f ), ( Log{ "Kick", "Start" } ) );
}

TEST_F( EventFixture, BlendSpaceAnimationsReportMarkers )
{
	SetMarkers( { { "Step", 0.5f } } );
	const auto blend = graph.AddNode( cmf::AnimationNodeType::Blend1D );
	cmf::AnimationBlend1DSettings settings;
	settings.entries = { { CAM_PATH, MOVE_ANIMATION, 0.f }, { ASSET_PATH, LIFT_ANIMATION, 1.f } };
	ExpectOk( graph.SetBlend1D( blend, settings ) );
	Start( blend );
	EXPECT_EQ( Update( 1.f ), Log{ "Step" } );
}

TEST_F( EventFixture, SamplesOfTheFirstAnimationReportItsMarkers )
{
	// An empty animation name plays the first animation of the file, Move, with its markers
	SetMarkers( { { "Step", 0.5f } } );
	const auto sample = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
	ExpectOk( graph.SetAnimation( sample, CAM_PATH, "" ) );
	Start( sample );
	EXPECT_EQ( Update( 1.f ), Log{ "Step" } );
}

TEST_F( EventFixture, BlendSpaceAnimationsOfTheFirstAnimationReportItsMarkers )
{
	SetMarkers( { { "Step", 0.5f } } );
	const auto blend = graph.AddNode( cmf::AnimationNodeType::Blend1D );
	cmf::AnimationBlend1DSettings settings;
	settings.entries = { { CAM_PATH, "", 0.f }, { ASSET_PATH, LIFT_ANIMATION, 1.f } };
	ExpectOk( graph.SetBlend1D( blend, settings ) );
	Start( blend );
	EXPECT_EQ( Update( 1.f ), Log{ "Step" } );
}

TEST_F( EventFixture, ListenersCanBeRemovedWhileTheyAreCalled )
{
	SetMarkers( { { "Start", 0.f }, { "Step", 0.5f } } );
	Start( AddSample() );
	std::vector<bool> removals;
	cmf::AnimationNetworkInstance::ListenerId id = 0;
	id = instance->AddMarkerListener( [this, &removals, &id]( const cmf::AnimationMarkerEvent& /*event*/ ) { removals.push_back( instance->RemoveMarkerListener( id ) ); } );
	EXPECT_EQ( Update( 1.f ), ( Log{ "Start", "Step" } ) );
	// Called once
	EXPECT_EQ( removals, std::vector<bool>{ true } );
	EXPECT_FALSE( instance->RemoveMarkerListener( id ) );
	// Identifiers of other kinds of listeners don't match
	const auto rangeId = instance->AddRangeEndListener( []( const cmf::AnimationMarkerRangeEvent& /*event*/ ) {} );
	EXPECT_FALSE( instance->RemoveMarkerListener( rangeId ) );
	EXPECT_TRUE( instance->RemoveRangeEndListener( rangeId ) );
}

TEST_F( EventFixture, SampleStatesCanBeQueried )
{
	SetMarkers( { { "Step", 0.5f } } );
	const auto rest = graph.AddNode( cmf::AnimationNodeType::RestPose );
	Start( AddBlend( rest, AddSample(), 0.25f ) );
	const auto& nodes = network.GetData()->graphs[0].nodes;
	const auto sample = static_cast<uint32_t>( std::find_if( nodes.begin(), nodes.end(), []( const cmf::can::Node& node ) { return node.type == cmf::AnimationNodeType::AnimationSample; } ) - nodes.begin() );
	cmf::AnimationNetworkDebugView::SampleState state;
	EXPECT_FALSE( instance->GetDebugView().GetSampleState( 0, sample, state ) ) << "no state before the first update";
	Update( 0.75f );
	ASSERT_TRUE( instance->GetDebugView().GetSampleState( 0, sample, state ) );
	EXPECT_NEAR( state.time, 0.75f, EPSILON );
	EXPECT_NEAR( state.weight, 0.25f, EPSILON );
	EXPECT_FALSE( instance->GetDebugView().GetSampleState( 0, sample == 0 ? 1 : 0, state ) ) << "not an AnimationSample node";
}

TEST_F( EventFixture, NetworksWithoutMarkersReportNothing )
{
	const auto sample = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
	ExpectOk( graph.SetAnimation( sample, ASSET_PATH, MOVE_ANIMATION ) );
	Start( sample );
	EXPECT_EQ( Update( 1.f ), Log{} );
	instance->EndAllRanges();
	EXPECT_TRUE( log.empty() );
}

// NOLINTEND(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)

}
}
