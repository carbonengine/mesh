// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"

#include "cmf/animation.h"
#include "cmf/animationnetworkinstance.h"
#include "networktestutils.h"

#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace networktest
{
namespace
{

constexpr float EPSILON = 0.0001f;
constexpr float QUARTER = 0.25f;
constexpr float HALF = 0.5f;
constexpr float ONE_AND_HALF = 1.5f;

constexpr const char* SMILE_ANIMATION = "SmileAnimation";
constexpr const char* BLINK_ANIMATION = "BlinkAnimation";
constexpr const char* JAW_ANIMATION = "JawAnimation";
constexpr const char* FROWN_ANIMATION = "FrownAnimation";
constexpr const char* SPEED_ANIMATION = "SpeedAnimation";
constexpr const char* BLINK = "blink";
constexpr const char* JAW = "jaw";
constexpr const char* SMILE = "smile";
constexpr const char* FROWN = "frown";
constexpr const char* FOOTSTEP = "footstep";
constexpr const char* RUNTIME_NODE = "Runtime";
constexpr const char* OUTER_RUNTIME_NODE = "Outer";

/** Returns the sorted names of the blend shapes of the test animations. */
std::vector<std::string> AllShapes()
{
	return { BLINK, JAW, SMILE };
}

/** Weight of the smile blend shape in the Blink animation at all times. */
constexpr float BLINK_SMILE_WEIGHT = 0.5f;
/** Values of the Other curves of the Speed animation: smile goes from 0 to SPEED_SMILE_END, footstep stays at
* SPEED_FOOTSTEP. Both are outside of the range of blend shape weights. */
constexpr float SPEED_SMILE_END = 4.f;
constexpr float SPEED_FOOTSTEP = -2.f;

constexpr auto MORPH_TARGET = cmf::AnimationChannelTargetType::MorphTarget;
constexpr auto OTHER = cmf::AnimationChannelTargetType::Other;

void ExpectOk( const cmf::ValidationResult& result )
{
	EXPECT_TRUE( result ) << result.error;
}

/** Adds animations with scalar curve channels to the test asset:
* - SmileAnimation: smile goes from 0 to 1 over ANIMATION_DURATION, and the Child bone moves like in Move.
* - BlinkAnimation: blink goes from 0 to 1 over ANIMATION_DURATION, smile stays at BLINK_SMILE_WEIGHT.
* - JawAnimation: jaw stays at 1; it has no bone channels.
* - FrownAnimation: frown stays at 1 and jaw at 0.5; it has no bone channels.
* - SpeedAnimation: the Other curve smile goes from 0 to SPEED_SMILE_END over ANIMATION_DURATION, the Other curve
*   footstep stays at SPEED_FOOTSTEP and the blend shape smile at 1. It also has Other channels that are not scalar
*   curves: one with three values per key and one without a target name. It has no bone channels. */
void AddScalarCurveAnimations( TestAsset& asset )
{
	auto& allocator = asset.allocator;
	const auto addCurve = [&allocator]( cmf::Animation& animation, cmf::AnimationChannelTargetType type, const char* target, const void* values, uint8_t dimension ) {
		const std::vector<float> knots = { 0.f, ANIMATION_DURATION };
		cmf::AnimationCurve curve;
		curve.valueDimension = dimension;
		curve.interpolation = cmf::Interpolation::Linear;
		curve.knotType = cmf::ElementType::Float32;
		curve.valueType = cmf::ElementType::Float32;
		curve.knotCount = static_cast<uint32_t>( knots.size() );
		curve.knots = allocator.AllocateSpan<uint8_t>( knots.size() * sizeof( float ) );
		std::memcpy( curve.knots.data(), knots.data(), knots.size() * sizeof( float ) );
		const size_t valueSize = knots.size() * dimension * sizeof( float );
		curve.values = allocator.AllocateSpan<uint8_t>( valueSize );
		std::memcpy( curve.values.data(), values, valueSize );

		cmf::AnimationChannel channel;
		channel.target = allocator.AllocateString( target );
		channel.targetType = type;
		channel.curveIndex = static_cast<uint32_t>( animation.curves.size() );
		cmf::Modify( animation.channels, allocator ).push_back( channel );
		cmf::Modify( animation.curves, allocator ).push_back( curve );
	};
	const auto addValues = [&addCurve]( cmf::Animation& animation, cmf::AnimationChannelTargetType type, const char* target, float start, float end ) {
		const std::vector<float> values = { start, end };
		addCurve( animation, type, target, values.data(), 1 );
	};
	const auto addWeights = [&addValues]( cmf::Animation& animation, const char* shape, float start, float end ) {
		addValues( animation, MORPH_TARGET, shape, start, end );
	};
	const auto makeAnimation = [&allocator]( const char* name ) {
		cmf::Animation animation;
		animation.name = allocator.AllocateString( name );
		animation.duration = ANIMATION_DURATION;
		return animation;
	};

	auto smile = makeAnimation( SMILE_ANIMATION );
	const std::vector<Vector3> positions = { MovePosition( 0.f ), MovePosition( ANIMATION_DURATION ) };
	addCurve( smile, cmf::AnimationChannelTargetType::BonePosition, "Child", positions.data(), 3 );
	addWeights( smile, SMILE, 0.f, 1.f );
	auto blink = makeAnimation( BLINK_ANIMATION );
	addWeights( blink, BLINK, 0.f, 1.f );
	addWeights( blink, SMILE, BLINK_SMILE_WEIGHT, BLINK_SMILE_WEIGHT );
	auto jaw = makeAnimation( JAW_ANIMATION );
	addWeights( jaw, JAW, 1.f, 1.f );
	auto frown = makeAnimation( FROWN_ANIMATION );
	addWeights( frown, FROWN, 1.f, 1.f );
	addWeights( frown, JAW, HALF, HALF );
	auto speed = makeAnimation( SPEED_ANIMATION );
	addValues( speed, OTHER, SMILE, 0.f, SPEED_SMILE_END );
	addValues( speed, OTHER, FOOTSTEP, SPEED_FOOTSTEP, SPEED_FOOTSTEP );
	addWeights( speed, SMILE, 1.f, 1.f );
	const std::vector<Vector3> vectors = { { 1.f, 2.f, 3.f }, { 1.f, 2.f, 3.f } };
	addCurve( speed, OTHER, "vector", vectors.data(), 3 );
	addValues( speed, OTHER, "", 1.f, 1.f );
	auto animations = cmf::Modify( asset.data.animations, allocator );
	animations.push_back( smile );
	animations.push_back( blink );
	animations.push_back( jaw );
	animations.push_back( frown );
	animations.push_back( speed );
}

/** Builds a network with the builder, saves it and loads it as a runtime network. */
struct ScalarCurveFixture : public ::testing::Test
{
	TestAsset asset;
	FakeLoader loader;
	cmf::AnimationNetworkBuilder builder{ loader };
	cmf::AnimationGraphBuilder& graph = builder.GetRootGraph();
	cmf::AnimationNodeId output;
	cmf::AnimationNetwork network{ loader };

	ScalarCurveFixture()
	{
		AddScalarCurveAnimations( asset );
		loader.AddAsset( ASSET_PATH, &asset.data );
		output = SetUpNetwork( builder );
	}

	static cmf::AnimationNodeId AddSample( cmf::AnimationGraphBuilder& owner, const char* animation )
	{
		const auto node = owner.AddNode( cmf::AnimationNodeType::AnimationSample );
		ExpectOk( owner.SetAnimation( node, ASSET_PATH, animation ) );
		return node;
	}

	cmf::AnimationNodeId AddSample( const char* animation )
	{
		return AddSample( graph, animation );
	}

	void Connect( cmf::AnimationNodeId from, cmf::AnimationNodeId to, uint32_t socket )
	{
		ExpectOk( graph.Connect( { from, 0 }, { to, socket } ) );
	}

	/** Adds a Blend node blending a into b by alpha. */
	cmf::AnimationNodeId AddBlend( cmf::AnimationNodeId a, cmf::AnimationNodeId b, float alpha )
	{
		const auto blend = graph.AddNode( cmf::AnimationNodeType::Blend );
		Connect( a, blend, 0 );
		Connect( b, blend, 1 );
		ExpectOk( graph.SetInputConstant( { blend, 2 }, alpha ) );
		return blend;
	}

	void LoadNetwork( cmf::AnimationNodeId result )
	{
		Connect( result, output, 0 );
		const auto errors = builder.GetErrors();
		EXPECT_TRUE( errors.empty() ) << ( errors.empty() ? "" : errors[0] );
		ExpectOk( network.Load( SaveNetwork( builder ) ) );
		const auto runtimeErrors = network.GetErrors();
		EXPECT_TRUE( network.IsReady() ) << ( runtimeErrors.empty() ? "" : runtimeErrors[0] );
	}

	/** Returns the evaluated weight of a blend shape, or -1 if the network doesn't animate it. */
	[[nodiscard]] float GetWeight( const cmf::AnimationNetworkInstance& instance, std::string_view name ) const
	{
		const auto* weights = instance.GetScalarCurveValues();
		for( uint32_t i = 0; i < network.GetScalarCurveCount(); ++i )
		{
			if( network.GetScalarCurveName( i ) == name )
			{
				return weights == nullptr ? -1.f : weights[i];
			}
		}
		return -1.f;
	}

	/** Returns the evaluated value of a scalar curve of an instance, including the scalar curves runtime animations
	* added, or -1 if the instance doesn't have it. */
	[[nodiscard]] static float GetValue( const cmf::AnimationNetworkInstance& instance, cmf::AnimationChannelTargetType type, std::string_view name )
	{
		const auto* values = instance.GetScalarCurveValues();
		for( uint32_t i = 0; i < instance.GetScalarCurveCount(); ++i )
		{
			if( instance.GetScalarCurveType( i ) == type && instance.GetScalarCurveName( i ) == name )
			{
				return values == nullptr ? -1.f : values[i];
			}
		}
		return -1.f;
	}

	/** Returns the types of the scalar curves of a network or an instance. */
	template <typename Source>
	[[nodiscard]] static std::vector<cmf::AnimationChannelTargetType> GetTypes( const Source& source )
	{
		std::vector<cmf::AnimationChannelTargetType> types;
		types.reserve( source.GetScalarCurveCount() );
		for( uint32_t i = 0; i < source.GetScalarCurveCount(); ++i )
		{
			types.push_back( source.GetScalarCurveType( i ) );
		}
		return types;
	}

	[[nodiscard]] std::vector<std::string> GetNames() const
	{
		std::vector<std::string> names;
		names.reserve( network.GetScalarCurveCount() );
		for( uint32_t i = 0; i < network.GetScalarCurveCount(); ++i )
		{
			names.emplace_back( network.GetScalarCurveName( i ) );
		}
		return names;
	}

	/** Adds a RuntimeAnimation node playing over an input. */
	cmf::AnimationNodeId AddRuntimeNode( cmf::AnimationNodeId input, const char* name = RUNTIME_NODE )
	{
		const auto runtime = graph.AddNode( cmf::AnimationNodeType::RuntimeAnimation );
		ExpectOk( graph.SetRuntimeAnimationName( runtime, name ) );
		Connect( input, runtime, 0 );
		return runtime;
	}

	/** Prepares an animation of the test asset for the RuntimeAnimation nodes of the network. */
	[[nodiscard]] std::shared_ptr<const cmf::RuntimeAnimation> Prepare( std::string_view name ) const
	{
		for( const auto& animation : asset.data.animations )
		{
			if( cmf::ToStdStringView( animation.name ) == name )
			{
				auto prepared = network.PrepareRuntimeAnimation( animation );
				EXPECT_NE( prepared, nullptr );
				return prepared;
			}
		}
		ADD_FAILURE() << "No animation " << name;
		return nullptr;
	}

	/** Plays an animation of the test asset in a loop on a RuntimeAnimation node, at full weight at once. */
	void Play( cmf::AnimationNetworkInstance& instance, std::string_view animation, const char* node = RUNTIME_NODE ) const
	{
		cmf::AnimationNetworkInstance::RuntimeAnimationSettings settings;
		settings.loop = true;
		EXPECT_TRUE( instance.PlayRuntimeAnimation( instance.FindRuntimeAnimationNode( node ), Prepare( animation ), settings ) );
	}

	/** Returns the evaluated weight of a blend shape of an instance, including the blend shapes runtime animations
	* added, or -1 if the instance doesn't have it. */
	[[nodiscard]] static float GetInstanceWeight( const cmf::AnimationNetworkInstance& instance, std::string_view name )
	{
		const auto* weights = instance.GetScalarCurveValues();
		for( uint32_t i = 0; i < instance.GetScalarCurveCount(); ++i )
		{
			if( instance.GetScalarCurveName( i ) == name )
			{
				return weights == nullptr ? -1.f : weights[i];
			}
		}
		return -1.f;
	}

	/** Updates an instance by time and evaluates it. */
	static void UpdateAndEvaluate( cmf::AnimationNetworkInstance& instance, float time )
	{
		instance.Update( time );
		EXPECT_TRUE( instance.Evaluate() );
	}

	/** Creates an instance, updates it by time and evaluates it. */
	[[nodiscard]] cmf::AnimationNetworkInstance Evaluate( float time ) const
	{
		cmf::AnimationNetworkInstance instance( network );
		EXPECT_TRUE( instance.IsValid() );
		instance.Update( time );
		EXPECT_TRUE( instance.Evaluate() );
		return instance;
	}
};

}

TEST_F( ScalarCurveFixture, ScalarCurvesAreCollectedFromAllAnimationsAndSorted )
{
	// The Jaw sample doesn't contribute to the output, but its blend shape is part of the pose
	const auto blend = AddBlend( AddSample( SMILE_ANIMATION ), AddSample( BLINK_ANIMATION ), HALF );
	LoadNetwork( AddBlend( blend, AddSample( JAW_ANIMATION ), 0.f ) );
	EXPECT_EQ( GetNames(), AllShapes() );
	EXPECT_EQ( network.GetScalarCurveName( network.GetScalarCurveCount() ), "" );
	const auto instance = Evaluate( 0.f );
	EXPECT_EQ( instance.GetScalarCurveCount(), AllShapes().size() );
}

TEST_F( ScalarCurveFixture, NetworkWithoutScalarCurvesHasNoWeights )
{
	LoadNetwork( AddSample( MOVE_ANIMATION ) );
	EXPECT_EQ( network.GetScalarCurveCount(), 0u );
	const auto instance = Evaluate( 1.f );
	EXPECT_EQ( instance.GetScalarCurveValues(), nullptr );
	EXPECT_NE( instance.GetLocalTransforms(), nullptr );
}

TEST_F( ScalarCurveFixture, WeightsAreUnavailableBeforeEvaluate )
{
	LoadNetwork( AddSample( SMILE_ANIMATION ) );
	cmf::AnimationNetworkInstance instance( network );
	EXPECT_EQ( instance.GetScalarCurveValues(), nullptr );
	instance.Update( 1.f );
	EXPECT_EQ( instance.GetScalarCurveValues(), nullptr );
	EXPECT_TRUE( instance.Evaluate() );
	EXPECT_NE( instance.GetScalarCurveValues(), nullptr );
}

TEST_F( ScalarCurveFixture, SampleSetsAnimatedWeightsAndZeroesTheOthers )
{
	// Blink doesn't contribute, so the pose comes from Smile alone
	LoadNetwork( AddBlend( AddSample( SMILE_ANIMATION ), AddSample( BLINK_ANIMATION ), 0.f ) );
	const auto instance = Evaluate( 1.f );
	EXPECT_NEAR( GetWeight( instance, SMILE ), HALF, EPSILON );
	EXPECT_NEAR( GetWeight( instance, BLINK ), 0.f, EPSILON );
	// Bones are sampled as before
	EXPECT_NEAR( instance.GetLocalTransforms()[CHILD_BONE].position.x, MovePosition( 1.f ).x, EPSILON );
}

TEST_F( ScalarCurveFixture, RestPoseHasZeroWeights )
{
	LoadNetwork( AddBlend( graph.AddNode( cmf::AnimationNodeType::RestPose ), AddSample( SMILE_ANIMATION ), 0.f ) );
	const auto instance = Evaluate( 1.f );
	EXPECT_EQ( GetWeight( instance, SMILE ), 0.f );
}

TEST_F( ScalarCurveFixture, BlendInterpolatesWeights )
{
	LoadNetwork( AddBlend( AddSample( SMILE_ANIMATION ), AddSample( BLINK_ANIMATION ), QUARTER ) );
	const auto instance = Evaluate( 1.f );
	// Smile is 0.5 in both animations at 1 s; blink is 0 in Smile and 0.5 in Blink
	EXPECT_NEAR( GetWeight( instance, SMILE ), HALF, EPSILON );
	EXPECT_NEAR( GetWeight( instance, BLINK ), QUARTER * HALF, EPSILON );
}

TEST_F( ScalarCurveFixture, AdditiveBlendAddsDifferencesWithoutClamping )
{
	const auto additive = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend );
	Connect( AddSample( BLINK_ANIMATION ), additive, 0 );
	Connect( graph.AddNode( cmf::AnimationNodeType::RestPose ), additive, 1 );
	Connect( AddSample( BLINK_ANIMATION ), additive, 2 );
	ExpectOk( graph.SetInputConstant( { additive, 3 }, 1.f ) );
	LoadNetwork( additive );
	const auto instance = Evaluate( ONE_AND_HALF );
	// Blink is 0.75 at 1.5 s in both the pose and the additive animation
	EXPECT_NEAR( GetWeight( instance, BLINK ), ONE_AND_HALF, EPSILON );
	EXPECT_NEAR( GetWeight( instance, SMILE ), 2.f * BLINK_SMILE_WEIGHT, EPSILON );
}

TEST_F( ScalarCurveFixture, BoneWeightsNodeWeightsScalarCurves )
{
	const auto weights = graph.AddNode( cmf::AnimationNodeType::BoneWeights );
	ExpectOk( graph.SetBoneWeights( weights, {}, 1.f ) );
	ExpectOk( graph.SetCurveWeights( weights, { { SMILE, HALF }, { "unknown", 1.f } }, QUARTER ) );
	const auto blend = AddBlend( graph.AddNode( cmf::AnimationNodeType::RestPose ), AddSample( BLINK_ANIMATION ), 1.f );
	Connect( weights, blend, 3 );
	LoadNetwork( blend );
	const auto instance = Evaluate( 1.f );
	EXPECT_NEAR( GetWeight( instance, SMILE ), HALF * BLINK_SMILE_WEIGHT, EPSILON );
	// Blink is not listed and uses the default weight
	EXPECT_NEAR( GetWeight( instance, BLINK ), QUARTER * HALF, EPSILON );
}

TEST_F( ScalarCurveFixture, BoneWeightsNodeWeightsBonesAndScalarCurvesSeparately )
{
	const auto weights = graph.AddNode( cmf::AnimationNodeType::BoneWeights );
	// Bones are fully weighted, blend shapes not at all
	ExpectOk( graph.SetBoneWeights( weights, {}, 1.f ) );
	const auto blend = AddBlend( graph.AddNode( cmf::AnimationNodeType::RestPose ), AddSample( SMILE_ANIMATION ), 1.f );
	Connect( weights, blend, 3 );
	LoadNetwork( blend );
	const auto instance = Evaluate( 1.f );
	EXPECT_EQ( GetWeight( instance, SMILE ), 0.f );
	EXPECT_NEAR( instance.GetLocalTransforms()[CHILD_BONE].position.x, MovePosition( 1.f ).x, EPSILON );
}

TEST_F( ScalarCurveFixture, NamedBoneWeightsNodeWeightsAllScalarCurvesAlike )
{
	const auto mask = graph.AddNode( cmf::AnimationNodeType::NamedBoneWeights );
	ExpectOk( graph.SetBoneMask( mask, MASK_NAME ) );
	ExpectOk( graph.SetMaskCurveWeight( mask, HALF ) );
	const auto blend = AddBlend( graph.AddNode( cmf::AnimationNodeType::RestPose ), AddSample( BLINK_ANIMATION ), 1.f );
	Connect( mask, blend, 3 );
	LoadNetwork( blend );
	const auto instance = Evaluate( 1.f );
	EXPECT_NEAR( GetWeight( instance, BLINK ), HALF * HALF, EPSILON );
	EXPECT_NEAR( GetWeight( instance, SMILE ), HALF * BLINK_SMILE_WEIGHT, EPSILON );
}

TEST_F( ScalarCurveFixture, NamedBoneWeightsNodeIgnoresScalarCurvesByDefault )
{
	const auto mask = graph.AddNode( cmf::AnimationNodeType::NamedBoneWeights );
	ExpectOk( graph.SetBoneMask( mask, MASK_NAME ) );
	const auto blend = AddBlend( graph.AddNode( cmf::AnimationNodeType::RestPose ), AddSample( BLINK_ANIMATION ), 1.f );
	Connect( mask, blend, 3 );
	LoadNetwork( blend );
	const auto instance = Evaluate( 1.f );
	EXPECT_EQ( GetWeight( instance, BLINK ), 0.f );
}

TEST_F( ScalarCurveFixture, Blend1DBlendsWeights )
{
	const auto node = graph.AddNode( cmf::AnimationNodeType::Blend1D );
	cmf::AnimationBlend1DSettings settings;
	settings.entries = { { ASSET_PATH, SMILE_ANIMATION, 0.f }, { ASSET_PATH, BLINK_ANIMATION, 1.f } };
	ExpectOk( graph.SetBlend1D( node, settings ) );
	ExpectOk( graph.SetInputConstant( { node, 0 }, QUARTER ) );
	LoadNetwork( node );
	const auto instance = Evaluate( 1.f );
	EXPECT_NEAR( GetWeight( instance, SMILE ), HALF, EPSILON );
	EXPECT_NEAR( GetWeight( instance, BLINK ), QUARTER * HALF, EPSILON );
}

TEST_F( ScalarCurveFixture, AdditiveBlend1DAddsDifferencesToTheBaseFrame )
{
	const auto node = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend1D );
	cmf::AnimationAdditiveBlend1DSettings settings;
	cmf::AnimationAdditiveBlend1DEntry entry;
	entry.assetPath = ASSET_PATH;
	entry.animationName = BLINK_ANIMATION;
	entry.basePose = cmf::AnimationAdditiveBasePose::AnimationFrame;
	entry.baseTime = HALF;
	settings.entries = { entry };
	ExpectOk( graph.SetAdditiveBlend1D( node, settings ) );
	Connect( AddSample( SMILE_ANIMATION ), node, 3 );
	ExpectOk( graph.SetInputConstant( { node, 4 }, 1.f ) );
	LoadNetwork( node );
	const auto instance = Evaluate( ONE_AND_HALF );
	// Blink is 0.25 at the base frame and 0.75 at 1.5 s; smile is constant in Blink and comes from Smile alone
	EXPECT_NEAR( GetWeight( instance, BLINK ), HALF, EPSILON );
	EXPECT_NEAR( GetWeight( instance, SMILE ), 0.75f, EPSILON ); // NOLINT(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers): smile of Smile at 1.5 s
}

TEST_F( ScalarCurveFixture, AdditiveBlend1DWithRestBaseAddsTheWeights )
{
	const auto node = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend1D );
	cmf::AnimationAdditiveBlend1DSettings settings;
	cmf::AnimationAdditiveBlend1DEntry entry;
	entry.assetPath = ASSET_PATH;
	entry.animationName = BLINK_ANIMATION;
	entry.basePose = cmf::AnimationAdditiveBasePose::RestPose;
	settings.entries = { entry };
	ExpectOk( graph.SetAdditiveBlend1D( node, settings ) );
	Connect( AddSample( SMILE_ANIMATION ), node, 3 );
	ExpectOk( graph.SetInputConstant( { node, 4 }, HALF ) );
	LoadNetwork( node );
	const auto instance = Evaluate( 1.f );
	EXPECT_NEAR( GetWeight( instance, BLINK ), HALF * HALF, EPSILON );
	EXPECT_NEAR( GetWeight( instance, SMILE ), HALF + HALF * BLINK_SMILE_WEIGHT, EPSILON );
}

TEST_F( ScalarCurveFixture, StateMachineCrossfadesWeights )
{
	cmf::AnimationParameter parameter;
	parameter.name = "go";
	parameter.maxValue = 1.f;
	builder.AddParameter( parameter );
	const auto machine = graph.AddNode( cmf::AnimationNodeType::StateMachine );
	for( const auto* animation : { SMILE_ANIMATION, BLINK_ANIMATION } )
	{
		const auto state = graph.AddState( machine, animation );
		auto& stateGraph = *graph.GetStateGraph( machine, state );
		const auto stateOutput = stateGraph.AddNode( cmf::AnimationNodeType::Output );
		ExpectOk( stateGraph.Connect( { AddSample( stateGraph, animation ), 0 }, { stateOutput, 0 } ) );
	}
	cmf::AnimationTransition transition;
	transition.fromState = 0;
	transition.toState = 1;
	transition.condition = cmf::AnimationTransitionCondition::Expression;
	transition.expression = "go > 0";
	transition.duration = ANIMATION_DURATION;
	EXPECT_NE( graph.AddTransition( machine, transition ), cmf::AnimationGraphBuilder::INVALID_INDEX );
	LoadNetwork( machine );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( 0.f );
	instance.SetParameter( instance.FindParameter( "go" ), 1.f );
	// Enters Blink, which then fades in over ANIMATION_DURATION: half way after 1 s
	instance.Update( 0.f );
	instance.Update( 1.f );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_NEAR( GetWeight( instance, SMILE ), HALF, EPSILON );
	EXPECT_NEAR( GetWeight( instance, BLINK ), HALF * HALF, EPSILON );
}

TEST_F( ScalarCurveFixture, NetworkWithoutSkeletonAnimatesScalarCurves )
{
	builder.SetSkeleton( "", "" );
	LoadNetwork( AddSample( JAW_ANIMATION ) );
	EXPECT_EQ( network.GetSkeleton(), nullptr );
	const auto instance = Evaluate( 1.f );
	EXPECT_EQ( instance.GetBoneCount(), 0u );
	EXPECT_EQ( instance.GetLocalTransforms(), nullptr );
	EXPECT_NEAR( GetWeight( instance, JAW ), 1.f, EPSILON );
	cmf::SkeletonPose pose;
	instance.GetPose( pose );
	EXPECT_EQ( pose.skeleton, nullptr );
	EXPECT_TRUE( pose.boneTransforms.empty() );
}

TEST_F( ScalarCurveFixture, NetworkWithoutSkeletonBlendsAndMasksScalarCurves )
{
	builder.SetSkeleton( "", "" );
	const auto weights = graph.AddNode( cmf::AnimationNodeType::BoneWeights );
	ExpectOk( graph.SetCurveWeights( weights, { { BLINK, HALF } }, 1.f ) );
	const auto blend = AddBlend( AddSample( SMILE_ANIMATION ), AddSample( BLINK_ANIMATION ), 1.f );
	Connect( weights, blend, 3 );
	LoadNetwork( blend );
	const auto instance = Evaluate( 1.f );
	EXPECT_NEAR( GetWeight( instance, BLINK ), HALF * HALF, EPSILON );
	EXPECT_NEAR( GetWeight( instance, SMILE ), HALF, EPSILON );
}

TEST_F( ScalarCurveFixture, ReferencedNetworksContributeScalarCurves )
{
	// A face network without a skeleton, played by the root network
	cmf::AnimationNetworkBuilder face( loader );
	const auto faceOutput = face.GetRootGraph().AddNode( cmf::AnimationNodeType::Output );
	auto& faceGraph = face.GetRootGraph();
	const auto jaw = faceGraph.AddNode( cmf::AnimationNodeType::AnimationSample );
	ExpectOk( faceGraph.SetAnimation( jaw, ASSET_PATH, JAW_ANIMATION ) );
	ExpectOk( faceGraph.Connect( { jaw, 0 }, { faceOutput, 0 } ) );
	constexpr const char* facePath = "assets/face.can";
	loader.AddNetwork( facePath, SaveNetwork( face ) );

	const auto reference = graph.AddNode( cmf::AnimationNodeType::NetworkReference );
	ExpectOk( graph.SetNetworkReference( reference, facePath ) );
	const auto additive = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend );
	Connect( AddSample( SMILE_ANIMATION ), additive, 0 );
	Connect( graph.AddNode( cmf::AnimationNodeType::RestPose ), additive, 1 );
	Connect( reference, additive, 2 );
	ExpectOk( graph.SetInputConstant( { additive, 3 }, 1.f ) );
	LoadNetwork( additive );
	// The face network has no skeleton, so it is compatible with the skeleton of the root network
	EXPECT_TRUE( network.GetWarnings().empty() ) << network.GetWarnings()[0];
	EXPECT_EQ( GetNames(), ( std::vector<std::string>{ JAW, SMILE } ) );
	const auto instance = Evaluate( 1.f );
	EXPECT_NEAR( GetWeight( instance, JAW ), 1.f, EPSILON );
	EXPECT_NEAR( GetWeight( instance, SMILE ), HALF, EPSILON );
	EXPECT_NEAR( instance.GetLocalTransforms()[CHILD_BONE].position.x, MovePosition( 1.f ).x, EPSILON );
}

TEST_F( ScalarCurveFixture, WeightNodeSettingsAreSaved )
{
	const auto weights = graph.AddNode( cmf::AnimationNodeType::BoneWeights );
	ExpectOk( graph.SetCurveWeights( weights, { { SMILE, HALF } }, QUARTER ) );
	const auto mask = graph.AddNode( cmf::AnimationNodeType::NamedBoneWeights );
	ExpectOk( graph.SetBoneMask( mask, MASK_NAME ) );
	ExpectOk( graph.SetMaskCurveWeight( mask, HALF ) );
	const auto blend = AddBlend( graph.AddNode( cmf::AnimationNodeType::RestPose ), AddSample( SMILE_ANIMATION ), 1.f );
	Connect( weights, blend, 3 );
	const auto blend2 = AddBlend( blend, AddSample( BLINK_ANIMATION ), 1.f );
	Connect( mask, blend2, 3 );
	LoadNetwork( blend2 );

	const auto& data = *network.GetData();
	ASSERT_EQ( data.graphs[0].boneWeightsNodes.size(), 1u );
	const auto& weightsData = data.graphs[0].boneWeightsNodes[0];
	EXPECT_EQ( weightsData.curveDefaultWeight, QUARTER );
	ASSERT_EQ( weightsData.curveWeights.size(), 1u );
	EXPECT_EQ( cmf::ToStdStringView( weightsData.curveWeights[0].bone ), SMILE );
	EXPECT_EQ( weightsData.curveWeights[0].weight, HALF );
	ASSERT_EQ( data.graphs[0].namedBoneWeightsNodes.size(), 1u );
	EXPECT_EQ( data.graphs[0].namedBoneWeightsNodes[0].curveWeight, HALF );
}

TEST_F( ScalarCurveFixture, WeightSettersRequireTheRightNodeType )
{
	const auto sample = AddSample( SMILE_ANIMATION );
	EXPECT_FALSE( graph.SetCurveWeights( sample, {}, 0.f ) );
	EXPECT_FALSE( graph.SetMaskCurveWeight( sample, 0.f ) );
}

TEST_F( ScalarCurveFixture, RuntimeAnimationsAddScalarCurvesToTheirInstance )
{
	LoadNetwork( AddRuntimeNode( AddSample( BLINK_ANIMATION ) ) );
	cmf::AnimationNetworkInstance instance( network );
	cmf::AnimationNetworkInstance other( network );
	ASSERT_EQ( instance.GetScalarCurveCount(), 2u );
	Play( instance, JAW_ANIMATION );
	// Play takes effect in the next update
	EXPECT_EQ( instance.GetScalarCurveCount(), 2u );
	UpdateAndEvaluate( instance, 1.f );
	ASSERT_EQ( instance.GetScalarCurveCount(), 3u );
	EXPECT_EQ( instance.GetScalarCurveName( 0 ), BLINK );
	EXPECT_EQ( instance.GetScalarCurveName( 1 ), SMILE );
	EXPECT_EQ( instance.GetScalarCurveName( 2 ), JAW );
	EXPECT_EQ( instance.GetScalarCurveName( 3 ), "" );
	EXPECT_NEAR( GetInstanceWeight( instance, JAW ), 1.f, EPSILON );
	// The blend shapes the animation doesn't animate keep the pose input
	EXPECT_NEAR( GetInstanceWeight( instance, BLINK ), HALF, EPSILON );
	EXPECT_NEAR( GetInstanceWeight( instance, SMILE ), BLINK_SMILE_WEIGHT, EPSILON );
	// The network and the other instances don't change
	EXPECT_EQ( network.GetScalarCurveCount(), 2u );
	UpdateAndEvaluate( other, 1.f );
	EXPECT_EQ( other.GetScalarCurveCount(), 2u );
}

TEST_F( ScalarCurveFixture, AddedScalarCurvesKeepTheirIndices )
{
	LoadNetwork( AddRuntimeNode( AddSample( BLINK_ANIMATION ) ) );
	cmf::AnimationNetworkInstance instance( network );
	Play( instance, JAW_ANIMATION );
	UpdateAndEvaluate( instance, HALF );
	Play( instance, FROWN_ANIMATION );
	UpdateAndEvaluate( instance, HALF );
	ASSERT_EQ( instance.GetScalarCurveCount(), 4u );
	EXPECT_EQ( instance.GetScalarCurveName( 2 ), JAW );
	EXPECT_EQ( instance.GetScalarCurveName( 3 ), FROWN );
	EXPECT_NEAR( GetInstanceWeight( instance, JAW ), HALF, EPSILON );
	EXPECT_NEAR( GetInstanceWeight( instance, FROWN ), 1.f, EPSILON );
	// The added blend shapes stay after the animations stop, with weight 0
	EXPECT_TRUE( instance.StopRuntimeAnimation( instance.FindRuntimeAnimationNode( RUNTIME_NODE ), 0.f ) );
	UpdateAndEvaluate( instance, HALF );
	EXPECT_FALSE( instance.IsRuntimeAnimationPlaying( instance.FindRuntimeAnimationNode( RUNTIME_NODE ) ) );
	ASSERT_EQ( instance.GetScalarCurveCount(), 4u );
	EXPECT_EQ( GetInstanceWeight( instance, JAW ), 0.f );
	EXPECT_EQ( GetInstanceWeight( instance, FROWN ), 0.f );
	Play( instance, JAW_ANIMATION );
	UpdateAndEvaluate( instance, HALF );
	EXPECT_EQ( instance.GetScalarCurveCount(), 4u );
	EXPECT_NEAR( GetInstanceWeight( instance, JAW ), 1.f, EPSILON );
}

TEST_F( ScalarCurveFixture, BoneWeightsApplyTheirDefaultWeightToAddedScalarCurves )
{
	// The network animates no blend shapes; the runtime animation adds all of them
	const auto weights = graph.AddNode( cmf::AnimationNodeType::BoneWeights );
	ExpectOk( graph.SetBoneWeights( weights, {}, 1.f ) );
	ExpectOk( graph.SetCurveWeights( weights, { { JAW, HALF } }, QUARTER ) );
	const auto rest = graph.AddNode( cmf::AnimationNodeType::RestPose );
	const auto blend = AddBlend( rest, AddRuntimeNode( graph.AddNode( cmf::AnimationNodeType::RestPose ) ), 1.f );
	Connect( weights, blend, 3 );
	LoadNetwork( blend );
	ASSERT_EQ( network.GetScalarCurveCount(), 0u );
	cmf::AnimationNetworkInstance instance( network );
	Play( instance, JAW_ANIMATION );
	UpdateAndEvaluate( instance, 1.f );
	// The weight listed for jaw isn't kept, because the network doesn't animate jaw
	EXPECT_NEAR( GetInstanceWeight( instance, JAW ), QUARTER, EPSILON );
}

TEST_F( ScalarCurveFixture, AdditiveBlendAddsAddedScalarCurves )
{
	const auto additive = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend );
	Connect( AddSample( BLINK_ANIMATION ), additive, 0 );
	Connect( graph.AddNode( cmf::AnimationNodeType::RestPose ), additive, 1 );
	Connect( AddRuntimeNode( graph.AddNode( cmf::AnimationNodeType::RestPose ) ), additive, 2 );
	ExpectOk( graph.SetInputConstant( { additive, 3 }, HALF ) );
	LoadNetwork( additive );
	cmf::AnimationNetworkInstance instance( network );
	Play( instance, JAW_ANIMATION );
	UpdateAndEvaluate( instance, 1.f );
	EXPECT_NEAR( GetInstanceWeight( instance, JAW ), HALF, EPSILON );
	EXPECT_NEAR( GetInstanceWeight( instance, BLINK ), HALF, EPSILON );
}

TEST_F( ScalarCurveFixture, AdditiveBlend1DKeepsTheAddedScalarCurvesOfItsPose )
{
	const auto node = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend1D );
	cmf::AnimationAdditiveBlend1DSettings settings;
	cmf::AnimationAdditiveBlend1DEntry entry;
	entry.assetPath = ASSET_PATH;
	entry.animationName = BLINK_ANIMATION;
	entry.basePose = cmf::AnimationAdditiveBasePose::AnimationFrame;
	entry.baseTime = HALF;
	settings.entries = { entry };
	ExpectOk( graph.SetAdditiveBlend1D( node, settings ) );
	Connect( AddRuntimeNode( graph.AddNode( cmf::AnimationNodeType::RestPose ) ), node, 3 );
	ExpectOk( graph.SetInputConstant( { node, 4 }, 1.f ) );
	LoadNetwork( node );
	cmf::AnimationNetworkInstance instance( network );
	Play( instance, JAW_ANIMATION );
	UpdateAndEvaluate( instance, ONE_AND_HALF );
	// The Blink animation and its base frame don't animate jaw, so they add nothing to it
	EXPECT_NEAR( GetInstanceWeight( instance, JAW ), 1.f, EPSILON );
	EXPECT_NEAR( GetInstanceWeight( instance, BLINK ), HALF, EPSILON );
}

TEST_F( ScalarCurveFixture, AnimationsHideTheirInputOnlyWithAllAddedScalarCurves )
{
	// Jaw animates every bone and blend shape of the network, but not the frown blend shape the inner node adds
	builder.SetSkeleton( "", "" );
	const auto inner = AddRuntimeNode( AddSample( JAW_ANIMATION ) );
	LoadNetwork( AddRuntimeNode( inner, OUTER_RUNTIME_NODE ) );
	cmf::AnimationNetworkInstance instance( network );
	Play( instance, FROWN_ANIMATION );
	Play( instance, JAW_ANIMATION, OUTER_RUNTIME_NODE );
	UpdateAndEvaluate( instance, 1.f );
	EXPECT_NEAR( GetInstanceWeight( instance, JAW ), 1.f, EPSILON );
	EXPECT_NEAR( GetInstanceWeight( instance, FROWN ), 1.f, EPSILON );
}

TEST_F( ScalarCurveFixture, OtherCurvesAreCollectedAfterTheBlendShapes )
{
	LoadNetwork( AddBlend( AddSample( BLINK_ANIMATION ), AddSample( SPEED_ANIMATION ), 0.f ) );
	// The Other curve smile is a different scalar curve than the blend shape smile; the Other channels that are not
	// scalar curves are ignored
	EXPECT_EQ( GetNames(), ( std::vector<std::string>{ BLINK, SMILE, FOOTSTEP, SMILE } ) );
	const std::vector<cmf::AnimationChannelTargetType> types = { MORPH_TARGET, MORPH_TARGET, OTHER, OTHER };
	EXPECT_EQ( GetTypes( network ), types );
	EXPECT_EQ( network.GetScalarCurveType( network.GetScalarCurveCount() ), OTHER );
	const auto instance = Evaluate( 0.f );
	EXPECT_EQ( GetTypes( instance ), types );
	EXPECT_EQ( instance.GetScalarCurveName( 2 ), FOOTSTEP );
	EXPECT_EQ( instance.GetScalarCurveType( instance.GetScalarCurveCount() ), OTHER );
}

TEST_F( ScalarCurveFixture, OtherCurvesAreSampledWithoutClamping )
{
	LoadNetwork( AddSample( SPEED_ANIMATION ) );
	const auto instance = Evaluate( 1.f );
	EXPECT_NEAR( GetValue( instance, OTHER, SMILE ), HALF * SPEED_SMILE_END, EPSILON );
	EXPECT_NEAR( GetValue( instance, OTHER, FOOTSTEP ), SPEED_FOOTSTEP, EPSILON );
	EXPECT_NEAR( GetValue( instance, MORPH_TARGET, SMILE ), 1.f, EPSILON );
}

TEST_F( ScalarCurveFixture, OtherCurvesBlendSeparatelyFromBlendShapesWithTheSameName )
{
	LoadNetwork( AddBlend( AddSample( SMILE_ANIMATION ), AddSample( SPEED_ANIMATION ), QUARTER ) );
	const auto instance = Evaluate( 1.f );
	// The blend shape smile is 0.5 in Smile and 1 in Speed; the Other curves are 0 in Smile
	EXPECT_NEAR( GetValue( instance, MORPH_TARGET, SMILE ), HALF + QUARTER * HALF, EPSILON );
	EXPECT_NEAR( GetValue( instance, OTHER, SMILE ), QUARTER * HALF * SPEED_SMILE_END, EPSILON );
	EXPECT_NEAR( GetValue( instance, OTHER, FOOTSTEP ), QUARTER * SPEED_FOOTSTEP, EPSILON );
}

TEST_F( ScalarCurveFixture, AdditiveBlendAddsOtherCurves )
{
	const auto additive = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend );
	Connect( AddSample( SPEED_ANIMATION ), additive, 0 );
	Connect( graph.AddNode( cmf::AnimationNodeType::RestPose ), additive, 1 );
	Connect( AddSample( SPEED_ANIMATION ), additive, 2 );
	ExpectOk( graph.SetInputConstant( { additive, 3 }, 1.f ) );
	LoadNetwork( additive );
	const auto instance = Evaluate( 1.f );
	EXPECT_NEAR( GetValue( instance, OTHER, SMILE ), SPEED_SMILE_END, EPSILON );
	EXPECT_NEAR( GetValue( instance, OTHER, FOOTSTEP ), 2.f * SPEED_FOOTSTEP, EPSILON );
}

TEST_F( ScalarCurveFixture, BoneWeightsApplyToTheScalarCurvesOfAllTypesWithTheName )
{
	const auto weights = graph.AddNode( cmf::AnimationNodeType::BoneWeights );
	ExpectOk( graph.SetCurveWeights( weights, { { SMILE, HALF } }, QUARTER ) );
	const auto blend = AddBlend( graph.AddNode( cmf::AnimationNodeType::RestPose ), AddSample( SPEED_ANIMATION ), 1.f );
	Connect( weights, blend, 3 );
	LoadNetwork( blend );
	const auto instance = Evaluate( 1.f );
	EXPECT_NEAR( GetValue( instance, MORPH_TARGET, SMILE ), HALF, EPSILON );
	EXPECT_NEAR( GetValue( instance, OTHER, SMILE ), HALF * HALF * SPEED_SMILE_END, EPSILON );
	// Footstep is not listed and uses the default weight
	EXPECT_NEAR( GetValue( instance, OTHER, FOOTSTEP ), QUARTER * SPEED_FOOTSTEP, EPSILON );
}

TEST_F( ScalarCurveFixture, NamedBoneWeightsNodeWeightsOtherCurves )
{
	const auto mask = graph.AddNode( cmf::AnimationNodeType::NamedBoneWeights );
	ExpectOk( graph.SetBoneMask( mask, MASK_NAME ) );
	ExpectOk( graph.SetMaskCurveWeight( mask, HALF ) );
	const auto blend = AddBlend( graph.AddNode( cmf::AnimationNodeType::RestPose ), AddSample( SPEED_ANIMATION ), 1.f );
	Connect( mask, blend, 3 );
	LoadNetwork( blend );
	const auto instance = Evaluate( 1.f );
	EXPECT_NEAR( GetValue( instance, OTHER, FOOTSTEP ), HALF * SPEED_FOOTSTEP, EPSILON );
	EXPECT_NEAR( GetValue( instance, MORPH_TARGET, SMILE ), HALF, EPSILON );
}

TEST_F( ScalarCurveFixture, RuntimeAnimationsAddOtherCurves )
{
	LoadNetwork( AddRuntimeNode( AddSample( BLINK_ANIMATION ) ) );
	cmf::AnimationNetworkInstance instance( network );
	ASSERT_EQ( instance.GetScalarCurveCount(), 2u );
	Play( instance, SPEED_ANIMATION );
	UpdateAndEvaluate( instance, 1.f );
	// The network animates the blend shape smile; the Other curves are added in the order of the channels
	ASSERT_EQ( instance.GetScalarCurveCount(), 4u );
	EXPECT_EQ( instance.GetScalarCurveName( 2 ), SMILE );
	EXPECT_EQ( instance.GetScalarCurveType( 2 ), OTHER );
	EXPECT_EQ( instance.GetScalarCurveName( 3 ), FOOTSTEP );
	EXPECT_EQ( instance.GetScalarCurveType( 3 ), OTHER );
	// The animation starts at time 0 in the update that starts it
	EXPECT_NEAR( GetValue( instance, OTHER, SMILE ), 0.f, EPSILON );
	EXPECT_NEAR( GetValue( instance, OTHER, FOOTSTEP ), SPEED_FOOTSTEP, EPSILON );
	EXPECT_NEAR( GetValue( instance, MORPH_TARGET, SMILE ), 1.f, EPSILON );
	// Blink isn't animated by Speed and keeps the pose input
	EXPECT_NEAR( GetValue( instance, MORPH_TARGET, BLINK ), HALF, EPSILON );
	EXPECT_EQ( network.GetScalarCurveCount(), 2u );
	UpdateAndEvaluate( instance, 1.f );
	EXPECT_NEAR( GetValue( instance, OTHER, SMILE ), HALF * SPEED_SMILE_END, EPSILON );
}

TEST_F( ScalarCurveFixture, RuntimeAnimationsAddOtherCurvesToNetworksWithoutScalarCurves )
{
	builder.SetSkeleton( "", "" );
	LoadNetwork( AddRuntimeNode( graph.AddNode( cmf::AnimationNodeType::RestPose ) ) );
	ASSERT_EQ( network.GetScalarCurveCount(), 0u );
	cmf::AnimationNetworkInstance instance( network );
	Play( instance, SPEED_ANIMATION );
	UpdateAndEvaluate( instance, 1.f );
	EXPECT_EQ( instance.GetScalarCurveCount(), 3u );
	EXPECT_NEAR( GetValue( instance, OTHER, FOOTSTEP ), SPEED_FOOTSTEP, EPSILON );
}
namespace
{

/** Path of the CAM file with the curves of the Speed animation (see MakeCurveCam). */
constexpr const char* CURVE_CAM_PATH = "assets/curves.cam";
constexpr const char* LEAN = "lean";
/** Value of the footstep curve of the CAM file, which replaces the Other curve footstep of the Speed animation. */
constexpr float CAM_FOOTSTEP = 3.f;
/** Value of the jaw curve of the CAM file from 1 s on. */
constexpr float CAM_JAW_END = 2.f;

/** Returns a CAM file for the Speed animation of ASSET_PATH with two tracks of curves: footstep stays at
* CAM_FOOTSTEP and lean goes from 0 to 1 over ANIMATION_DURATION in the first, and jaw goes from 0 to 2 in the first
* second in the second. */
std::vector<uint8_t> MakeCurveCam()
{
	cmf::MemoryAllocator allocator;
	const auto makeCurve = [&allocator]( const char* name, cmf::Interpolation interpolation, const std::vector<float>& knots, const std::vector<float>& values ) {
		cmf::cam::Curve curve;
		curve.name = allocator.AllocateString( name );
		curve.curve.valueDimension = 1;
		curve.curve.interpolation = interpolation;
		curve.curve.knotCount = static_cast<uint32_t>( knots.size() );
		curve.curve.knots = allocator.AllocateSpan<uint8_t>( knots.size() * sizeof( float ) );
		std::memcpy( curve.curve.knots.data(), knots.data(), knots.size() * sizeof( float ) );
		curve.curve.values = allocator.AllocateSpan<uint8_t>( values.size() * sizeof( float ) );
		std::memcpy( curve.curve.values.data(), values.data(), values.size() * sizeof( float ) );
		return curve;
	};
	cmf::cam::MarkerFile markers;
	markers.cmfPath = allocator.AllocateString( ASSET_PATH );
	cmf::cam::AnimationMarkers animation;
	animation.animationName = allocator.AllocateString( SPEED_ANIMATION );
	cmf::cam::Track values;
	values.name = allocator.AllocateString( "Values" );
	cmf::Modify( values.curves, allocator ) = std::vector<cmf::cam::Curve>{ makeCurve( FOOTSTEP, cmf::Interpolation::Step, { 0.f }, { CAM_FOOTSTEP } ), makeCurve( LEAN, cmf::Interpolation::Linear, { 0.f, ANIMATION_DURATION }, { 0.f, 1.f } ) };
	cmf::Modify( animation.tracks, allocator ).push_back( values );
	cmf::cam::Track more;
	more.name = allocator.AllocateString( "More" );
	cmf::Modify( more.curves, allocator ).push_back( makeCurve( JAW, cmf::Interpolation::Linear, { 0.f, 1.f }, { 0.f, CAM_JAW_END } ) );
	cmf::Modify( animation.tracks, allocator ).push_back( more );
	cmf::Modify( markers.animations, allocator ).push_back( animation );
	std::vector<uint8_t> file;
	ExpectOk( cmf::SaveAnimationMarkers( markers, file ) );
	return file;
}

/** Networks playing the Speed animation with the curves of MakeCurveCam. */
struct CamCurveFixture : public ScalarCurveFixture
{
	CamCurveFixture()
	{
		loader.AddCam( CURVE_CAM_PATH, MakeCurveCam() );
	}

	cmf::AnimationNodeId AddCamSample()
	{
		const auto node = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
		ExpectOk( graph.SetAnimation( node, CURVE_CAM_PATH, SPEED_ANIMATION ) );
		return node;
	}

	[[nodiscard]] const cmf::Animation& GetSpeedAnimation() const
	{
		return asset.data.animations[asset.data.animations.size() - 1];
	}
};

}

TEST_F( CamCurveFixture, CamCurvesAreOtherCurvesOfTheNetwork )
{
	LoadNetwork( AddCamSample() );
	EXPECT_EQ( GetNames(), ( std::vector<std::string>{ SMILE, FOOTSTEP, JAW, LEAN, SMILE } ) );
	EXPECT_EQ( GetTypes( network ), ( std::vector<cmf::AnimationChannelTargetType>{ MORPH_TARGET, OTHER, OTHER, OTHER, OTHER } ) );
}

TEST_F( CamCurveFixture, CamCurvesReplaceOtherChannelsWithTheSameName )
{
	LoadNetwork( AddCamSample() );
	const auto instance = Evaluate( 1.f );
	EXPECT_NEAR( GetValue( instance, OTHER, FOOTSTEP ), CAM_FOOTSTEP, EPSILON );
	EXPECT_NEAR( GetValue( instance, OTHER, LEAN ), HALF, EPSILON );
	EXPECT_NEAR( GetValue( instance, OTHER, JAW ), CAM_JAW_END, EPSILON );
	// The other curves of the animation are kept
	EXPECT_NEAR( GetValue( instance, OTHER, SMILE ), HALF * SPEED_SMILE_END, EPSILON );
	EXPECT_NEAR( GetValue( instance, MORPH_TARGET, SMILE ), 1.f, EPSILON );
}

TEST_F( CamCurveFixture, CamCurvesKeepTheirLastValueAfterTheLastKey )
{
	LoadNetwork( AddCamSample() );
	const auto instance = Evaluate( ONE_AND_HALF );
	EXPECT_NEAR( GetValue( instance, OTHER, JAW ), CAM_JAW_END, EPSILON );
	EXPECT_NEAR( GetValue( instance, OTHER, LEAN ), 0.75f, EPSILON ); // NOLINT(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers): lean at 1.5 s
}

TEST_F( CamCurveFixture, CamCurvesBlendLikeOtherCurves )
{
	LoadNetwork( AddBlend( AddSample( SPEED_ANIMATION ), AddCamSample(), QUARTER ) );
	const auto instance = Evaluate( 1.f );
	// The sample without the CAM file has its own footstep and no lean or jaw
	EXPECT_NEAR( GetValue( instance, OTHER, FOOTSTEP ), ( 1.f - QUARTER ) * SPEED_FOOTSTEP + QUARTER * CAM_FOOTSTEP, EPSILON );
	EXPECT_NEAR( GetValue( instance, OTHER, LEAN ), QUARTER * HALF, EPSILON );
	EXPECT_NEAR( GetValue( instance, OTHER, JAW ), QUARTER * CAM_JAW_END, EPSILON );
}

TEST_F( CamCurveFixture, AdditiveBlend1DUsesTheCamCurvesOfTheBaseFrame )
{
	const auto node = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend1D );
	cmf::AnimationAdditiveBlend1DSettings settings;
	cmf::AnimationAdditiveBlend1DEntry entry;
	entry.assetPath = CURVE_CAM_PATH;
	entry.animationName = SPEED_ANIMATION;
	entry.basePose = cmf::AnimationAdditiveBasePose::AnimationFrame;
	entry.baseTime = HALF;
	settings.entries = { entry };
	ExpectOk( graph.SetAdditiveBlend1D( node, settings ) );
	Connect( AddSample( SMILE_ANIMATION ), node, 3 );
	ExpectOk( graph.SetInputConstant( { node, 4 }, 1.f ) );
	LoadNetwork( node );
	const auto instance = Evaluate( ONE_AND_HALF );
	// lean is 0.25 at the base frame and 0.75 at 1.5 s, jaw is 1 and 2, footstep doesn't change
	EXPECT_NEAR( GetValue( instance, OTHER, LEAN ), HALF, EPSILON );
	EXPECT_NEAR( GetValue( instance, OTHER, JAW ), 1.f, EPSILON );
	EXPECT_NEAR( GetValue( instance, OTHER, FOOTSTEP ), 0.f, EPSILON );
}

TEST_F( CamCurveFixture, RuntimeAnimationsAddCamCurves )
{
	LoadNetwork( AddRuntimeNode( AddSample( BLINK_ANIMATION ) ) );
	const auto* cam = loader.GetCamFile( CURVE_CAM_PATH );
	ASSERT_NE( cam, nullptr );
	std::vector<std::string> warnings;
	const auto prepared = network.PrepareRuntimeAnimation( GetSpeedAnimation(), cam, &warnings );
	ASSERT_NE( prepared, nullptr );
	EXPECT_TRUE( warnings.empty() );
	cmf::AnimationNetworkInstance instance( network );
	cmf::AnimationNetworkInstance::RuntimeAnimationSettings settings;
	settings.loop = true;
	EXPECT_TRUE( instance.PlayRuntimeAnimation( instance.FindRuntimeAnimationNode( RUNTIME_NODE ), prepared, settings ) );
	UpdateAndEvaluate( instance, 1.f );
	UpdateAndEvaluate( instance, 1.f );
	// The Other curves of the animation and of the CAM file are added, footstep only once
	EXPECT_EQ( instance.GetScalarCurveCount(), 6u );
	EXPECT_NEAR( GetValue( instance, OTHER, FOOTSTEP ), CAM_FOOTSTEP, EPSILON );
	EXPECT_NEAR( GetValue( instance, OTHER, LEAN ), HALF, EPSILON );
	EXPECT_NEAR( GetValue( instance, OTHER, JAW ), CAM_JAW_END, EPSILON );
	EXPECT_NEAR( GetValue( instance, OTHER, SMILE ), HALF * SPEED_SMILE_END, EPSILON );
}

TEST_F( CamCurveFixture, RuntimeAnimationsWithOnlyCamCurvesArePlayed )
{
	builder.SetSkeleton( "", "" );
	LoadNetwork( AddRuntimeNode( graph.AddNode( cmf::AnimationNodeType::RestPose ) ) );
	cmf::MemoryAllocator allocator;
	cmf::Animation empty;
	empty.name = allocator.AllocateString( SPEED_ANIMATION );
	empty.duration = ANIMATION_DURATION;
	EXPECT_EQ( network.PrepareRuntimeAnimation( empty ), nullptr );
	const auto prepared = network.PrepareRuntimeAnimation( empty, loader.GetCamFile( CURVE_CAM_PATH ) );
	ASSERT_NE( prepared, nullptr );
	cmf::AnimationNetworkInstance instance( network );
	EXPECT_TRUE( instance.PlayRuntimeAnimation( instance.FindRuntimeAnimationNode( RUNTIME_NODE ), prepared, {} ) );
	UpdateAndEvaluate( instance, 1.f );
	EXPECT_EQ( instance.GetScalarCurveCount(), 3u );
	EXPECT_NEAR( GetValue( instance, OTHER, FOOTSTEP ), CAM_FOOTSTEP, EPSILON );
}
}
