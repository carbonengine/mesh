// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"

#include "cmf/animation.h"
#include "cmf/animationnetworkinstance.h"
#include "networktestutils.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace networktest
{
namespace
{

constexpr float EPSILON = 0.0001f;
constexpr float TENTH = 0.1f;
constexpr float FIFTH = 0.2f;
constexpr float QUARTER = 0.25f;
constexpr float HALF = 0.5f;
constexpr float FOUR_FIFTHS = 0.8f;
constexpr float ONE_AND_A_HALF = 1.5f;
constexpr float TWO = 2.f;
constexpr float TEN = 10.f;
constexpr uint32_t MOVE_INDEX = 0;
constexpr uint32_t LIFT_INDEX = 1;
constexpr uint32_t SLOW_INDEX = 2;

// Positions of the example in the documentation: Move at 10, Lift at 60, Slow at 110
constexpr float MOVE_X = 10.f;
constexpr float LIFT_X = 60.f;
constexpr float SLOW_X = 110.f;
constexpr float BELOW_MOVE_X = 0.f;
constexpr float BETWEEN_MOVE_AND_LIFT_X = 35.f;
constexpr float NEAR_LIFT_X = 70.f;
constexpr float BETWEEN_LIFT_AND_SLOW_X = 85.f;
constexpr float RANGE_MAX = 100.f;
constexpr float TWICE_RANGE_MAX = 200.f;

constexpr const char* X_PARAMETER = "x";
constexpr const char* OTHER_ASSET_PATH = "assets/other.cmf";

void ExpectOk( const cmf::ValidationResult& result )
{
	EXPECT_TRUE( result ) << result.error;
}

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
		EXPECT_TRUE( NearlyEqual( actual[i], expected.boneTransforms[i] ) ) << "bone " << i << ": got (" << actual[i].position.x << ", " << actual[i].position.y << ", " << actual[i].position.z << ")";
	}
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

/** Settings with the Move, Lift and Slow animations at their documented positions. */
cmf::AnimationBlend1DSettings ExampleSettings()
{
	cmf::AnimationBlend1DSettings settings;
	settings.entries = { { ASSET_PATH, MOVE_ANIMATION, MOVE_X }, { ASSET_PATH, LIFT_ANIMATION, LIFT_X }, { ASSET_PATH, SLOW_ANIMATION, SLOW_X } };
	settings.minX = BELOW_MOVE_X;
	settings.maxX = SLOW_X;
	return settings;
}

/** Builds networks whose root graph outputs a Blend1D node fed by the x parameter. The Move and Lift animations last 2
* seconds and Slow 4 seconds; see TestAsset. */
struct Blend1DFixture : public ::testing::Test
{
	TestAsset asset;
	FakeLoader loader;
	cmf::AnimationNetworkBuilder builder{ loader };
	cmf::AnimationGraphBuilder& graph = builder.GetRootGraph();
	cmf::AnimationNodeId output;
	cmf::AnimationNetwork network{ loader };

	Blend1DFixture()
	{
		loader.AddAsset( ASSET_PATH, &asset.data );
		loader.AddAsset( OTHER_ASSET_PATH, &asset.data );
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

	cmf::AnimationNodeId AddParameterNode( const char* name, float defaultValue )
	{
		const auto node = graph.AddNode( cmf::AnimationNodeType::Parameter );
		ExpectOk( graph.SetParameter( node, AddParameter( name, defaultValue ) ) );
		return node;
	}

	/** Adds a Blend1D node whose x input is connected to the x parameter. */
	cmf::AnimationNodeId AddBlend1D( const cmf::AnimationBlend1DSettings& settings, float x )
	{
		const auto node = graph.AddNode( cmf::AnimationNodeType::Blend1D );
		ExpectOk( graph.SetBlend1D( node, settings ) );
		ExpectOk( graph.Connect( { AddParameterNode( X_PARAMETER, x ), 0 }, { node, 0 } ) );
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

	/** Returns the index of a node of the root graph in the saved network. */
	[[nodiscard]] uint32_t GetSavedIndex( cmf::AnimationNodeId node ) const
	{
		const auto layout = builder.GetSaveLayout();
		const auto& nodes = layout[0].nodes;
		return static_cast<uint32_t>( std::find( nodes.begin(), nodes.end(), node ) - nodes.begin() );
	}

	/** Returns the smoothed x value of a Blend1D node of the root graph. */
	[[nodiscard]] float GetInput( cmf::AnimationNetworkInstance& instance, cmf::AnimationNodeId node ) const
	{
		float value = 0.f;
		float target = 0.f;
		EXPECT_TRUE( instance.GetDebugView().GetBlend1DInput( 0, GetSavedIndex( node ), value, target ) );
		return value;
	}

	/** Returns the x input value of a Blend1D node of the root graph before smoothing. */
	[[nodiscard]] float GetTarget( cmf::AnimationNetworkInstance& instance, cmf::AnimationNodeId node ) const
	{
		float value = 0.f;
		float target = 0.f;
		EXPECT_TRUE( instance.GetDebugView().GetBlend1DInput( 0, GetSavedIndex( node ), value, target ) );
		return target;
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

// Weights and speed

TEST( Blend1DWeights, FollowTheDocumentedExample )
{
	const std::vector<float> positions = { MOVE_X, LIFT_X, SLOW_X };
	ExpectWeights( cmf::GetBlend1DWeights( positions, BELOW_MOVE_X ), { 1.f, 0.f, 0.f } );
	ExpectWeights( cmf::GetBlend1DWeights( positions, MOVE_X ), { 1.f, 0.f, 0.f } );
	ExpectWeights( cmf::GetBlend1DWeights( positions, BETWEEN_MOVE_AND_LIFT_X ), { HALF, HALF, 0.f } );
	ExpectWeights( cmf::GetBlend1DWeights( positions, NEAR_LIFT_X ), { 0.f, FOUR_FIFTHS, FIFTH } );
	ExpectWeights( cmf::GetBlend1DWeights( positions, TWICE_RANGE_MAX ), { 0.f, 0.f, 1.f } );
}

TEST( Blend1DWeights, AcceptPositionsInAnyOrder )
{
	ExpectWeights( cmf::GetBlend1DWeights( { LIFT_X, SLOW_X, MOVE_X }, NEAR_LIFT_X ), { FOUR_FIFTHS, FIFTH, 0.f } );
	ExpectWeights( cmf::GetBlend1DWeights( { LIFT_X }, BELOW_MOVE_X ), { 1.f } );
	EXPECT_TRUE( cmf::GetBlend1DWeights( {}, BELOW_MOVE_X ).empty() );
}

TEST( Blend1DSpeedScale, ExtrapolatesOutsideTheRange )
{
	constexpr float minX = 10.f;
	constexpr float negativeMinX = -10.f;
	constexpr float negativeX = -20.f;
	EXPECT_FLOAT_EQ( cmf::GetBlend1DSpeedScale( TWICE_RANGE_MAX, 0.f, RANGE_MAX ), TWO );
	EXPECT_FLOAT_EQ( cmf::GetBlend1DSpeedScale( RANGE_MAX * HALF, 0.f, RANGE_MAX ), 1.f );
	EXPECT_FLOAT_EQ( cmf::GetBlend1DSpeedScale( minX * HALF, minX, RANGE_MAX ), HALF );
	// The speed doesn't go below zero
	EXPECT_FLOAT_EQ( cmf::GetBlend1DSpeedScale( negativeX, minX, RANGE_MAX ), 0.f );
	// A bound of zero disables the extrapolation on its side
	EXPECT_FLOAT_EQ( cmf::GetBlend1DSpeedScale( negativeX, 0.f, RANGE_MAX ), 1.f );
	EXPECT_FLOAT_EQ( cmf::GetBlend1DSpeedScale( TWICE_RANGE_MAX, BELOW_MOVE_X, 0.f ), 1.f );
	// Negative bounds scale by the ratio as well
	EXPECT_FLOAT_EQ( cmf::GetBlend1DSpeedScale( negativeX, negativeMinX, RANGE_MAX ), TWO );
}

// Builder

TEST_F( Blend1DFixture, TheXInputIsNamedByTheNode )
{
	const auto node = graph.AddNode( cmf::AnimationNodeType::Blend1D );
	EXPECT_EQ( graph.GetInputName( { node, 0 } ), "x" );
	EXPECT_EQ( graph.GetInputName( { node, 1 } ), "loop" );
	EXPECT_EQ( graph.GetInputName( { node, 2 } ), "speed" );
	auto settings = ExampleSettings();
	settings.inputName = "speedX";
	ExpectOk( graph.SetBlend1D( node, settings ) );
	EXPECT_EQ( graph.GetInputName( { node, 0 } ), "speedX" );
	settings.inputName.clear();
	ExpectOk( graph.SetBlend1D( node, settings ) );
	EXPECT_EQ( graph.GetInputName( { node, 0 } ), "x" );
}

TEST_F( Blend1DFixture, InvalidSmoothingModesAreRejected )
{
	const auto node = graph.AddNode( cmf::AnimationNodeType::Blend1D );
	auto settings = ExampleSettings();
	settings.smoothing = static_cast<cmf::AnimationBlendSmoothing>( 3 ); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange): tests that invalid modes are rejected
	EXPECT_FALSE( graph.SetBlend1D( node, settings ) );
	EXPECT_TRUE( graph.GetSettings<cmf::AnimationBlend1DSettings>( node )->entries.empty() );
}

TEST_F( Blend1DFixture, AnimationAssetsAreReferencedWhileTheNodeUsesThem )
{
	const auto node = graph.AddNode( cmf::AnimationNodeType::Blend1D );
	auto settings = ExampleSettings();
	settings.entries[0].assetPath = OTHER_ASSET_PATH;
	ExpectOk( graph.SetBlend1D( node, settings ) );
	EXPECT_EQ( loader.GetReferenceBalance( OTHER_ASSET_PATH ), 1 );
	settings.entries.erase( settings.entries.begin() );
	ExpectOk( graph.SetBlend1D( node, settings ) );
	EXPECT_EQ( loader.GetReferenceBalance( OTHER_ASSET_PATH ), 0 );
	settings.entries[0].assetPath = OTHER_ASSET_PATH;
	ExpectOk( graph.SetBlend1D( node, settings ) );
	EXPECT_EQ( loader.GetReferenceBalance( OTHER_ASSET_PATH ), 1 );
	EXPECT_TRUE( graph.RemoveNode( node ) );
	EXPECT_EQ( loader.GetReferenceBalance( OTHER_ASSET_PATH ), 0 );
}

TEST_F( Blend1DFixture, ProblemsAreReported )
{
	auto settings = ExampleSettings();
	settings.entries[1].x = MOVE_X;
	settings.minX = SLOW_X;
	settings.smoothingTime = -1.f;
	const auto node = AddBlend1D( settings, 0.f );
	ExpectOk( graph.Connect( { node, 0 }, { output, 0 } ) );
	auto errors = builder.GetErrors();
	EXPECT_TRUE( Contains( errors, "several animations are at x" ) );
	EXPECT_TRUE( Contains( errors, "the minimum x must be less than the maximum x" ) );
	EXPECT_TRUE( Contains( errors, "the smoothing time must not be negative" ) );

	// The loaded network reports the same errors and isn't played
	ExpectOk( network.Load( SaveNetwork( builder ) ) );
	errors = network.GetErrors();
	EXPECT_TRUE( Contains( errors, "several animations are at x" ) );
	EXPECT_TRUE( Contains( errors, "the minimum x must be less than the maximum x" ) );
	EXPECT_TRUE( Contains( errors, "the smoothing time must not be negative" ) );
	EXPECT_FALSE( network.IsReady() );

	settings = ExampleSettings();
	settings.extrapolateSpeed = true;
	settings.maxX = LIFT_X;
	settings.entries.push_back( { "", "", TWICE_RANGE_MAX } );
	ExpectOk( graph.SetBlend1D( node, settings ) );
	EXPECT_TRUE( builder.GetErrors().empty() );
	const auto warnings = builder.GetWarnings();
	EXPECT_TRUE( Contains( warnings, "animations outside the x range play at an extrapolated speed" ) );
	EXPECT_TRUE( Contains( warnings, "animation #3: no animation asset is set" ) );

	settings.entries.clear();
	ExpectOk( graph.SetBlend1D( node, settings ) );
	EXPECT_TRUE( Contains( builder.GetWarnings(), "no animations are set" ) );
}

TEST_F( Blend1DFixture, SavedAnimationsAreSortedByPosition )
{
	auto settings = ExampleSettings();
	std::reverse( settings.entries.begin(), settings.entries.end() );
	settings.inputName = "speedX";
	settings.synchronized = true;
	settings.smoothing = cmf::AnimationBlendSmoothing::EaseInOut;
	settings.smoothingTime = TWO;
	LoadNetwork( AddBlend1D( settings, 0.f ) );

	const auto& data = *network.GetData();
	ASSERT_EQ( data.graphs[0].blend1DNodes.size(), 1u );
	const auto& saved = data.graphs[0].blend1DNodes[0];
	ASSERT_EQ( saved.entries.size(), 3u );
	EXPECT_EQ( saved.entries[0].x, MOVE_X );
	EXPECT_EQ( cmf::ToStdString( saved.entries[0].animationName ), MOVE_ANIMATION );
	EXPECT_EQ( saved.entries[2].x, SLOW_X );
	EXPECT_EQ( cmf::ToStdString( saved.inputName ), "speedX" );
	EXPECT_EQ( saved.flags, cmf::can::BLEND_1D_SYNCHRONIZED );
	EXPECT_EQ( saved.smoothing, cmf::can::BlendSmoothing::EaseInOut );
	EXPECT_EQ( saved.smoothingTime, TWO );
	EXPECT_EQ( saved.minX, BELOW_MOVE_X );
	EXPECT_EQ( saved.maxX, SLOW_X );
}

TEST_F( Blend1DFixture, EmbeddedAnimationsAreStoredInTheFile )
{
	ExpectOk( builder.EmbedAsset( OTHER_ASSET_PATH, asset.BuildCmfFile() ) );
	auto settings = ExampleSettings();
	settings.entries[1].assetPath = OTHER_ASSET_PATH;
	LoadNetwork( AddBlend1D( settings, NEAR_LIFT_X ) );
	const auto& saved = network.GetData()->graphs[0].blend1DNodes[0];
	EXPECT_EQ( saved.entries[1].assetIndex, cmf::can::NO_INDEX );
	EXPECT_NE( saved.entries[1].embeddedAnimation, cmf::can::NO_INDEX );
	EXPECT_NE( saved.entries[0].assetIndex, cmf::can::NO_INDEX );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPose( instance, Blend( LIFT_INDEX, HALF, SLOW_INDEX, HALF, FIFTH ) );
}

TEST_F( Blend1DFixture, InvalidSmoothingModesInFilesAreRejected )
{
	LoadNetwork( AddBlend1D( ExampleSettings(), 0.f ) );
	auto file = SaveNetwork( builder );
	GetNetworkData( file ).graphs[0].blend1DNodes[0].smoothing = static_cast<cmf::can::BlendSmoothing>( 3 ); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange): tests that invalid modes are rejected
	UpdateCrc( file );
	EXPECT_FALSE( cmf::can::ValidateFile( file.data(), file.size() ) );
}

// Evaluation

TEST_F( Blend1DFixture, BlendsTheNeighborsOfTheInput )
{
	const auto node = AddBlend1D( ExampleSettings(), BETWEEN_MOVE_AND_LIFT_X );
	LoadNetwork( node );

	cmf::AnimationNetworkInstance instance( network );
	const auto x = instance.FindParameter( X_PARAMETER );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPose( instance, Blend( MOVE_INDEX, HALF, LIFT_INDEX, HALF, HALF ) );
	EXPECT_FLOAT_EQ( GetInput( instance, node ), BETWEEN_MOVE_AND_LIFT_X );

	// Each animation keeps its own playhead
	instance.SetParameter( x, NEAR_LIFT_X );
	instance.Update( 1.f );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPose( instance, Blend( LIFT_INDEX, ONE_AND_A_HALF, SLOW_INDEX, ONE_AND_A_HALF, FIFTH ) );

	// Outside the positions, the animation at the end has full weight
	instance.SetParameter( x, BELOW_MOVE_X );
	instance.Update( 1.f );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPose( instance, Sample( MOVE_INDEX, HALF ) );
	instance.SetParameter( x, TWICE_RANGE_MAX );
	instance.Update( 0.f );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPose( instance, Sample( SLOW_INDEX, ONE_AND_A_HALF + 1.f ) );
}

TEST_F( Blend1DFixture, NodesWithoutAnimationsPlayTheRestPose )
{
	cmf::AnimationBlend1DSettings settings;
	settings.entries = { { "", "", 0.f }, { ASSET_PATH, MOVE_ANIMATION, 1.f } };
	LoadNetwork( AddBlend1D( settings, HALF ) );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 1.f );
	ASSERT_TRUE( instance.Evaluate() );
	cmf::SkeletonPose expected;
	cmf::BlendPoses( expected, RestPose(), Sample( MOVE_INDEX, 1.f ), HALF );
	ExpectPose( instance, expected );
}

TEST_F( Blend1DFixture, SynchronizedAnimationsShareABlendedCycle )
{
	auto settings = ExampleSettings();
	settings.synchronized = true;
	LoadNetwork( AddBlend1D( settings, BETWEEN_LIFT_AND_SLOW_X ) );

	// Lift (2 s) and Slow (4 s) have the same weight, so a cycle takes 3 seconds
	cmf::AnimationNetworkInstance instance( network );
	instance.Update( ONE_AND_A_HALF );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPose( instance, Blend( LIFT_INDEX, 1.f, SLOW_INDEX, TWO, HALF ) );
	instance.Update( ONE_AND_A_HALF );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPose( instance, Blend( LIFT_INDEX, 0.f, SLOW_INDEX, 0.f, HALF ) );
}

TEST_F( Blend1DFixture, SpeedIsExtrapolatedOutsideTheRange )
{
	cmf::AnimationBlend1DSettings settings;
	settings.entries = { { ASSET_PATH, MOVE_ANIMATION, MOVE_X }, { ASSET_PATH, SLOW_ANIMATION, RANGE_MAX } };
	settings.minX = 0.f;
	settings.maxX = RANGE_MAX;
	settings.extrapolateSpeed = true;
	LoadNetwork( AddBlend1D( settings, TWICE_RANGE_MAX ) );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPose( instance, Sample( SLOW_INDEX, 1.f ) );

	// Inside the range the speed is not changed, and the speed input still applies
	instance.SetParameter( instance.FindParameter( X_PARAMETER ), RANGE_MAX );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPose( instance, Sample( SLOW_INDEX, ONE_AND_A_HALF ) );
}

TEST_F( Blend1DFixture, WithoutSmoothingTimeTheInputIsUsedAsIs )
{
	cmf::AnimationBlend1DSettings settings;
	settings.entries = { { ASSET_PATH, MOVE_ANIMATION, 0.f }, { ASSET_PATH, LIFT_ANIMATION, TEN } };
	settings.maxX = TEN;
	EXPECT_EQ( settings.smoothingTime, 0.f );
	const auto node = AddBlend1D( settings, 0.f );
	LoadNetwork( node );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 0.f );
	ASSERT_TRUE( instance.Evaluate() );
	instance.SetParameter( instance.FindParameter( X_PARAMETER ), TEN );
	instance.Update( 0.f );
	EXPECT_FLOAT_EQ( GetInput( instance, node ), TEN );
}

TEST_F( Blend1DFixture, LinearSmoothingCrossesTheRangeInTheSmoothingTime )
{
	cmf::AnimationBlend1DSettings settings;
	settings.entries = { { ASSET_PATH, MOVE_ANIMATION, 0.f }, { ASSET_PATH, LIFT_ANIMATION, TEN } };
	settings.minX = 0.f;
	settings.maxX = TEN;
	settings.smoothing = cmf::AnimationBlendSmoothing::Linear;
	settings.smoothingTime = 1.f;
	const auto node = AddBlend1D( settings, 0.f );
	LoadNetwork( node );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 0.f );
	ASSERT_TRUE( instance.Evaluate() );
	instance.SetParameter( instance.FindParameter( X_PARAMETER ), TEN );
	// Update( 0 ) doesn't move the smoothed value
	instance.Update( 0.f );
	EXPECT_FLOAT_EQ( GetInput( instance, node ), 0.f );
	instance.Update( QUARTER );
	EXPECT_FLOAT_EQ( GetInput( instance, node ), TEN * QUARTER );
	EXPECT_FLOAT_EQ( GetTarget( instance, node ), TEN );
	ASSERT_TRUE( instance.Evaluate() );
	ExpectPose( instance, Blend( MOVE_INDEX, QUARTER, LIFT_INDEX, QUARTER, QUARTER ) );
	instance.Update( QUARTER );
	EXPECT_FLOAT_EQ( GetInput( instance, node ), TEN * HALF );
	instance.Update( 1.f );
	EXPECT_FLOAT_EQ( GetInput( instance, node ), TEN );
}

TEST_F( Blend1DFixture, EaseInOutSmoothingIsLimitedAndDoesNotOvershoot )
{
	cmf::AnimationBlend1DSettings settings;
	settings.entries = { { ASSET_PATH, MOVE_ANIMATION, 0.f }, { ASSET_PATH, LIFT_ANIMATION, TEN } };
	settings.minX = 0.f;
	settings.maxX = TEN;
	settings.smoothing = cmf::AnimationBlendSmoothing::EaseInOut;
	settings.smoothingTime = 1.f;
	const auto node = AddBlend1D( settings, 0.f );
	LoadNetwork( node );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 0.f );
	ASSERT_TRUE( instance.Evaluate() );
	instance.SetParameter( instance.FindParameter( X_PARAMETER ), TEN );
	constexpr float step = 0.05f;
	constexpr int steps = 200;
	float previous = 0.f;
	float firstStep = 0.f;
	bool monotonic = true;
	bool limited = true;
	for( int i = 0; i < steps; ++i )
	{
		instance.Update( step );
		const float x = GetInput( instance, node );
		monotonic = monotonic && x >= previous;
		limited = limited && x - previous <= TEN * step + EPSILON && x <= TEN;
		firstStep = i == 0 ? x : firstStep;
		previous = x;
	}
	EXPECT_TRUE( monotonic );
	EXPECT_TRUE( limited );
	// It starts slowly and arrives at the target
	EXPECT_LT( firstStep, TEN * step );
	EXPECT_NEAR( previous, TEN, EPSILON );
}

TEST_F( Blend1DFixture, InactiveNodesTakeTheInputWithoutSmoothing )
{
	cmf::AnimationBlend1DSettings settings;
	settings.entries = { { ASSET_PATH, MOVE_ANIMATION, 0.f }, { ASSET_PATH, LIFT_ANIMATION, TEN } };
	settings.minX = 0.f;
	settings.maxX = TEN;
	settings.smoothing = cmf::AnimationBlendSmoothing::Linear;
	settings.smoothingTime = TEN;
	const auto blend = AddBlend1D( settings, 0.f );
	const auto selector = graph.AddNode( cmf::AnimationNodeType::Switch );
	ExpectOk( graph.Connect( { AddParameterNode( "active", 0.f ), 0 }, { selector, 0 } ) );
	ExpectOk( graph.Connect( { graph.AddNode( cmf::AnimationNodeType::RestPose ), 0 }, { selector, 1 } ) );
	ExpectOk( graph.Connect( { blend, 0 }, { selector, 2 } ) );
	LoadNetwork( selector );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 0.f );
	instance.SetParameter( instance.FindParameter( X_PARAMETER ), TEN );
	instance.Update( TENTH );
	EXPECT_FLOAT_EQ( GetInput( instance, blend ), TEN );
	instance.SetParameter( instance.FindParameter( "active" ), 1.f );
	instance.Update( TENTH );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_FLOAT_EQ( GetInput( instance, blend ), TEN );
	// Active nodes smooth the changes
	instance.SetParameter( instance.FindParameter( X_PARAMETER ), 0.f );
	instance.Update( TENTH );
	EXPECT_FLOAT_EQ( GetInput( instance, blend ), TEN - TENTH );
}

TEST_F( Blend1DFixture, NonLoopingNodesFinishTheirState )
{
	const auto machine = graph.AddNode( cmf::AnimationNodeType::StateMachine );
	for( const bool synchronized : { true, false } )
	{
		const auto state = graph.AddState( machine, synchronized ? "Synchronized" : "Independent" );
		auto& stateGraph = *graph.GetStateGraph( machine, state );
		auto settings = ExampleSettings();
		settings.synchronized = synchronized;
		const auto blend = stateGraph.AddNode( cmf::AnimationNodeType::Blend1D );
		ExpectOk( stateGraph.SetBlend1D( blend, settings ) );
		ExpectOk( stateGraph.SetInputConstant( { blend, 0 }, BETWEEN_LIFT_AND_SLOW_X ) );
		ExpectOk( stateGraph.SetInputConstant( { blend, 1 }, 0.f ) );
		ExpectOk( stateGraph.Connect( { blend, 0 }, { stateGraph.AddNode( cmf::AnimationNodeType::Output ), 0 } ) );
	}
	cmf::AnimationTransition transition;
	transition.fromState = 0;
	transition.toState = 1;
	transition.condition = cmf::AnimationTransitionCondition::AnimationFinished;
	EXPECT_NE( graph.AddTransition( machine, transition ), cmf::AnimationGraphBuilder::INVALID_INDEX );
	LoadNetwork( machine );
	const auto machineIndex = GetSavedIndex( machine );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 0.f );
	instance.Evaluate();
	// The blended cycle of the synchronized state takes 3 seconds
	instance.Update( TWO );
	instance.Evaluate();
	EXPECT_EQ( instance.GetDebugView().GetCurrentState( 0, machineIndex ), 0u );
	instance.Update( 1.f );
	instance.Evaluate();
	EXPECT_EQ( instance.GetDebugView().GetCurrentState( 0, machineIndex ), 1u );
	// The animations of the entered state restart
	ExpectPose( instance, Blend( LIFT_INDEX, 0.f, SLOW_INDEX, 0.f, HALF ) );
}
}
