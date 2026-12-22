// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"

#include "networktestutils.h"

#include "cmf/animationnetworkinstance.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace networktest
{
namespace
{

// NOLINTBEGIN(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers): times, weights and update steps are arbitrary test values

constexpr float EPSILON = 1e-4f;
constexpr const char* NODE_NAME = "Action";
constexpr uint32_t MOVE_INDEX = 0;
constexpr uint32_t LIFT_INDEX = 1;
constexpr uint32_t SLOW_INDEX = 2;

using Log = std::vector<std::string>;
using Settings = cmf::AnimationNetworkInstance::RuntimeAnimationSettings;

void ExpectOk( const cmf::ValidationResult& result )
{
	EXPECT_TRUE( result ) << result.error;
}

bool Contains( const std::vector<std::string>& messages, const std::string& text )
{
	return std::any_of( messages.begin(), messages.end(), [&text]( const std::string& message ) { return message.find( text ) != std::string::npos; } );
}

Settings MakeSettings( float blendIn = 0.f, float blendOut = 0.f, bool loop = false, float startTime = 0.f, float speed = 1.f )
{
	Settings settings;
	settings.blendIn = cmf::cam::BlendSettings{ blendIn };
	settings.blendOut = cmf::cam::BlendSettings{ blendOut };
	settings.loop = loop;
	settings.startTime = startTime;
	settings.speed = speed;
	return settings;
}

/** Returns a CAM file with markers, ranges and blend settings for the Move animation. */
std::vector<uint8_t> MakeMoveCam( const cmf::cam::BlendSettings& blendIn = {}, const cmf::cam::BlendSettings& blendOut = {} )
{
	cmf::MemoryAllocator allocator;
	cmf::cam::MarkerFile file;
	file.cmfPath = allocator.AllocateString( ASSET_PATH );
	cmf::cam::AnimationMarkers move;
	move.animationName = allocator.AllocateString( MOVE_ANIMATION );
	cmf::cam::Track track;
	track.name = allocator.AllocateString( "Track" );
	cmf::cam::Marker step;
	step.name = allocator.AllocateString( "Step" );
	step.time = 0.5f;
	cmf::Modify( track.markers, allocator ).push_back( step );
	cmf::cam::MarkerRange window;
	window.name = allocator.AllocateString( "Window" );
	window.beginTime = 0.25f;
	window.endTime = 1.5f;
	cmf::Modify( track.ranges, allocator ).push_back( window );
	cmf::Modify( move.tracks, allocator ).push_back( track );
	move.blendIn = blendIn;
	move.blendOut = blendOut;
	cmf::Modify( file.animations, allocator ).push_back( move );
	std::vector<uint8_t> result;
	ExpectOk( cmf::SaveAnimationMarkers( file, result ) );
	return result;
}

/** Builds networks whose output goes through a RuntimeAnimation node, and plays the animations of the test asset on
* it. */
struct RuntimeAnimationFixture : public ::testing::Test
{
	TestAsset asset;
	FakeLoader loader;
	cmf::AnimationNetworkBuilder builder{ loader };
	cmf::AnimationGraphBuilder& graph = builder.GetRootGraph();
	cmf::AnimationNodeId output;
	cmf::AnimationNetwork network{ loader };
	std::unique_ptr<cmf::AnimationNetworkInstance> instance;
	uint32_t node = cmf::AnimationNetworkInstance::INVALID_RUNTIME_NODE;
	Log log;
	std::vector<float> weights;

	RuntimeAnimationFixture()
	{
		loader.AddAsset( ASSET_PATH, &asset.data );
		output = SetUpNetwork( builder );
	}

	cmf::AnimationNodeId AddRuntimeNode( cmf::AnimationNodeId input, const char* name = NODE_NAME )
	{
		const auto runtime = graph.AddNode( cmf::AnimationNodeType::RuntimeAnimation );
		ExpectOk( graph.SetRuntimeAnimationName( runtime, name ) );
		ExpectOk( graph.Connect( { input, 0 }, { runtime, 0 } ) );
		return runtime;
	}

	cmf::AnimationNodeId AddSample( const char* animation )
	{
		const auto sample = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
		ExpectOk( graph.SetAnimation( sample, ASSET_PATH, animation ) );
		return sample;
	}

	/** Loads the network outputting a node, creates an instance and finds the RuntimeAnimation node. */
	void Start( cmf::AnimationNodeId result )
	{
		ExpectOk( graph.Connect( { result, 0 }, { output, 0 } ) );
		const auto errors = builder.GetErrors();
		EXPECT_TRUE( errors.empty() ) << ( errors.empty() ? "" : errors[0] );
		ExpectOk( network.Load( SaveNetwork( builder ) ) );
		ASSERT_TRUE( network.IsReady() );
		instance = std::make_unique<cmf::AnimationNetworkInstance>( network );
		node = instance->FindRuntimeAnimationNode( NODE_NAME );
		instance->AddMarkerListener( [this]( const cmf::AnimationMarkerEvent& event ) {
			log.emplace_back( event.name );
			weights.push_back( event.weight );
		} );
		instance->AddRangeBeginListener( [this]( const cmf::AnimationMarkerRangeEvent& event ) { log.push_back( "+" + std::string( event.name ) ); } );
		instance->AddRangeEndListener( [this]( const cmf::AnimationMarkerRangeEvent& event ) { log.push_back( "-" + std::string( event.name ) ); } );
	}

	/** Starts a network that plays the rest pose through the RuntimeAnimation node. */
	void StartRest()
	{
		Start( AddRuntimeNode( graph.AddNode( cmf::AnimationNodeType::RestPose ) ) );
	}

	std::shared_ptr<const cmf::RuntimeAnimation> Prepare( uint32_t index, const cmf::cam::MarkerFile* markers = nullptr ) const
	{
		std::vector<std::string> warnings;
		auto animation = network.PrepareRuntimeAnimation( asset.data.animations[index], markers, &warnings );
		EXPECT_NE( animation, nullptr );
		return animation;
	}

	/** Updates and evaluates the instance and returns the events of the update. */
	Log Update( float deltaTime )
	{
		log.clear();
		weights.clear();
		instance->Update( deltaTime );
		EXPECT_TRUE( instance->Evaluate() );
		return log;
	}

	[[nodiscard]] const cmf::Transform& Bone( uint32_t bone ) const
	{
		return instance->GetLocalTransforms()[bone];
	}

	[[nodiscard]] float ChildX() const
	{
		return Bone( CHILD_BONE ).position.x;
	}

	[[nodiscard]] float Weight() const
	{
		cmf::AnimationNetworkDebugView::RuntimeAnimationState state;
		EXPECT_TRUE( instance->GetDebugView().GetRuntimeAnimationState( node, state ) );
		return state.weight;
	}
};

TEST_F( RuntimeAnimationFixture, IdleNodesPassTheirInputThrough )
{
	Start( AddRuntimeNode( AddSample( MOVE_ANIMATION ) ) );
	ASSERT_NE( node, cmf::AnimationNetworkInstance::INVALID_RUNTIME_NODE );
	EXPECT_FALSE( instance->IsRuntimeAnimationPlaying( node ) );
	Update( 0.5f );
	Update( 0.5f );
	cmf::AnimationNetworkInstance plain( network );
	plain.Update( 0.5f );
	plain.Update( 0.5f );
	ASSERT_TRUE( plain.Evaluate() );
	EXPECT_NEAR( ChildX(), plain.GetLocalTransforms()[CHILD_BONE].position.x, EPSILON );
	cmf::AnimationNetworkDebugView::RuntimeAnimationState state;
	ASSERT_TRUE( instance->GetDebugView().GetRuntimeAnimationState( node, state ) );
	EXPECT_EQ( state.animation, nullptr );
}

TEST_F( RuntimeAnimationFixture, NodesAreFoundByName )
{
	StartRest();
	EXPECT_EQ( node, 0u );
	EXPECT_EQ( instance->FindRuntimeAnimationNode( "action" ), cmf::AnimationNetworkInstance::INVALID_RUNTIME_NODE );
	EXPECT_EQ( instance->FindRuntimeAnimationNode( "Other" ), cmf::AnimationNetworkInstance::INVALID_RUNTIME_NODE );
	EXPECT_FALSE( instance->PlayRuntimeAnimation( instance->FindRuntimeAnimationNode( "Other" ), Prepare( MOVE_INDEX ), {} ) );
	EXPECT_FALSE( instance->StopRuntimeAnimation( instance->FindRuntimeAnimationNode( "Other" ), 0.f ) );
	EXPECT_TRUE( instance->PlayRuntimeAnimation( instance->FindRuntimeAnimationNode( NODE_NAME ), Prepare( MOVE_INDEX ), {} ) );
	EXPECT_TRUE( instance->IsRuntimeAnimationPlaying( instance->FindRuntimeAnimationNode( NODE_NAME ) ) );
}

TEST_F( RuntimeAnimationFixture, AnimationsReplaceTheBonesTheyAnimate )
{
	Start( AddRuntimeNode( AddSample( LIFT_ANIMATION ) ) );
	cmf::AnimationNetworkInstance plain( network );
	const auto animation = Prepare( MOVE_INDEX );
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, animation, MakeSettings( 0.f, 0.f, false, 0.5f ) ) );
	// Play takes effect in the next update, which shows the start time
	Update( 0.25f );
	plain.Update( 0.25f );
	EXPECT_NEAR( ChildX(), 0.5f, EPSILON );
	Update( 0.25f );
	plain.Update( 0.25f );
	ASSERT_TRUE( plain.Evaluate() );
	EXPECT_NEAR( ChildX(), 0.75f, EPSILON );
	// The Leaf bone keeps the input pose
	EXPECT_NEAR( Bone( LEAF_BONE ).position.y, plain.GetLocalTransforms()[LEAF_BONE].position.y, EPSILON );
	cmf::AnimationNetworkDebugView::RuntimeAnimationState state;
	ASSERT_TRUE( instance->GetDebugView().GetRuntimeAnimationState( node, state ) );
	EXPECT_EQ( state.animation, animation.get() );
	EXPECT_NEAR( state.time, 0.75f, EPSILON );
	EXPECT_NEAR( state.weight, 1.f, EPSILON );
}

TEST_F( RuntimeAnimationFixture, AnimationsBlendInLinearly )
{
	Start( AddRuntimeNode( AddSample( MOVE_ANIMATION ) ) );
	Update( 1.f );
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( SLOW_INDEX ), MakeSettings( 1.f ) ) );
	Update( 0.f );
	EXPECT_NEAR( Weight(), 0.f, EPSILON );
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.25f, EPSILON );
	// The Root bone moves from the rest pose towards the Slow animation
	EXPECT_NEAR( Bone( ROOT_BONE ).position.z, 0.25f * SlowPosition( 0.25f ).z, EPSILON );
	Update( 1.f );
	EXPECT_NEAR( Weight(), 1.f, EPSILON );
	EXPECT_NEAR( Bone( ROOT_BONE ).position.z, SlowPosition( 1.25f ).z, EPSILON );
}

TEST_F( RuntimeAnimationFixture, NonLoopingAnimationsBlendOutAtTheirEnd )
{
	StartRest();
	const auto animation = Prepare( MOVE_INDEX );
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, animation, MakeSettings( 0.f, 0.5f ) ) );
	Update( 0.f );
	EXPECT_NEAR( Weight(), 1.f, EPSILON );
	Update( 1.75f );
	EXPECT_NEAR( Weight(), 0.5f, EPSILON );
	EXPECT_NEAR( ChildX(), 0.5f * MovePosition( 1.75f ).x, EPSILON );
	EXPECT_TRUE( instance->IsRuntimeAnimationPlaying( node ) );
	Update( 0.5f );
	// The animation ended and the instance released it
	EXPECT_FALSE( instance->IsRuntimeAnimationPlaying( node ) );
	EXPECT_NEAR( ChildX(), 0.f, EPSILON );
	EXPECT_EQ( animation.use_count(), 1 );
}

TEST_F( RuntimeAnimationFixture, BlendTimesAreScaledToThePlaybackTime )
{
	StartRest();
	// 1 second left to play at double speed: 0.5 seconds of real time, shared 1:3 by the blends
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX ), MakeSettings( 1.f, 3.f, false, 1.f, 2.f ) ) );
	Update( 0.f );
	Update( 0.125f );
	EXPECT_NEAR( Weight(), 1.f, EPSILON );
	Update( 0.1875f );
	EXPECT_NEAR( Weight(), 0.5f, EPSILON );
	Update( 0.1875f );
	EXPECT_FALSE( instance->IsRuntimeAnimationPlaying( node ) );
}

TEST_F( RuntimeAnimationFixture, LoopingAnimationsPlayUntilStopped )
{
	StartRest();
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX ), MakeSettings( 0.f, 5.f, true ) ) );
	Update( 0.f );
	Update( 1.5f );
	Update( 1.f );
	EXPECT_NEAR( ChildX(), 0.5f, EPSILON );
	EXPECT_NEAR( Weight(), 1.f, EPSILON );
	ASSERT_TRUE( instance->StopRuntimeAnimation( node, 1.f ) );
	// Stop takes effect in the next update
	Update( 0.5f );
	EXPECT_NEAR( Weight(), 0.5f, EPSILON );
	EXPECT_NEAR( ChildX(), 0.5f * 1.f, EPSILON );
	Update( 0.5f );
	EXPECT_FALSE( instance->IsRuntimeAnimationPlaying( node ) );
	EXPECT_NEAR( ChildX(), 0.f, EPSILON );
}

TEST_F( RuntimeAnimationFixture, StoppingWithoutBlendEndsAtOnce )
{
	StartRest();
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX ), MakeSettings( 0.f, 0.f, true ) ) );
	Update( 0.5f );
	ASSERT_TRUE( instance->StopRuntimeAnimation( node, 0.f ) );
	Update( 0.5f );
	EXPECT_FALSE( instance->IsRuntimeAnimationPlaying( node ) );
	EXPECT_NEAR( ChildX(), 0.f, EPSILON );
}

TEST_F( RuntimeAnimationFixture, ReversePlaybackEndsAtTheStart )
{
	StartRest();
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX ), MakeSettings( 0.f, 0.f, false, 1.f, -1.f ) ) );
	Update( 0.f );
	Update( 0.5f );
	EXPECT_NEAR( ChildX(), 0.5f, EPSILON );
	Update( 0.5f );
	EXPECT_FALSE( instance->IsRuntimeAnimationPlaying( node ) );
}

TEST_F( RuntimeAnimationFixture, StartTimesAreClampedOrWrapped )
{
	StartRest();
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX ), MakeSettings( 0.f, 0.f, true, 5.f ) ) );
	Update( 0.f );
	EXPECT_NEAR( ChildX(), 1.f, EPSILON );
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX ), MakeSettings( 0.f, 0.f, false, -1.f ) ) );
	Update( 0.f );
	EXPECT_NEAR( ChildX(), 0.f, EPSILON );
}

TEST_F( RuntimeAnimationFixture, NewAnimationsCrossfadeWithThePreviousOne )
{
	StartRest();
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX ), MakeSettings( 0.f, 0.f, true, 1.f ) ) );
	Update( 0.f );
	const auto slow = Prepare( SLOW_INDEX );
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, slow, MakeSettings( 1.f, 0.f, true, 2.f ) ) );
	Update( 0.f );
	Update( 0.5f );
	// Move fades out from 1 to 0 and Slow fades in over one second
	EXPECT_NEAR( ChildX(), 0.5f * MovePosition( 1.5f ).x, EPSILON );
	EXPECT_NEAR( Bone( ROOT_BONE ).position.z, 0.5f * SlowPosition( 2.5f ).z, EPSILON );
	cmf::AnimationNetworkDebugView::RuntimeAnimationState state;
	ASSERT_TRUE( instance->GetDebugView().GetRuntimeAnimationState( node, state ) );
	EXPECT_EQ( state.animation, slow.get() );
	Update( 0.5f );
	EXPECT_NEAR( ChildX(), 0.f, EPSILON );
	EXPECT_NEAR( Bone( ROOT_BONE ).position.z, SlowPosition( 3.f ).z, EPSILON );
}

TEST_F( RuntimeAnimationFixture, AnimationsBlendInAlongTheirCurve )
{
	StartRest();
	auto settings = MakeSettings( 1.f );
	settings.blendIn = cmf::cam::BlendSettings{ 1.f, cmf::AnimationNetworkInstance::BlendCurve::EaseInOut };
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( SLOW_INDEX ), settings ) );
	Update( 0.f );
	EXPECT_NEAR( Weight(), 0.f, EPSILON );
	// Smoothstep: 3t² - 2t³
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.15625f, EPSILON );
	EXPECT_NEAR( Bone( ROOT_BONE ).position.z, 0.15625f * SlowPosition( 0.25f ).z, EPSILON );
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.5f, EPSILON );
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.84375f, EPSILON );
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 1.f, EPSILON );
}

TEST_F( RuntimeAnimationFixture, NonLoopingAnimationsBlendOutAlongTheirCurve )
{
	StartRest();
	auto settings = MakeSettings( 0.f, 1.f );
	settings.blendOut = cmf::cam::BlendSettings{ 1.f, cmf::AnimationNetworkInstance::BlendCurve::EaseInOut };
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX ), settings ) );
	Update( 0.f );
	Update( 1.f );
	EXPECT_NEAR( Weight(), 1.f, EPSILON );
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.84375f, EPSILON );
	EXPECT_NEAR( ChildX(), 0.84375f * MovePosition( 1.25f ).x, EPSILON );
	Update( 0.5f );
	EXPECT_NEAR( Weight(), 0.15625f, EPSILON );
	Update( 0.25f );
	EXPECT_FALSE( instance->IsRuntimeAnimationPlaying( node ) );
}

TEST_F( RuntimeAnimationFixture, BlendInAndOutCurvesAreIndependent )
{
	StartRest();
	auto settings = MakeSettings( 1.f, 1.f );
	settings.blendOut = cmf::cam::BlendSettings{ 1.f, cmf::AnimationNetworkInstance::BlendCurve::EaseInOut };
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX ), settings ) );
	Update( 0.f );
	// The blend in stays linear
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.25f, EPSILON );
	Update( 1.f );
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.5f, EPSILON );
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.15625f, EPSILON );
}

TEST_F( RuntimeAnimationFixture, StoppingFadesOutAlongTheBlendOutCurve )
{
	StartRest();
	auto settings = MakeSettings( 0.f, 0.f, true );
	settings.blendOut = cmf::cam::BlendSettings{ 0.f, cmf::AnimationNetworkInstance::BlendCurve::EaseInOut };
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX ), settings ) );
	Update( 0.f );
	Update( 0.5f );
	EXPECT_NEAR( Weight(), 1.f, EPSILON );
	ASSERT_TRUE( instance->StopRuntimeAnimation( node, 1.f ) );
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.84375f, EPSILON );
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.5f, EPSILON );
	Update( 0.5f );
	EXPECT_FALSE( instance->IsRuntimeAnimationPlaying( node ) );
}

TEST_F( RuntimeAnimationFixture, StoppingFadesOutFromThePartialWeight )
{
	StartRest();
	auto settings = MakeSettings( 1.f, 0.f, true );
	settings.blendOut = cmf::cam::BlendSettings{ 0.f, cmf::AnimationNetworkInstance::BlendCurve::EaseInOut };
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX ), settings ) );
	Update( 0.f );
	Update( 0.5f );
	EXPECT_NEAR( Weight(), 0.5f, EPSILON );
	ASSERT_TRUE( instance->StopRuntimeAnimation( node, 1.f ) );
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.5f * 0.84375f, EPSILON );
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.25f, EPSILON );
}

TEST_F( RuntimeAnimationFixture, OnlyStopsThatEndSoonerRestartTheFade )
{
	StartRest();
	auto settings = MakeSettings( 0.f, 0.f, true );
	settings.blendOut = cmf::cam::BlendSettings{ 0.f, cmf::AnimationNetworkInstance::BlendCurve::EaseInOut };
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX ), settings ) );
	Update( 0.f );
	ASSERT_TRUE( instance->StopRuntimeAnimation( node, 1.f ) );
	Update( 0.5f );
	EXPECT_NEAR( Weight(), 0.5f, EPSILON );
	// A slower stop doesn't change the fade
	ASSERT_TRUE( instance->StopRuntimeAnimation( node, 2.f ) );
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.15625f, EPSILON );
	// A faster stop restarts it from the current weight
	ASSERT_TRUE( instance->StopRuntimeAnimation( node, 0.1f ) );
	Update( 0.05f );
	EXPECT_NEAR( Weight(), 0.5f * 0.15625f, EPSILON );
	Update( 0.1f );
	EXPECT_FALSE( instance->IsRuntimeAnimationPlaying( node ) );
}

TEST_F( RuntimeAnimationFixture, CrossfadesUseTheBlendInCurveOfTheNewAnimation )
{
	StartRest();
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX ), MakeSettings( 0.f, 0.f, true, 1.f ) ) );
	Update( 0.f );
	auto settings = MakeSettings( 1.f, 0.f, true, 2.f );
	settings.blendIn = cmf::cam::BlendSettings{ 1.f, cmf::AnimationNetworkInstance::BlendCurve::EaseInOut };
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( SLOW_INDEX ), settings ) );
	Update( 0.f );
	Update( 0.25f );
	// Move, played with a linear blend out curve, fades out along the EaseInOut curve of Slow
	EXPECT_NEAR( ChildX(), 0.84375f * MovePosition( 1.25f ).x, EPSILON );
	EXPECT_NEAR( Bone( ROOT_BONE ).position.z, 0.15625f * SlowPosition( 2.25f ).z, EPSILON );
	EXPECT_NEAR( Weight(), 0.15625f, EPSILON );
}

TEST_F( RuntimeAnimationFixture, UndefinedCurvesBlendLinearly )
{
	StartRest();
	auto settings = MakeSettings( 1.f );
	settings.blendIn = cmf::cam::BlendSettings{ 1.f, static_cast<cmf::AnimationNetworkInstance::BlendCurve>( 7 ) }; // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange): tests that undefined curves are tolerated
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( SLOW_INDEX ), settings ) );
	Update( 0.f );
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.25f, EPSILON );
}

TEST_F( RuntimeAnimationFixture, AThirdAnimationDropsTheOneFadingOut )
{
	StartRest();
	const auto move = Prepare( MOVE_INDEX );
	const auto lift = Prepare( LIFT_INDEX );
	const auto slow = Prepare( SLOW_INDEX );
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, move, MakeSettings( 0.f, 0.f, true, 1.f ) ) );
	Update( 0.f );
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, lift, MakeSettings( 1.f, 0.f, true ) ) );
	Update( 0.f );
	Update( 0.5f );
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, slow, MakeSettings( 1.f, 0.f, true ) ) );
	Update( 0.f );
	// Move is gone at once; Lift fades out from its weight of 0.5
	EXPECT_NEAR( ChildX(), 0.f, EPSILON );
	EXPECT_EQ( move.use_count(), 1 );
	EXPECT_NEAR( Bone( LEAF_BONE ).position.y, 0.5f * LiftPosition( 0.5f ).y, EPSILON );
	Update( 0.5f );
	EXPECT_NEAR( Bone( LEAF_BONE ).position.y, 0.25f * LiftPosition( 1.f ).y, EPSILON );
	Update( 0.5f );
	EXPECT_EQ( lift.use_count(), 1 );
}

TEST_F( RuntimeAnimationFixture, OnlyTheLastCallBeforeAnUpdateCounts )
{
	StartRest();
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX ), MakeSettings( 0.f, 0.f, true ) ) );
	ASSERT_TRUE( instance->StopRuntimeAnimation( node, 0.f ) );
	EXPECT_FALSE( instance->IsRuntimeAnimationPlaying( node ) );
	Update( 0.5f );
	EXPECT_FALSE( instance->IsRuntimeAnimationPlaying( node ) );
}

TEST_F( RuntimeAnimationFixture, InvalidAnimationsAreRejected )
{
	StartRest();
	EXPECT_FALSE( instance->PlayRuntimeAnimation( node, nullptr, {} ) );
	EXPECT_FALSE( instance->PlayRuntimeAnimation( node + 1, Prepare( MOVE_INDEX ), {} ) );
	// Animations of other networks and of earlier loads don't fit the instance
	cmf::AnimationNetwork other( loader );
	ExpectOk( other.Load( SaveNetwork( builder ) ) );
	ASSERT_TRUE( other.IsReady() );
	const auto foreign = other.PrepareRuntimeAnimation( asset.data.animations[MOVE_INDEX] );
	ASSERT_NE( foreign, nullptr );
	EXPECT_FALSE( instance->PlayRuntimeAnimation( node, foreign, {} ) );
	const auto stale = Prepare( MOVE_INDEX );
	ExpectOk( network.Load( SaveNetwork( builder ) ) );
	cmf::AnimationNetworkInstance reloaded( network );
	EXPECT_FALSE( reloaded.PlayRuntimeAnimation( node, stale, {} ) );
	EXPECT_TRUE( reloaded.PlayRuntimeAnimation( node, Prepare( MOVE_INDEX ), {} ) );
}

TEST_F( RuntimeAnimationFixture, AnimationsSharedByInstances )
{
	StartRest();
	cmf::AnimationNetworkInstance second( network );
	const auto animation = Prepare( MOVE_INDEX );
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, animation, MakeSettings( 0.f, 0.f, true ) ) );
	ASSERT_TRUE( second.PlayRuntimeAnimation( node, animation, MakeSettings( 0.f, 0.f, true, 1.f ) ) );
	Update( 0.f );
	second.Update( 0.f );
	ASSERT_TRUE( second.Evaluate() );
	EXPECT_NEAR( ChildX(), 0.f, EPSILON );
	EXPECT_NEAR( second.GetLocalTransforms()[CHILD_BONE].position.x, 1.f, EPSILON );
	EXPECT_EQ( animation.use_count(), 3 );
}

TEST_F( RuntimeAnimationFixture, PreparingNeedsBoundCurves )
{
	StartRest();
	const cmf::Animation empty{};
	std::vector<std::string> warnings;
	EXPECT_EQ( network.PrepareRuntimeAnimation( empty, nullptr, &warnings ), nullptr );
	EXPECT_FALSE( warnings.empty() );
	const auto animation = Prepare( MOVE_INDEX );
	EXPECT_EQ( animation->GetName(), MOVE_ANIMATION );
	EXPECT_FLOAT_EQ( animation->GetDuration(), ANIMATION_DURATION );
	EXPECT_FALSE( animation->HasMarkers() );
	EXPECT_FLOAT_EQ( animation->GetBlendIn().time, 0.f );
	EXPECT_EQ( animation->GetBlendIn().curve, cmf::cam::BlendCurve::Linear );
	EXPECT_FLOAT_EQ( animation->GetBlendOut().time, 0.f );
	EXPECT_EQ( animation->GetBlendOut().curve, cmf::cam::BlendCurve::Linear );
	const cmf::AnimationNetwork unloaded( loader );
	EXPECT_EQ( unloaded.PrepareRuntimeAnimation( asset.data.animations[MOVE_INDEX] ), nullptr );
}

TEST_F( RuntimeAnimationFixture, RuntimeAnimationsReportTheirMarkers )
{
	const auto cam = MakeMoveCam();
	ASSERT_TRUE( cmf::cam::ValidateFile( cam.data(), cam.size() ) );
	const auto& markers = cmf::cam::GetMarkerFile( cam.data() );
	StartRest();
	const auto animation = Prepare( MOVE_INDEX, &markers );
	EXPECT_TRUE( animation->HasMarkers() );
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, animation, MakeSettings( 0.f, 0.f, true ) ) );
	EXPECT_EQ( Update( 0.f ), Log{} );
	EXPECT_EQ( Update( 0.75f ), ( Log{ "+Window", "Step" } ) );
	ASSERT_EQ( weights.size(), 1u );
	EXPECT_NEAR( weights[0], 1.f, EPSILON );
	ASSERT_TRUE( instance->StopRuntimeAnimation( node, 0.5f ) );
	EXPECT_EQ( Update( 0.25f ), Log{} );
	// The range ends when the animation has faded out
	EXPECT_EQ( Update( 0.25f ), Log{ "-Window" } );
	EXPECT_FALSE( instance->IsRuntimeAnimationPlaying( node ) );
}

TEST_F( RuntimeAnimationFixture, RuntimeAnimationsShareMarkersWithSamples )
{
	constexpr const char* camPath = "markers/move.cam";
	loader.AddCam( camPath, MakeMoveCam() );
	const auto sample = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
	ExpectOk( graph.SetAnimation( sample, camPath, MOVE_ANIMATION ) );
	Start( AddRuntimeNode( sample ) );
	EXPECT_EQ( Update( 0.4f ), ( Log{ "+Window" } ) );
	// Played with the CAM file the network loaded, the runtime animation shares the markers and ranges of the sample
	const auto animation = Prepare( MOVE_INDEX, loader.GetCamFile( camPath ) );
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, animation, MakeSettings( 0.f, 0.f, true ) ) );
	EXPECT_EQ( Update( 0.f ), Log{} );
	// Move only animates one bone, so the sample keeps its weight; both cross the marker in the same update
	EXPECT_EQ( Update( 0.6f ), Log{ "Step" } );
	ASSERT_EQ( weights.size(), 1u );
	EXPECT_NEAR( weights[0], 2.f, EPSILON );
	log.clear();
	instance->EndAllRanges();
	EXPECT_EQ( log, Log{ "-Window" } );
	// A separate copy of the markers has ranges of its own. An animation enters the ranges around its start time and
	// crosses the markers at it.
	const auto copy = MakeMoveCam();
	const auto separate = Prepare( MOVE_INDEX, &cmf::cam::GetMarkerFile( copy.data() ) );
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, separate, MakeSettings( 0.f, 0.f, true, 0.5f ) ) );
	EXPECT_EQ( Update( 0.f ), ( Log{ "+Window", "+Window", "Step" } ) );
}

TEST_F( RuntimeAnimationFixture, MissingMarkerEntriesAreWarned )
{
	const auto cam = MakeMoveCam();
	const auto& markers = cmf::cam::GetMarkerFile( cam.data() );
	StartRest();
	std::vector<std::string> warnings;
	const auto animation = network.PrepareRuntimeAnimation( asset.data.animations[LIFT_INDEX], &markers, &warnings );
	ASSERT_NE( animation, nullptr );
	EXPECT_FALSE( animation->HasMarkers() );
	EXPECT_TRUE( Contains( warnings, LIFT_ANIMATION ) );
}

TEST_F( RuntimeAnimationFixture, AnimationsTakeTheirBlendSettingsFromTheCamFile )
{
	const auto cam = MakeMoveCam( { 0.5f, cmf::cam::BlendCurve::EaseInOut }, { 0.5f, cmf::cam::BlendCurve::Linear } );
	StartRest();
	const auto animation = Prepare( MOVE_INDEX, &cmf::cam::GetMarkerFile( cam.data() ) );
	EXPECT_FLOAT_EQ( animation->GetBlendIn().time, 0.5f );
	EXPECT_EQ( animation->GetBlendIn().curve, cmf::cam::BlendCurve::EaseInOut );
	EXPECT_FLOAT_EQ( animation->GetBlendOut().time, 0.5f );
	EXPECT_EQ( animation->GetBlendOut().curve, cmf::cam::BlendCurve::Linear );
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, animation, {} ) );
	Update( 0.f );
	EXPECT_NEAR( Weight(), 0.f, EPSILON );
	Update( 0.125f );
	EXPECT_NEAR( Weight(), 0.15625f, EPSILON );
	Update( 0.125f );
	EXPECT_NEAR( Weight(), 0.5f, EPSILON );
	// Faded in at 0.5 seconds, and fading out linearly over the last 0.5 seconds
	Update( 1.5f );
	EXPECT_NEAR( Weight(), 0.5f, EPSILON );
	Update( 0.25f );
	EXPECT_FALSE( instance->IsRuntimeAnimationPlaying( node ) );
}

TEST_F( RuntimeAnimationFixture, ExplicitBlendSettingsOverrideTheCamFile )
{
	const auto cam = MakeMoveCam( { 0.5f, cmf::cam::BlendCurve::EaseInOut }, { 0.5f, cmf::cam::BlendCurve::Linear } );
	StartRest();
	const auto animation = Prepare( MOVE_INDEX, &cmf::cam::GetMarkerFile( cam.data() ) );
	// The blend in is explicit, the blend out comes from the CAM file
	Settings settings;
	settings.blendIn = cmf::cam::BlendSettings{ 1.f };
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, animation, settings ) );
	Update( 0.f );
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.25f, EPSILON );
	Update( 1.5f );
	EXPECT_NEAR( Weight(), 0.5f, EPSILON );
	// An explicit blend time of 0 doesn't blend
	settings.blendIn = cmf::cam::BlendSettings{};
	settings.blendOut = cmf::cam::BlendSettings{};
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, animation, settings ) );
	Update( 0.f );
	EXPECT_NEAR( Weight(), 1.f, EPSILON );
	Update( 1.75f );
	EXPECT_NEAR( Weight(), 1.f, EPSILON );
}

TEST_F( RuntimeAnimationFixture, CrossfadesUseTheBlendInOfTheCamFile )
{
	const auto cam = MakeMoveCam( { 1.f, cmf::cam::BlendCurve::EaseInOut } );
	StartRest();
	const auto slow = Prepare( SLOW_INDEX );
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, slow, MakeSettings( 0.f, 0.f, true ) ) );
	Update( 0.f );
	Settings settings;
	settings.loop = true;
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX, &cmf::cam::GetMarkerFile( cam.data() ) ), settings ) );
	Update( 0.f );
	Update( 0.25f );
	// Slow fades out along the blend in of Move
	EXPECT_NEAR( Bone( ROOT_BONE ).position.z, 0.84375f * SlowPosition( 0.25f ).z, EPSILON );
	EXPECT_NEAR( Weight(), 0.15625f, EPSILON );
}

TEST_F( RuntimeAnimationFixture, StoppingWithoutATimeUsesTheBlendOutOfTheCamFile )
{
	const auto cam = MakeMoveCam( {}, { 1.f, cmf::cam::BlendCurve::EaseInOut } );
	StartRest();
	Settings settings;
	settings.loop = true;
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX, &cmf::cam::GetMarkerFile( cam.data() ) ), settings ) );
	Update( 0.f );
	// Looping animations don't fade out before they are stopped
	Update( 3.f );
	EXPECT_NEAR( Weight(), 1.f, EPSILON );
	ASSERT_TRUE( instance->StopRuntimeAnimation( node ) );
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.84375f, EPSILON );
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.5f, EPSILON );
	Update( 0.5f );
	EXPECT_FALSE( instance->IsRuntimeAnimationPlaying( node ) );
}

TEST_F( RuntimeAnimationFixture, StoppingWithoutATimeUsesTheExplicitBlendOut )
{
	const auto cam = MakeMoveCam( {}, { 1.f, cmf::cam::BlendCurve::EaseInOut } );
	StartRest();
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX, &cmf::cam::GetMarkerFile( cam.data() ) ), MakeSettings( 0.f, 0.5f, true ) ) );
	Update( 0.f );
	ASSERT_TRUE( instance->StopRuntimeAnimation( instance->FindRuntimeAnimationNode( NODE_NAME ) ) );
	Update( 0.25f );
	EXPECT_NEAR( Weight(), 0.5f, EPSILON );
	Update( 0.25f );
	EXPECT_FALSE( instance->IsRuntimeAnimationPlaying( node ) );
}

TEST_F( RuntimeAnimationFixture, StoppingWithoutATimeOrBlendOutEndsAtOnce )
{
	StartRest();
	ASSERT_TRUE( instance->PlayRuntimeAnimation( node, Prepare( MOVE_INDEX ), MakeSettings( 0.f, 0.f, true ) ) );
	Update( 0.5f );
	EXPECT_FALSE( instance->StopRuntimeAnimation( instance->FindRuntimeAnimationNode( "Other" ) ) );
	EXPECT_FALSE( instance->StopRuntimeAnimation( node + 1 ) );
	ASSERT_TRUE( instance->StopRuntimeAnimation( node ) );
	Update( 0.5f );
	EXPECT_FALSE( instance->IsRuntimeAnimationPlaying( node ) );
	EXPECT_NEAR( ChildX(), 0.f, EPSILON );
}

TEST_F( RuntimeAnimationFixture, NodesOfReferencedNetworksPassThrough )
{
	cmf::AnimationNetworkBuilder child( loader );
	child.SetSkeleton( ASSET_PATH, SKELETON_NAME );
	auto& childGraph = child.GetRootGraph();
	const auto childOutput = childGraph.AddNode( cmf::AnimationNodeType::Output );
	const auto childRuntime = childGraph.AddNode( cmf::AnimationNodeType::RuntimeAnimation );
	ExpectOk( childGraph.SetRuntimeAnimationName( childRuntime, "Inner" ) );
	const auto childSample = childGraph.AddNode( cmf::AnimationNodeType::AnimationSample );
	ExpectOk( childGraph.SetAnimation( childSample, ASSET_PATH, MOVE_ANIMATION ) );
	ExpectOk( childGraph.Connect( { childSample, 0 }, { childRuntime, 0 } ) );
	ExpectOk( childGraph.Connect( { childRuntime, 0 }, { childOutput, 0 } ) );
	loader.AddNetwork( "networks/child.can", SaveNetwork( child ) );
	const auto reference = graph.AddNode( cmf::AnimationNodeType::NetworkReference );
	ExpectOk( graph.SetNetworkReference( reference, "networks/child.can" ) );
	Start( AddRuntimeNode( reference ) );
	EXPECT_EQ( instance->FindRuntimeAnimationNode( "Inner" ), cmf::AnimationNetworkInstance::INVALID_RUNTIME_NODE );
	EXPECT_NE( node, cmf::AnimationNetworkInstance::INVALID_RUNTIME_NODE );
	Update( 0.5f );
	Update( 0.5f );
	cmf::AnimationNetworkInstance plain( network );
	plain.Update( 0.5f );
	plain.Update( 0.5f );
	ASSERT_TRUE( plain.Evaluate() );
	EXPECT_NEAR( ChildX(), plain.GetLocalTransforms()[CHILD_BONE].position.x, EPSILON );
}

TEST_F( RuntimeAnimationFixture, NamesMustBeSetAndUnique )
{
	const auto first = AddRuntimeNode( graph.AddNode( cmf::AnimationNodeType::RestPose ) );
	const auto second = AddRuntimeNode( first );
	ExpectOk( graph.Connect( { second, 0 }, { output, 0 } ) );
	auto errors = builder.GetErrors();
	EXPECT_TRUE( Contains( errors, "used by 2 nodes" ) );
	ExpectOk( graph.SetRuntimeAnimationName( second, "" ) );
	errors = builder.GetErrors();
	EXPECT_TRUE( Contains( errors, "no name is set" ) );
	ExpectOk( graph.SetRuntimeAnimationName( second, "Other" ) );
	EXPECT_TRUE( builder.GetErrors().empty() );
	const auto* settings = graph.GetSettings<cmf::AnimationRuntimeAnimationSettings>( second );
	ASSERT_NE( settings, nullptr );
	EXPECT_EQ( settings->name, "Other" );
	EXPECT_FALSE( graph.SetRuntimeAnimationName( output, "Name" ) );
	// Names are unique across the graphs of a network
	ExpectOk( network.Load( SaveNetwork( builder ) ) );
	ASSERT_TRUE( network.IsReady() );
	const cmf::AnimationNetworkInstance runtime( network );
	EXPECT_EQ( runtime.FindRuntimeAnimationNode( NODE_NAME ), 0u );
	EXPECT_EQ( runtime.FindRuntimeAnimationNode( "Other" ), 1u );
}

// NOLINTEND(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers)

}
}
