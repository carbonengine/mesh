// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"

#include "cmf/animation.h"
#include "cmf/animationnetworkinstance.h"
#include "networktestutils.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace networktest
{
namespace
{

constexpr float EPSILON = 0.0001f;
constexpr float TENTH = 0.1f;
constexpr float QUARTER = 0.25f;
constexpr float HALF = 0.5f;
constexpr float ONE_AND_A_HALF = 1.5f;
constexpr float TWO = 2.f;
constexpr float THREE = 3.f;
constexpr float TEN = 10.f;
constexpr float HUNDRED = 100.f;
/** The Lift animation moves the Leaf bone ten times its local time along y. */
constexpr float LIFT_SCALE = 10.f;

constexpr const char* X_PARAMETER = "x";
constexpr const char* Y_PARAMETER = "y";
constexpr const char* OTHER_ASSET_PATH = "assets/other.cmf";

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

void ExpectWeights( const std::vector<float>& actual, const std::vector<float>& expected )
{
	ASSERT_EQ( actual.size(), expected.size() );
	for( size_t i = 0; i < actual.size(); ++i )
	{
		EXPECT_NEAR( actual[i], expected[i], EPSILON ) << "weight " << i;
	}
}

/** Returns the positions of a right triangle with its right angle at the origin. */
std::vector<Vector2> Triangle()
{
	return { { 0.f, 0.f }, { 1.f, 0.f }, { 0.f, 1.f } };
}

const cmf::AnimationBlend2DRange UNIT_RANGE = {};

/** Settings with Move at the origin, Lift at (1, 0) and Slow at (0, 1), in the unit ranges. */
cmf::AnimationBlend2DSettings TriangleSettings()
{
	cmf::AnimationBlend2DSettings settings;
	settings.entries = { { ASSET_PATH, MOVE_ANIMATION, 0.f, 0.f }, { ASSET_PATH, LIFT_ANIMATION, 1.f, 0.f }, { ASSET_PATH, SLOW_ANIMATION, 0.f, 1.f } };
	return settings;
}

/** Builds networks whose root graph outputs a Blend2D node fed by the x and y parameters. Move moves the Child bone
* along x, Lift the Leaf bone along y and Slow the Root bone along z, so the pose shows the weight and time of each
* animation; see TestAsset. */
struct Blend2DFixture : public ::testing::Test
{
	TestAsset asset;
	FakeLoader loader;
	cmf::AnimationNetworkBuilder builder{ loader };
	cmf::AnimationGraphBuilder& graph = builder.GetRootGraph();
	cmf::AnimationNodeId output;
	cmf::AnimationNetwork network{ loader };

	Blend2DFixture()
	{
		loader.AddAsset( ASSET_PATH, &asset.data );
		loader.AddAsset( OTHER_ASSET_PATH, &asset.data );
		output = SetUpNetwork( builder );
	}

	cmf::AnimationNodeId AddParameterNode( const char* name, float defaultValue )
	{
		cmf::AnimationParameter parameter;
		parameter.name = name;
		parameter.defaultValue = defaultValue;
		parameter.minValue = -HUNDRED;
		parameter.maxValue = HUNDRED;
		const auto node = graph.AddNode( cmf::AnimationNodeType::Parameter );
		ExpectOk( graph.SetParameter( node, builder.AddParameter( parameter ) ) );
		return node;
	}

	/** Adds a Blend2D node whose inputs are connected to the x and y parameters. */
	cmf::AnimationNodeId AddBlend2D( const cmf::AnimationBlend2DSettings& settings, float x, float y )
	{
		const auto node = graph.AddNode( cmf::AnimationNodeType::Blend2D );
		ExpectOk( graph.SetBlend2D( node, settings ) );
		ExpectOk( graph.Connect( { AddParameterNode( X_PARAMETER, x ), 0 }, { node, 0 } ) );
		ExpectOk( graph.Connect( { AddParameterNode( Y_PARAMETER, y ), 0 }, { node, 1 } ) );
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

	[[nodiscard]] uint32_t GetSavedIndex( cmf::AnimationNodeId node ) const
	{
		const auto layout = builder.GetSaveLayout();
		const auto& nodes = layout[0].nodes;
		return static_cast<uint32_t>( std::find( nodes.begin(), nodes.end(), node ) - nodes.begin() );
	}

	[[nodiscard]] cmf::AnimationNetworkDebugView::Blend2DInput GetInput( cmf::AnimationNetworkInstance& instance, cmf::AnimationNodeId node ) const
	{
		cmf::AnimationNetworkDebugView::Blend2DInput input;
		EXPECT_TRUE( instance.GetDebugView().GetBlend2DInput( 0, GetSavedIndex( node ), input ) );
		return input;
	}
};

/** Checks a pose blended from Move, Lift and Slow, given the weight times the local time of each animation. */
void ExpectBlend( const cmf::AnimationNetworkInstance& instance, float move, float lift, float slow )
{
	const auto* pose = instance.GetLocalTransforms();
	ASSERT_NE( pose, nullptr );
	EXPECT_NEAR( pose[CHILD_BONE].position.x, move, EPSILON );
	EXPECT_NEAR( pose[LEAF_BONE].position.y, lift * LIFT_SCALE, EPSILON );
	EXPECT_NEAR( pose[ROOT_BONE].position.z, slow, EPSILON );
}

}

// Weights

TEST( Blend2DWeights, AreBarycentricInsideTheTriangles )
{
	ExpectWeights( cmf::GetBlend2DWeights( Triangle(), QUARTER, QUARTER, UNIT_RANGE ), { HALF, QUARTER, QUARTER } );
	ExpectWeights( cmf::GetBlend2DWeights( Triangle(), 1.f, 0.f, UNIT_RANGE ), { 0.f, 1.f, 0.f } );
	ExpectWeights( cmf::GetBlend2DWeights( Triangle(), 0.f, HALF, UNIT_RANGE ), { HALF, 0.f, HALF } );
	// A point in the middle of a square is one of the corners of its triangles
	const std::vector<Vector2> square = { { 0.f, 0.f }, { 1.f, 0.f }, { 1.f, 1.f }, { 0.f, 1.f }, { HALF, HALF } };
	ExpectWeights( cmf::GetBlend2DWeights( square, HALF, HALF, UNIT_RANGE ), { 0.f, 0.f, 0.f, 0.f, 1.f } );
	EXPECT_EQ( cmf::GetBlend2DTriangles( square, UNIT_RANGE ).size(), 4u );
}

TEST( Blend2DWeights, UseTheClosestPointOutsideTheTriangles )
{
	ExpectWeights( cmf::GetBlend2DWeights( Triangle(), TWO, 0.f, UNIT_RANGE ), { 0.f, 1.f, 0.f } );
	ExpectWeights( cmf::GetBlend2DWeights( Triangle(), -1.f, -1.f, UNIT_RANGE ), { 1.f, 0.f, 0.f } );
	ExpectWeights( cmf::GetBlend2DWeights( Triangle(), 1.f, 1.f, UNIT_RANGE ), { 0.f, HALF, HALF } );
}

TEST( Blend2DWeights, DoNotDependOnTheUnitsOfTheAxes )
{
	// The y axis is a hundred times larger, and so is its range
	const std::vector<Vector2> stretched = { { 0.f, 0.f }, { 1.f, 0.f }, { 0.f, HUNDRED } };
	const cmf::AnimationBlend2DRange range = { 0.f, 1.f, 0.f, HUNDRED };
	ExpectWeights( cmf::GetBlend2DWeights( stretched, QUARTER, QUARTER * HUNDRED, range ), { HALF, QUARTER, QUARTER } );
}

TEST( Blend2DWeights, PositionsOnALineBlendAlongIt )
{
	const std::vector<Vector2> line = { { 0.f, 0.f }, { 1.f, 0.f }, { TWO, 0.f } };
	const cmf::AnimationBlend2DRange range = { 0.f, TWO, 0.f, 1.f };
	EXPECT_TRUE( cmf::GetBlend2DTriangles( line, range ).empty() );
	// The point is projected on the line, so y doesn't matter
	ExpectWeights( cmf::GetBlend2DWeights( line, HALF, THREE, range ), { HALF, HALF, 0.f } );
	ExpectWeights( cmf::GetBlend2DWeights( line, THREE, 0.f, range ), { 0.f, 0.f, 1.f } );
	ExpectWeights( cmf::GetBlend2DWeights( { { 1.f, 1.f } }, 0.f, 0.f, range ), { 1.f } );
	EXPECT_TRUE( cmf::GetBlend2DWeights( {}, 0.f, 0.f, range ).empty() );
}

// Builder

TEST_F( Blend2DFixture, TheXAndYInputsAreNamedByTheNode )
{
	const auto node = graph.AddNode( cmf::AnimationNodeType::Blend2D );
	EXPECT_EQ( graph.GetInputName( { node, 0 } ), "x" );
	EXPECT_EQ( graph.GetInputName( { node, 1 } ), "y" );
	EXPECT_EQ( graph.GetInputName( { node, 2 } ), "loop" );
	EXPECT_EQ( graph.GetInputName( { node, 3 } ), "speed" );
	auto settings = TriangleSettings();
	settings.inputNameX = "speed";
	settings.inputNameY = "";
	ExpectOk( graph.SetBlend2D( node, settings ) );
	EXPECT_EQ( graph.GetInputName( { node, 0 } ), "speed" );
	EXPECT_EQ( graph.GetInputName( { node, 1 } ), "y" );
}

TEST_F( Blend2DFixture, InvalidModesAreRejected )
{
	const auto node = graph.AddNode( cmf::AnimationNodeType::Blend2D );
	auto settings = TriangleSettings();
	settings.mode = static_cast<cmf::AnimationBlend2DMode>( 1 ); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange): tests that invalid modes are rejected
	EXPECT_FALSE( graph.SetBlend2D( node, settings ) );
	settings = TriangleSettings();
	settings.smoothingY = static_cast<cmf::AnimationBlendSmoothing>( 3 ); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange): tests that invalid modes are rejected
	EXPECT_FALSE( graph.SetBlend2D( node, settings ) );
	EXPECT_TRUE( graph.GetSettings<cmf::AnimationBlend2DSettings>( node )->entries.empty() );
}

TEST_F( Blend2DFixture, AnimationAssetsAreReferencedWhileTheNodeUsesThem )
{
	const auto node = graph.AddNode( cmf::AnimationNodeType::Blend2D );
	auto settings = TriangleSettings();
	settings.entries[1].assetPath = OTHER_ASSET_PATH;
	ExpectOk( graph.SetBlend2D( node, settings ) );
	EXPECT_EQ( loader.GetReferenceBalance( OTHER_ASSET_PATH ), 1 );
	EXPECT_TRUE( graph.RemoveNode( node ) );
	EXPECT_EQ( loader.GetReferenceBalance( OTHER_ASSET_PATH ), 0 );
}

TEST_F( Blend2DFixture, ProblemsAreReported )
{
	auto settings = TriangleSettings();
	settings.entries[1].x = 0.f;
	settings.minY = 1.f;
	settings.smoothingTimeY = -1.f;
	const auto node = AddBlend2D( settings, 0.f, 0.f );
	ExpectOk( graph.Connect( { node, 0 }, { output, 0 } ) );
	auto errors = builder.GetErrors();
	EXPECT_TRUE( Contains( errors, "several animations are at" ) );
	EXPECT_TRUE( Contains( errors, "the minimum y must be less than the maximum y" ) );
	EXPECT_TRUE( Contains( errors, "the smoothing time of y must not be negative" ) );
	ExpectOk( network.Load( SaveNetwork( builder ) ) );
	errors = network.GetErrors();
	EXPECT_TRUE( Contains( errors, "several animations are at" ) );
	EXPECT_TRUE( Contains( errors, "the smoothing time of y must not be negative" ) );
	EXPECT_FALSE( network.IsReady() );

	settings = TriangleSettings();
	settings.entries[2] = { ASSET_PATH, SLOW_ANIMATION, TWO, 0.f };
	settings.extrapolateSpeed = true;
	ExpectOk( graph.SetBlend2D( node, settings ) );
	EXPECT_TRUE( builder.GetErrors().empty() );
	const auto warnings = builder.GetWarnings();
	EXPECT_TRUE( Contains( warnings, "the animations lie on a line" ) );
	EXPECT_TRUE( Contains( warnings, "animations outside the ranges play at an extrapolated speed" ) );

	settings.entries.clear();
	ExpectOk( graph.SetBlend2D( node, settings ) );
	EXPECT_TRUE( Contains( builder.GetWarnings(), "no animations are set" ) );
}

TEST_F( Blend2DFixture, SettingsAreSaved )
{
	auto settings = TriangleSettings();
	settings.inputNameX = "speed";
	settings.inputNameY = "turn";
	settings.minX = -1.f;
	settings.maxY = TWO;
	settings.synchronized = true;
	settings.extrapolateSpeed = true;
	settings.smoothingX = cmf::AnimationBlendSmoothing::Linear;
	settings.smoothingY = cmf::AnimationBlendSmoothing::EaseInOut;
	settings.smoothingTimeX = THREE;
	settings.smoothingTimeY = TWO;
	LoadNetwork( AddBlend2D( settings, 0.f, 0.f ) );

	const auto& saved = network.GetData()->graphs[0].blend2DNodes[0];
	ASSERT_EQ( saved.entries.size(), 3u );
	EXPECT_EQ( cmf::ToStdString( saved.entries[1].animationName ), LIFT_ANIMATION );
	EXPECT_EQ( saved.entries[1].x, 1.f );
	EXPECT_EQ( saved.entries[2].y, 1.f );
	EXPECT_EQ( cmf::ToStdString( saved.inputNameX ), "speed" );
	EXPECT_EQ( cmf::ToStdString( saved.inputNameY ), "turn" );
	EXPECT_EQ( saved.flags, cmf::can::BLEND_2D_SYNCHRONIZED | cmf::can::BLEND_2D_EXTRAPOLATE_SPEED );
	EXPECT_EQ( saved.smoothingX, cmf::can::BlendSmoothing::Linear );
	EXPECT_EQ( saved.smoothingY, cmf::can::BlendSmoothing::EaseInOut );
	EXPECT_EQ( saved.smoothingTimeX, THREE );
	EXPECT_EQ( saved.smoothingTimeY, TWO );
	EXPECT_EQ( saved.minX, -1.f );
	EXPECT_EQ( saved.maxY, TWO );
	EXPECT_EQ( saved.mode, cmf::can::Blend2DMode::Triangulation );
}

TEST_F( Blend2DFixture, InvalidModesInFilesAreRejected )
{
	LoadNetwork( AddBlend2D( TriangleSettings(), 0.f, 0.f ) );
	auto file = SaveNetwork( builder );
	GetNetworkData( file ).graphs[0].blend2DNodes[0].mode = static_cast<cmf::can::Blend2DMode>( 1 ); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange): tests that invalid modes are rejected
	UpdateCrc( file );
	EXPECT_FALSE( cmf::can::ValidateFile( file.data(), file.size() ) );
}

// Evaluation

TEST_F( Blend2DFixture, BlendsTheCornersOfTheTriangle )
{
	const auto node = AddBlend2D( TriangleSettings(), QUARTER, QUARTER );
	LoadNetwork( node );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectBlend( instance, HALF * HALF, QUARTER * HALF, QUARTER * HALF );
	const auto input = GetInput( instance, node );
	EXPECT_FLOAT_EQ( input.x, QUARTER );
	EXPECT_FLOAT_EQ( input.targetY, QUARTER );
	// The query of the other node type doesn't find the node
	float value = 0.f;
	float target = 0.f;
	EXPECT_FALSE( instance.GetDebugView().GetBlend1DInput( 0, GetSavedIndex( node ), value, target ) );

	// Outside the triangle, the closest point of its edge is used
	instance.SetParameter( instance.FindParameter( X_PARAMETER ), 1.f );
	instance.SetParameter( instance.FindParameter( Y_PARAMETER ), 1.f );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectBlend( instance, 0.f, HALF * 1.f, HALF * 1.f );
}

TEST_F( Blend2DFixture, SynchronizedAnimationsShareABlendedCycle )
{
	auto settings = TriangleSettings();
	settings.synchronized = true;
	LoadNetwork( AddBlend2D( settings, 0.f, HALF ) );

	// Move (2 s) and Slow (4 s) have the same weight, so a cycle takes 3 seconds
	cmf::AnimationNetworkInstance instance( network );
	instance.Update( ONE_AND_A_HALF );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectBlend( instance, HALF * 1.f, 0.f, HALF * TWO );
}

TEST_F( Blend2DFixture, AxesAreSmoothedIndependently )
{
	auto settings = TriangleSettings();
	settings.entries = { { ASSET_PATH, MOVE_ANIMATION, 0.f, 0.f }, { ASSET_PATH, LIFT_ANIMATION, TEN, 0.f }, { ASSET_PATH, SLOW_ANIMATION, 0.f, 1.f } };
	settings.maxX = TEN;
	settings.smoothingTimeX = 1.f;
	settings.smoothingTimeY = TWO;
	const auto node = AddBlend2D( settings, 0.f, 0.f );
	LoadNetwork( node );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 0.f );
	ASSERT_TRUE( instance.Evaluate() );
	instance.SetParameter( instance.FindParameter( X_PARAMETER ), TEN );
	instance.SetParameter( instance.FindParameter( Y_PARAMETER ), 1.f );
	instance.Update( HALF );
	// Each axis crosses its range in its own smoothing time
	auto input = GetInput( instance, node );
	EXPECT_NEAR( input.x, TEN * HALF, EPSILON );
	EXPECT_NEAR( input.y, QUARTER, EPSILON );
	EXPECT_FLOAT_EQ( input.targetX, TEN );
	EXPECT_FLOAT_EQ( input.targetY, 1.f );
	instance.Update( HALF );
	input = GetInput( instance, node );
	EXPECT_FLOAT_EQ( input.x, TEN );
	EXPECT_NEAR( input.y, HALF, EPSILON );
	instance.Update( 1.f );
	EXPECT_FLOAT_EQ( GetInput( instance, node ).y, 1.f );
}

TEST_F( Blend2DFixture, EachAxisHasItsOwnSmoothingMode )
{
	auto settings = TriangleSettings();
	settings.smoothingX = cmf::AnimationBlendSmoothing::Linear;
	settings.smoothingY = cmf::AnimationBlendSmoothing::EaseInOut;
	settings.smoothingTimeY = 1.f;
	const auto node = AddBlend2D( settings, 0.f, 0.f );
	LoadNetwork( node );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 0.f );
	ASSERT_TRUE( instance.Evaluate() );
	instance.SetParameter( instance.FindParameter( X_PARAMETER ), 1.f );
	instance.SetParameter( instance.FindParameter( Y_PARAMETER ), 1.f );
	instance.Update( TENTH );
	// x has no smoothing time and follows its input; y eases in, slower than Linear smoothing would move
	const auto input = GetInput( instance, node );
	EXPECT_FLOAT_EQ( input.x, 1.f );
	EXPECT_GT( input.y, 0.f );
	EXPECT_LT( input.y, TENTH );
}

TEST_F( Blend2DFixture, SpeedIsExtrapolatedOnBothAxes )
{
	cmf::AnimationBlend2DSettings settings;
	settings.entries = { { ASSET_PATH, LIFT_ANIMATION, 0.f, 0.f } };
	settings.extrapolateSpeed = true;
	LoadNetwork( AddBlend2D( settings, TWO, THREE ) );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( TENTH );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectBlend( instance, 0.f, TENTH * TWO * THREE, 0.f );
}

TEST_F( Blend2DFixture, NonLoopingNodesFinishTheirState )
{
	const auto machine = graph.AddNode( cmf::AnimationNodeType::StateMachine );
	for( const char* name : { "Blend", "Rest" } )
	{
		auto& stateGraph = *graph.GetStateGraph( machine, graph.AddState( machine, name ) );
		auto pose = stateGraph.AddNode( cmf::AnimationNodeType::RestPose );
		if( std::string( name ) == "Blend" )
		{
			pose = stateGraph.AddNode( cmf::AnimationNodeType::Blend2D );
			ExpectOk( stateGraph.SetBlend2D( pose, TriangleSettings() ) );
			ExpectOk( stateGraph.SetInputConstant( { pose, 2 }, 0.f ) );
		}
		ExpectOk( stateGraph.Connect( { pose, 0 }, { stateGraph.AddNode( cmf::AnimationNodeType::Output ), 0 } ) );
	}
	cmf::AnimationTransition transition;
	transition.fromState = 0;
	transition.toState = 1;
	transition.condition = cmf::AnimationTransitionCondition::AnimationFinished;
	EXPECT_NE( graph.AddTransition( machine, transition ), cmf::AnimationGraphBuilder::INVALID_INDEX );
	LoadNetwork( machine );

	// At the origin Move plays alone and ends after 2 seconds
	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 0.f );
	instance.Evaluate();
	instance.Update( ONE_AND_A_HALF );
	instance.Evaluate();
	EXPECT_EQ( instance.GetDebugView().GetCurrentState( 0, GetSavedIndex( machine ) ), 0u );
	instance.Update( 1.f );
	instance.Evaluate();
	EXPECT_EQ( instance.GetDebugView().GetCurrentState( 0, GetSavedIndex( machine ) ), 1u );
}
}
