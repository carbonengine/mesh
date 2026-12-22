// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"

#include "cmf/animation.h"
#include "cmf/animationnetworkinstance.h"
#include "networktestutils.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <vector>

// Tests of the AdditiveBlend1D and AdditiveBlend2D nodes. The test skeleton has an identity rest pose and the test
// animations only move bones, so additive animations add their position offsets: the expected poses are computed from
// the positions of the animations (see networktestutils.h).

namespace networktest
{
namespace
{

constexpr float EPSILON = 0.0001f;
constexpr float QUARTER = 0.25f;
constexpr float HALF = 0.5f;
constexpr float ONE_AND_A_HALF = 1.5f;
constexpr float TEN = 10.f;
/** Inputs of AdditiveBlend1D nodes after x, loop and speed. */
constexpr uint32_t POSE_INPUT_1D = 3;
constexpr uint32_t WEIGHTS_INPUT_1D = 5;

constexpr const char* X_PARAMETER = "x";
constexpr const char* Y_PARAMETER = "y";
constexpr const char* ALPHA_PARAMETER = "alpha";

void ExpectOk( const cmf::ValidationResult& result )
{
	EXPECT_TRUE( result ) << result.error;
}

bool Contains( const std::vector<std::string>& messages, const std::string& text )
{
	return std::any_of( messages.begin(), messages.end(), [&text]( const std::string& message ) { return message.find( text ) != std::string::npos; } );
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

Vector3 Add( const Vector3& a, const Vector3& b )
{
	return { a.x + b.x, a.y + b.y, a.z + b.z };
}

Vector3 Subtract( const Vector3& a, const Vector3& b )
{
	return { a.x - b.x, a.y - b.y, a.z - b.z };
}

Vector3 Scale( const Vector3& v, float factor )
{
	return { v.x * factor, v.y * factor, v.z * factor };
}

/** Expected positions of the Root, Child and Leaf bones; all bones keep the rest rotation and scale. */
struct ExpectedPose
{
	Vector3 root;
	Vector3 child;
	Vector3 leaf;
};

/** Returns true if a transform has the expected position and the identity rotation and scale of the rest pose. */
bool HasPosition( const cmf::Transform& actual, const Vector3& position )
{
	const auto isNear = []( float x, float y ) { return std::abs( x - y ) < EPSILON; };
	return isNear( actual.position.x, position.x ) && isNear( actual.position.y, position.y ) && isNear( actual.position.z, position.z ) && isNear( actual.rotation.w, 1.f ) && isNear( actual.scale.x, 1.f );
}

void ExpectPositions( const cmf::AnimationNetworkInstance& instance, const ExpectedPose& expected )
{
	const auto* actual = instance.GetLocalTransforms();
	ASSERT_NE( actual, nullptr );
	ASSERT_EQ( instance.GetBoneCount(), BONE_COUNT );
	const std::vector<Vector3> positions = { expected.root, expected.child, expected.leaf };
	for( uint32_t i = 0; i < BONE_COUNT; ++i )
	{
		EXPECT_TRUE( HasPosition( actual[i], positions[i] ) ) << "bone " << i << ": got (" << actual[i].position.x << ", " << actual[i].position.y << ", " << actual[i].position.z << ")";
	}
}

/** Checks the input names of a node. */
void ExpectInputNames( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const std::vector<std::string>& names )
{
	ASSERT_EQ( graph.GetInputCount( node ), names.size() );
	for( uint32_t i = 0; i < names.size(); ++i )
	{
		EXPECT_EQ( graph.GetInputName( { node, i } ), names[i] );
	}
}

using Entry1D = cmf::AnimationAdditiveBlend1DEntry;
using Entry2D = cmf::AnimationAdditiveBlend2DEntry;

Entry1D MakeEntry( const char* animation, float x, cmf::AnimationAdditiveBasePose basePose, float baseTime = 0.f )
{
	Entry1D entry;
	entry.assetPath = animation[0] == '\0' ? "" : ASSET_PATH;
	entry.animationName = animation;
	entry.x = x;
	entry.basePose = basePose;
	entry.baseTime = baseTime;
	return entry;
}

Entry2D MakeEntry( const char* animation, float x, float y, cmf::AnimationAdditiveBasePose basePose, float baseTime = 0.f )
{
	Entry2D entry;
	entry.assetPath = ASSET_PATH;
	entry.animationName = animation;
	entry.x = x;
	entry.y = y;
	entry.basePose = basePose;
	entry.baseTime = baseTime;
	return entry;
}

/** Move relative to its first frame at x = 0 and Lift relative to the rest pose at x = 1. */
cmf::AnimationAdditiveBlend1DSettings ExampleSettings()
{
	cmf::AnimationAdditiveBlend1DSettings settings;
	settings.entries = { MakeEntry( MOVE_ANIMATION, 0.f, cmf::AnimationAdditiveBasePose::AnimationFrame ), MakeEntry( LIFT_ANIMATION, 1.f, cmf::AnimationAdditiveBasePose::RestPose ) };
	return settings;
}

/** Builds networks whose root graph outputs an additive blend space. Its pose input is an AnimationSample node playing
* Slow, which moves the Root bone, and its x, y and alpha inputs are connected to parameters. */
struct AdditiveBlendFixture : public ::testing::Test
{
	TestAsset asset;
	FakeLoader loader;
	cmf::AnimationNetworkBuilder builder{ loader };
	cmf::AnimationGraphBuilder& graph = builder.GetRootGraph();
	cmf::AnimationNodeId output;
	cmf::AnimationNetwork network{ loader };

	AdditiveBlendFixture()
	{
		loader.AddAsset( ASSET_PATH, &asset.data );
		output = SetUpNetwork( builder );
	}

	cmf::AnimationNodeId AddParameterNode( const char* name, float defaultValue )
	{
		cmf::AnimationParameter parameter;
		parameter.name = name;
		parameter.defaultValue = defaultValue;
		parameter.minValue = -TEN;
		parameter.maxValue = TEN;
		const auto node = graph.AddNode( cmf::AnimationNodeType::Parameter );
		ExpectOk( graph.SetParameter( node, builder.AddParameter( parameter ) ) );
		return node;
	}

	cmf::AnimationNodeId AddSlowSample()
	{
		const auto node = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
		ExpectOk( graph.SetAnimation( node, ASSET_PATH, SLOW_ANIMATION ) );
		return node;
	}

	/** Connects the x (and y), pose and alpha inputs of an additive blend space. */
	void ConnectInputs( cmf::AnimationNodeId node, uint32_t dimensions, float x, float y, float alpha )
	{
		ExpectOk( graph.Connect( { AddParameterNode( X_PARAMETER, x ), 0 }, { node, 0 } ) );
		if( dimensions == 2 )
		{
			ExpectOk( graph.Connect( { AddParameterNode( Y_PARAMETER, y ), 0 }, { node, 1 } ) );
		}
		const auto poseInput = dimensions + 2;
		ExpectOk( graph.Connect( { AddSlowSample(), 0 }, { node, poseInput } ) );
		ExpectOk( graph.Connect( { AddParameterNode( ALPHA_PARAMETER, alpha ), 0 }, { node, poseInput + 1 } ) );
	}

	cmf::AnimationNodeId AddAdditiveBlend1D( const cmf::AnimationAdditiveBlend1DSettings& settings, float x, float alpha = 1.f )
	{
		const auto node = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend1D );
		ExpectOk( graph.SetAdditiveBlend1D( node, settings ) );
		ConnectInputs( node, 1, x, 0.f, alpha );
		return node;
	}

	cmf::AnimationNodeId AddAdditiveBlend2D( const cmf::AnimationAdditiveBlend2DSettings& settings, float x, float y )
	{
		const auto node = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend2D );
		ExpectOk( graph.SetAdditiveBlend2D( node, settings ) );
		ConnectInputs( node, 2, x, y, 1.f );
		return node;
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

	[[nodiscard]] static const cmf::can::AdditiveBlend1DNode& GetSaved1D( std::vector<uint8_t>& file )
	{
		const auto& nodes = GetNetworkData( file ).graphs[0].additiveBlend1DNodes;
		EXPECT_EQ( nodes.size(), 1u );
		return nodes[0];
	}
};

}

// Settings

TEST_F( AdditiveBlendFixture, SocketsFollowTheBlendSpaceInputs )
{
	const auto node = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend1D );
	ExpectInputNames( graph, node, { "x", "loop", "speed", "pose", "alpha", "weights" } );
	EXPECT_EQ( graph.GetInputType( { node, POSE_INPUT_1D } ), cmf::AnimationSocketType::Pose );
	EXPECT_EQ( graph.GetInputType( { node, WEIGHTS_INPUT_1D } ), cmf::AnimationSocketType::BoneWeights );
	EXPECT_EQ( graph.GetNode( node )->inputConstants.at( POSE_INPUT_1D + 1 ), 1.f );
	auto settings = ExampleSettings();
	settings.inputName = "lean";
	ExpectOk( graph.SetAdditiveBlend1D( node, settings ) );
	EXPECT_EQ( graph.GetInputName( { node, 0 } ), "lean" );

	ExpectInputNames( graph, graph.AddNode( cmf::AnimationNodeType::AdditiveBlend2D ), { "x", "y", "loop", "speed", "pose", "alpha", "weights" } );
	EXPECT_STREQ( cmf::GetAnimationNodeTypeInfo( cmf::AnimationNodeType::AdditiveBlend2D ).name, "AdditiveBlend2D" );
}

TEST_F( AdditiveBlendFixture, InvalidBasePosesAreRejected )
{
	const auto node = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend1D );
	auto settings = ExampleSettings();
	settings.entries[0].basePose = static_cast<cmf::AnimationAdditiveBasePose>( 2 ); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange): tests that invalid base poses are rejected
	EXPECT_FALSE( graph.SetAdditiveBlend1D( node, settings ) );
	EXPECT_TRUE( graph.GetSettings<cmf::AnimationAdditiveBlend1DSettings>( node )->entries.empty() );

	const auto node2D = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend2D );
	cmf::AnimationAdditiveBlend2DSettings settings2D;
	settings2D.entries = { MakeEntry( MOVE_ANIMATION, 0.f, 0.f, static_cast<cmf::AnimationAdditiveBasePose>( 2 ) ) }; // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange): tests that invalid base poses are rejected
	EXPECT_FALSE( graph.SetAdditiveBlend2D( node2D, settings2D ) );
}

TEST_F( AdditiveBlendFixture, ThePoseInputMustBeConnected )
{
	const auto node = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend1D );
	ExpectOk( graph.SetAdditiveBlend1D( node, ExampleSettings() ) );
	ExpectOk( graph.Connect( { node, 0 }, { output, 0 } ) );
	EXPECT_TRUE( Contains( builder.GetErrors(), "input 'pose' is not connected" ) );
	ExpectOk( network.Load( SaveNetwork( builder ) ) );
	EXPECT_FALSE( network.IsReady() );
}

TEST_F( AdditiveBlendFixture, BaseTimeProblemsAreReported )
{
	auto settings = ExampleSettings();
	settings.entries[0].baseTime = ANIMATION_DURATION + 1.f;
	settings.entries[1].baseTime = -1.f;
	const auto node = AddAdditiveBlend1D( settings, 0.f );
	LoadNetwork( node );
	// Lift is relative to the rest pose, so its base time is not used
	EXPECT_TRUE( Contains( builder.GetWarnings(), "animation #0: the base time 3.000000 is outside the animation" ) );
	EXPECT_FALSE( Contains( builder.GetWarnings(), "animation #1: the base time" ) );
	EXPECT_TRUE( Contains( network.GetWarnings(), "animation #0: the base time 3.000000 is outside the animation" ) );

	settings.entries[0].baseTime = std::numeric_limits<float>::quiet_NaN();
	ExpectOk( graph.SetAdditiveBlend1D( node, settings ) );
	EXPECT_TRUE( Contains( builder.GetErrors(), "animation #0: the base time must be finite" ) );
	ExpectOk( network.Load( SaveNetwork( builder ) ) );
	EXPECT_TRUE( Contains( network.GetErrors(), "animation #0: the base time must be finite" ) );
	EXPECT_FALSE( network.IsReady() );
}

TEST_F( AdditiveBlendFixture, SettingsAreSaved )
{
	auto settings = ExampleSettings();
	settings.entries[0].baseTime = HALF;
	// Saved animations are sorted by position, like the ones of Blend1D nodes
	std::swap( settings.entries[0], settings.entries[1] );
	settings.synchronized = true;
	settings.smoothingTime = 1.f;
	LoadNetwork( AddAdditiveBlend1D( settings, 0.f ) );

	auto file = SaveNetwork( builder );
	const auto& saved = GetSaved1D( file );
	ASSERT_EQ( saved.entries.size(), 2u );
	EXPECT_EQ( cmf::ToStdString( saved.entries[0].animationName ), MOVE_ANIMATION );
	EXPECT_EQ( saved.entries[0].basePose, cmf::can::AdditiveBasePose::AnimationFrame );
	EXPECT_EQ( saved.entries[0].baseTime, HALF );
	EXPECT_EQ( cmf::ToStdString( saved.entries[1].animationName ), LIFT_ANIMATION );
	EXPECT_EQ( saved.entries[1].basePose, cmf::can::AdditiveBasePose::RestPose );
	EXPECT_EQ( saved.flags, cmf::can::BLEND_1D_SYNCHRONIZED );
	EXPECT_EQ( saved.smoothingTime, 1.f );
}

TEST_F( AdditiveBlendFixture, InvalidBasePosesInFilesAreRejected )
{
	LoadNetwork( AddAdditiveBlend1D( ExampleSettings(), 0.f ) );
	auto file = SaveNetwork( builder );
	ASSERT_TRUE( cmf::can::ValidateFile( file.data(), file.size() ) );
	GetNetworkData( file ).graphs[0].additiveBlend1DNodes[0].entries[1].basePose = static_cast<cmf::can::AdditiveBasePose>( 2 ); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange): tests that invalid base poses are rejected
	UpdateCrc( file );
	EXPECT_FALSE( cmf::can::ValidateFile( file.data(), file.size() ) );
}

// Evaluation

TEST_F( AdditiveBlendFixture, BlendsTheDifferencesToTheBasePosesOnTopOfThePose )
{
	LoadNetwork( AddAdditiveBlend1D( ExampleSettings(), HALF ) );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	// Move is relative to its first frame, Lift to the rest pose; both have half the weight
	const auto moveDifference = Subtract( MovePosition( HALF ), MovePosition( 0.f ) );
	const auto liftDifference = LiftPosition( HALF );
	ExpectPositions( instance, { SlowPosition( HALF ), Scale( moveDifference, HALF ), Scale( liftDifference, HALF ) } );

	// Alpha scales the blended difference
	instance.SetParameter( instance.FindParameter( ALPHA_PARAMETER ), HALF );
	instance.Update( 0.f );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPositions( instance, { SlowPosition( HALF ), Scale( moveDifference, QUARTER ), Scale( liftDifference, QUARTER ) } );
}

TEST_F( AdditiveBlendFixture, TheBaseTimeSelectsTheBaseFrame )
{
	auto settings = ExampleSettings();
	settings.entries[0].baseTime = 1.f;
	LoadNetwork( AddAdditiveBlend1D( settings, 0.f ) );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( ONE_AND_A_HALF );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPositions( instance, { SlowPosition( ONE_AND_A_HALF ), Subtract( MovePosition( ONE_AND_A_HALF ), MovePosition( 1.f ) ), {} } );
}

TEST_F( AdditiveBlendFixture, BaseTimesOutsideTheAnimationUseTheClosestFrame )
{
	auto settings = ExampleSettings();
	settings.entries[0].baseTime = TEN;
	LoadNetwork( AddAdditiveBlend1D( settings, 0.f ) );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPositions( instance, { SlowPosition( HALF ), Subtract( MovePosition( HALF ), MovePosition( ANIMATION_DURATION ) ), {} } );
}

TEST_F( AdditiveBlendFixture, AtZeroAlphaThePoseIsPassedThroughAndTheAnimationsKeepPlaying )
{
	LoadNetwork( AddAdditiveBlend1D( ExampleSettings(), 0.f, 0.f ) );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPositions( instance, { SlowPosition( HALF ), {}, {} } );

	instance.SetParameter( instance.FindParameter( ALPHA_PARAMETER ), 1.f );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPositions( instance, { SlowPosition( 1.f ), MovePosition( 1.f ), {} } );
}

TEST_F( AdditiveBlendFixture, NodesWithoutWeightStillSampleTheirAnimations )
{
	// As the base of an AdditiveBlend node, the node has no weight in the pose but is still evaluated: the result is
	// the inverse of its pose
	const auto node = AddAdditiveBlend1D( ExampleSettings(), 0.f );
	const auto subtract = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend );
	ExpectOk( graph.Connect( { graph.AddNode( cmf::AnimationNodeType::RestPose ), 0 }, { subtract, 0 } ) );
	ExpectOk( graph.Connect( { node, 0 }, { subtract, 1 } ) );
	ExpectOk( graph.Connect( { graph.AddNode( cmf::AnimationNodeType::RestPose ), 0 }, { subtract, 2 } ) );
	LoadNetwork( subtract );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 1.f );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPositions( instance, { Scale( SlowPosition( 1.f ), -1.f ), Scale( MovePosition( 1.f ), -1.f ), {} } );
}

TEST_F( AdditiveBlendFixture, BoneWeightsScaleTheDifferencePerBone )
{
	const auto node = AddAdditiveBlend1D( ExampleSettings(), HALF );
	const auto mask = graph.AddNode( cmf::AnimationNodeType::NamedBoneWeights );
	ExpectOk( graph.SetBoneMask( mask, MASK_NAME ) );
	ExpectOk( graph.Connect( { mask, 0 }, { node, WEIGHTS_INPUT_1D } ) );
	LoadNetwork( node );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 1.f );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPositions( instance, { SlowPosition( 1.f ), Scale( MovePosition( 1.f ), HALF * CHILD_MASK_WEIGHT ), Scale( LiftPosition( 1.f ), HALF ) } );
}

TEST_F( AdditiveBlendFixture, EntriesWithoutAnimationsAddNothing )
{
	cmf::AnimationAdditiveBlend1DSettings settings;
	settings.entries = { MakeEntry( "", 0.f, cmf::AnimationAdditiveBasePose::AnimationFrame ), MakeEntry( MOVE_ANIMATION, 1.f, cmf::AnimationAdditiveBasePose::RestPose ) };
	LoadNetwork( AddAdditiveBlend1D( settings, HALF ) );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 1.f );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPositions( instance, { SlowPosition( 1.f ), Scale( MovePosition( 1.f ), HALF ), {} } );
}

TEST_F( AdditiveBlendFixture, NodesWithoutAnimationsPassThePoseThrough )
{
	LoadNetwork( AddAdditiveBlend1D( {}, 0.f ) );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPositions( instance, { SlowPosition( HALF ), {}, {} } );
}

TEST_F( AdditiveBlendFixture, AdditiveBlend2DBlendsTheCornersOfTheTriangle )
{
	// Slow is added to the pose input that already plays Slow, relative to the rest pose
	cmf::AnimationAdditiveBlend2DSettings settings;
	settings.entries = { MakeEntry( MOVE_ANIMATION, 0.f, 0.f, cmf::AnimationAdditiveBasePose::AnimationFrame ), MakeEntry( LIFT_ANIMATION, 1.f, 0.f, cmf::AnimationAdditiveBasePose::RestPose ), MakeEntry( SLOW_ANIMATION, 0.f, 1.f, cmf::AnimationAdditiveBasePose::RestPose ) };
	const auto node = AddAdditiveBlend2D( settings, QUARTER, QUARTER );
	LoadNetwork( node );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 1.f );
	ASSERT_TRUE( instance.Evaluate() );
	// The barycentric weights of (0.25, 0.25) are 0.5 for Move and 0.25 for Lift and Slow
	ExpectPositions( instance, { Add( SlowPosition( 1.f ), Scale( SlowPosition( 1.f ), QUARTER ) ), Scale( MovePosition( 1.f ), HALF ), Scale( LiftPosition( 1.f ), QUARTER ) } );

	cmf::AnimationNetworkDebugView::Blend2DInput input;
	const auto layout = builder.GetSaveLayout();
	const auto savedIndex = static_cast<uint32_t>( std::find( layout[0].nodes.begin(), layout[0].nodes.end(), node ) - layout[0].nodes.begin() );
	ASSERT_TRUE( instance.GetDebugView().GetBlend2DInput( 0, savedIndex, input ) );
	EXPECT_FLOAT_EQ( input.x, QUARTER );
	EXPECT_FLOAT_EQ( input.y, QUARTER );
}

TEST_F( AdditiveBlendFixture, AdditiveBlendSpacesCycleWithTheirPoseInput )
{
	// A non-looping additive node in a state doesn't finish it; the state finishes with the animation of its pose input
	const auto machine = graph.AddNode( cmf::AnimationNodeType::StateMachine );
	const auto first = graph.AddState( machine, "Additive" );
	const auto next = graph.AddState( machine, "Next" );
	cmf::AnimationTransition transition;
	transition.fromState = first;
	transition.toState = next;
	transition.condition = cmf::AnimationTransitionCondition::AnimationFinished;
	EXPECT_NE( graph.AddTransition( machine, transition ), cmf::AnimationGraphBuilder::INVALID_INDEX );
	auto& stateGraph = *graph.GetStateGraph( machine, first );
	const auto additive = stateGraph.AddNode( cmf::AnimationNodeType::AdditiveBlend1D );
	ExpectOk( stateGraph.SetAdditiveBlend1D( additive, ExampleSettings() ) );
	ExpectOk( stateGraph.SetInputConstant( { additive, 1 }, 0.f ) );
	ExpectOk( stateGraph.Connect( { stateGraph.AddNode( cmf::AnimationNodeType::RestPose ), 0 }, { additive, POSE_INPUT_1D } ) );
	ExpectOk( stateGraph.Connect( { additive, 0 }, { stateGraph.AddNode( cmf::AnimationNodeType::Output ), 0 } ) );
	auto& nextGraph = *graph.GetStateGraph( machine, next );
	ExpectOk( nextGraph.Connect( { nextGraph.AddNode( cmf::AnimationNodeType::RestPose ), 0 }, { nextGraph.AddNode( cmf::AnimationNodeType::Output ), 0 } ) );
	LoadNetwork( machine );

	cmf::AnimationNetworkInstance instance( network );
	// The first update enters the start state, which restarts its animations
	instance.Update( 0.f );
	ASSERT_TRUE( instance.Evaluate() );
	instance.Update( ANIMATION_DURATION + 1.f );
	ASSERT_TRUE( instance.Evaluate() );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	// Still in the first state: the Move animation reached its end and adds its last frame
	ExpectPositions( instance, { {}, MovePosition( ANIMATION_DURATION ), {} } );
}

}
