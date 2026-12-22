// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"

#include "cmf/animationnetworkinstance.h"
#include "cmf/transforms.h"
#include "networktestutils.h"

#include <cmath>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

// Tests of the additive spaces of the AdditiveBlend, AdditiveBlend1D and AdditiveBlend2D nodes. The test skeleton is a
// chain Root -> Spine -> Head where each child is one unit along the y axis of its parent. The animations hold
// constant rotations or positions, so the expected poses are known from the rotations alone.

namespace networktest
{
namespace
{

constexpr float EPSILON = 0.0001f;
constexpr float HALF = 0.5f;
constexpr float QUARTER_TURN = 1.5707963f;

constexpr uint32_t SPINE_BONE = 1;
constexpr uint32_t HEAD_BONE = 2;

/** Spine rotated a quarter turn around z: Head, one unit up the spine, moves to (-1, 1, 0) in model space. */
constexpr const char* BEND_ANIMATION = "Bend";
/** Head rotated a quarter turn around x. */
constexpr const char* NOD_ANIMATION = "Nod";
/** Spine rotated a quarter turn around z and Head the other way, so Head keeps its model space orientation. */
constexpr const char* COUNTER_ANIMATION = "Counter";
/** Head moved one unit along the x axis of its parent. */
constexpr const char* SHIFT_ANIMATION = "Shift";

/** Inputs of AdditiveBlend nodes. */
constexpr uint32_t ADDITIVE_POSE_INPUT = 0;
constexpr uint32_t ADDITIVE_BASE_INPUT = 1;
constexpr uint32_t ADDITIVE_ADDITIVE_INPUT = 2;
constexpr uint32_t ADDITIVE_ALPHA_INPUT = 3;
constexpr uint32_t ADDITIVE_WEIGHTS_INPUT = 4;
/** Inputs of AdditiveBlend1D nodes after x, loop and speed. */
constexpr uint32_t POSE_INPUT_1D = 3;
/** Inputs of AdditiveBlend2D nodes after x, y, loop and speed. */
constexpr uint32_t POSE_INPUT_2D = 4;

void ExpectOk( const cmf::ValidationResult& result )
{
	EXPECT_TRUE( result ) << result.error;
}

Quaternion RotationZ( float angle )
{
	return RotationQuaternion( Vector3( 0.f, 0.f, 1.f ), angle );
}

Quaternion RotationX( float angle )
{
	return RotationQuaternion( Vector3( 1.f, 0.f, 0.f ), angle );
}

cmf::can::Header& GetHeader( std::vector<uint8_t>& file )
{
	return *reinterpret_cast<cmf::can::Header*>( file.data() ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): test access to the file header
}

cmf::can::Graph& GetRootGraph( std::vector<uint8_t>& file )
{
	return reinterpret_cast<cmf::can::Networks*>( file.data() + GetHeader( file ).sections[0].offset )->networks[0].graphs[0]; // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): test access to the network section
}

void UpdateCrc( std::vector<uint8_t>& file )
{
	constexpr size_t crcEnd = offsetof( cmf::can::Header, crc32 ) + sizeof( uint32_t );
	GetHeader( file ).crc32 = cmf::ComputeCrc32( file.data() + crcEnd, file.size() - crcEnd );
}

/** A constant curve of one bone of an animation. */
struct Channel
{
	const char* bone = "";
	cmf::AnimationChannelTargetType type = cmf::AnimationChannelTargetType::BoneRotation;
	/** Three values for positions, four (x, y, z, w) for rotations. */
	std::vector<float> value;
};

std::vector<float> RotationValue( const Quaternion& rotation )
{
	return { rotation.x, rotation.y, rotation.z, rotation.w };
}

/** In-memory CMF data with the Root -> Spine -> Head skeleton and the animations above. */
struct ChainAsset
{
	cmf::MemoryAllocator allocator;
	cmf::Data data;

	ChainAsset()
	{
		cmf::Skeleton skeleton;
		skeleton.name = allocator.AllocateString( SKELETON_NAME );
		const std::vector<std::pair<const char*, uint32_t>> bones = { { "Root", NO_PARENT }, { "Spine", ROOT_BONE }, { "Head", SPINE_BONE } };
		for( const auto& [name, parent] : bones )
		{
			cmf::Transform rest;
			rest.position = parent == NO_PARENT ? Vector3( 0.f, 0.f, 0.f ) : Vector3( 0.f, 1.f, 0.f );
			cmf::Modify( skeleton.bones, allocator ).push_back( allocator.AllocateString( name ) );
			cmf::Modify( skeleton.parents, allocator ).push_back( parent );
			cmf::Modify( skeleton.restTransforms, allocator ).push_back( rest );
			cmf::Modify( skeleton.invBindTransforms, allocator ).push_back( Matrix{} );
		}
		cmf::Modify( data.skeletons, allocator ).push_back( skeleton );

		AddAnimation( BEND_ANIMATION, { { "Spine", cmf::AnimationChannelTargetType::BoneRotation, RotationValue( RotationZ( QUARTER_TURN ) ) } } );
		AddAnimation( NOD_ANIMATION, { { "Head", cmf::AnimationChannelTargetType::BoneRotation, RotationValue( RotationX( QUARTER_TURN ) ) } } );
		AddAnimation( COUNTER_ANIMATION, { { "Spine", cmf::AnimationChannelTargetType::BoneRotation, RotationValue( RotationZ( QUARTER_TURN ) ) }, { "Head", cmf::AnimationChannelTargetType::BoneRotation, RotationValue( RotationZ( -QUARTER_TURN ) ) } } );
		AddAnimation( SHIFT_ANIMATION, { { "Head", cmf::AnimationChannelTargetType::BonePosition, { 1.f, 1.f, 0.f } } } );
	}

	ChainAsset( const ChainAsset& ) = delete;
	ChainAsset( ChainAsset&& ) = delete;
	ChainAsset& operator=( const ChainAsset& ) = delete;
	ChainAsset& operator=( ChainAsset&& ) = delete;
	~ChainAsset() = default;

private:
	void AddAnimation( const char* name, const std::vector<Channel>& channels )
	{
		cmf::Animation animation;
		animation.name = allocator.AllocateString( name );
		animation.duration = 1.f;
		for( const auto& channel : channels )
		{
			const std::vector<float> knots = { 0.f, animation.duration };
			cmf::AnimationCurve curve;
			curve.valueDimension = static_cast<uint32_t>( channel.value.size() );
			curve.interpolation = cmf::Interpolation::Linear;
			curve.knotType = cmf::ElementType::Float32;
			curve.valueType = cmf::ElementType::Float32;
			curve.knotCount = static_cast<uint32_t>( knots.size() );
			curve.knots = allocator.AllocateSpan<uint8_t>( knots.size() * sizeof( float ) );
			std::memcpy( curve.knots.data(), knots.data(), knots.size() * sizeof( float ) );
			const auto valueSize = channel.value.size() * sizeof( float );
			curve.values = allocator.AllocateSpan<uint8_t>( valueSize * knots.size() );
			std::memcpy( curve.values.data(), channel.value.data(), valueSize );
			std::memcpy( curve.values.data() + valueSize, channel.value.data(), valueSize );

			cmf::AnimationChannel target;
			target.target = allocator.AllocateString( channel.bone );
			target.targetType = channel.type;
			target.curveIndex = static_cast<uint32_t>( animation.curves.size() );
			cmf::Modify( animation.channels, allocator ).push_back( target );
			cmf::Modify( animation.curves, allocator ).push_back( curve );
		}
		cmf::Modify( data.animations, allocator ).push_back( animation );
	}
};

/** Returns the model space transforms of the bones of an instance. */
std::vector<cmf::Transform> GetModelTransforms( const cmf::AnimationNetworkInstance& instance )
{
	const auto* local = instance.GetLocalTransforms();
	std::vector<cmf::Transform> models( instance.GetBoneCount() );
	for( uint32_t b = 0; b < models.size(); ++b )
	{
		models[b] = b == ROOT_BONE ? local[b] : cmf::Multiply( local[b], models[b - 1] );
	}
	return models;
}

/** Returns where a rotation turns the z axis. */
Vector3 RotateZAxis( const Quaternion& rotation )
{
	return XMVector3Rotate( Vector3( 0.f, 0.f, 1.f ), rotation );
}

void ExpectNear( const Vector3& actual, const Vector3& expected, const char* what )
{
	EXPECT_NEAR( actual.x, expected.x, EPSILON ) << what;
	EXPECT_NEAR( actual.y, expected.y, EPSILON ) << what;
	EXPECT_NEAR( actual.z, expected.z, EPSILON ) << what;
}

/** Returns true if two rotations are the same, whatever the sign of their quaternions. */
bool SameRotation( const Quaternion& a, const Quaternion& b )
{
	const float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
	return std::abs( std::abs( dot ) - 1.f ) < EPSILON;
}

/** Builds networks over the chain skeleton whose root graph outputs an additive node. */
struct AdditiveSpaceFixture : public ::testing::Test
{
	ChainAsset asset;
	FakeLoader loader;
	cmf::AnimationNetworkBuilder builder{ loader };
	cmf::AnimationGraphBuilder& graph = builder.GetRootGraph();
	cmf::AnimationNodeId output;
	cmf::AnimationNetwork network{ loader };

	AdditiveSpaceFixture()
	{
		loader.AddAsset( ASSET_PATH, &asset.data );
		output = SetUpNetwork( builder );
	}

	/** Adds a node playing an animation, or the rest pose for an empty name. */
	cmf::AnimationNodeId AddPose( const char* animation )
	{
		if( animation[0] == '\0' )
		{
			return graph.AddNode( cmf::AnimationNodeType::RestPose );
		}
		const auto node = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
		ExpectOk( graph.SetAnimation( node, ASSET_PATH, animation ) );
		return node;
	}

	/** Adds an AdditiveBlend node adding the difference of the additive animation to the rest pose to the pose
	* animation. */
	cmf::AnimationNodeId AddAdditiveBlend( cmf::AnimationAdditiveSpace space, const char* pose, const char* additive, float alpha = 1.f )
	{
		const auto node = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend );
		ExpectOk( graph.SetAdditiveBlend( node, { space } ) );
		ExpectOk( graph.Connect( { AddPose( pose ), 0 }, { node, ADDITIVE_POSE_INPUT } ) );
		ExpectOk( graph.Connect( { AddPose( "" ), 0 }, { node, ADDITIVE_BASE_INPUT } ) );
		ExpectOk( graph.Connect( { AddPose( additive ), 0 }, { node, ADDITIVE_ADDITIVE_INPUT } ) );
		ExpectOk( graph.SetInputConstant( { node, ADDITIVE_ALPHA_INPUT }, alpha ) );
		return node;
	}

	/** Adds an AdditiveBlend1D node with one animation relative to the rest pose, added to the pose animation. */
	cmf::AnimationNodeId AddAdditiveBlend1D( cmf::AnimationAdditiveSpace space, const char* pose, const char* additive )
	{
		cmf::AnimationAdditiveBlend1DSettings settings;
		settings.additiveSpace = space;
		cmf::AnimationAdditiveBlend1DEntry entry;
		entry.assetPath = ASSET_PATH;
		entry.animationName = additive;
		entry.basePose = cmf::AnimationAdditiveBasePose::RestPose;
		settings.entries = { entry };
		const auto node = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend1D );
		ExpectOk( graph.SetAdditiveBlend1D( node, settings ) );
		ExpectOk( graph.Connect( { AddPose( pose ), 0 }, { node, POSE_INPUT_1D } ) );
		return node;
	}

	/** Saves a network whose output is an AdditiveBlend node in ModelRotation space over an AdditiveBlend1D node in
	* ModelTransform space over an AdditiveBlend2D node in ModelRotation space over the rest pose. */
	std::vector<uint8_t> SaveChain()
	{
		const auto additive = AddAdditiveBlend( cmf::AnimationAdditiveSpace::ModelRotation, "", NOD_ANIMATION );
		const auto additive1D = AddAdditiveBlend1D( cmf::AnimationAdditiveSpace::ModelTransform, "", NOD_ANIMATION );
		const auto additive2D = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend2D );
		cmf::AnimationAdditiveBlend2DSettings settings2D;
		settings2D.additiveSpace = cmf::AnimationAdditiveSpace::ModelRotation;
		ExpectOk( graph.SetAdditiveBlend2D( additive2D, settings2D ) );
		ExpectOk( graph.Connect( { AddPose( "" ), 0 }, { additive2D, POSE_INPUT_2D } ) );
		// Replace the rest poses the nodes were added with
		EXPECT_TRUE( graph.Disconnect( { additive1D, POSE_INPUT_1D } ) );
		ExpectOk( graph.Connect( { additive2D, 0 }, { additive1D, POSE_INPUT_1D } ) );
		EXPECT_TRUE( graph.Disconnect( { additive, ADDITIVE_POSE_INPUT } ) );
		ExpectOk( graph.Connect( { additive1D, 0 }, { additive, ADDITIVE_POSE_INPUT } ) );
		ExpectOk( graph.Connect( { additive, 0 }, { output, 0 } ) );
		EXPECT_EQ( graph.GetSettings<cmf::AnimationAdditiveBlendSettings>( additive )->additiveSpace, cmf::AnimationAdditiveSpace::ModelRotation );
		EXPECT_EQ( graph.GetSettings<cmf::AnimationAdditiveBlend1DSettings>( additive1D )->additiveSpace, cmf::AnimationAdditiveSpace::ModelTransform );
		return SaveNetwork( builder );
	}

	/** Loads the network with the node as output and returns the model space transforms of its first evaluation. */
	std::vector<cmf::Transform> Evaluate( cmf::AnimationNodeId result )
	{
		ExpectOk( graph.Connect( { result, 0 }, { output, 0 } ) );
		const auto errors = builder.GetErrors();
		EXPECT_TRUE( errors.empty() ) << ( errors.empty() ? "" : errors[0] );
		ExpectOk( network.Load( SaveNetwork( builder ) ) );
		EXPECT_TRUE( network.IsReady() );
		cmf::AnimationNetworkInstance instance( network );
		instance.Update( HALF );
		EXPECT_TRUE( instance.Evaluate() );
		if( instance.GetBoneCount() != BONE_COUNT )
		{
			ADD_FAILURE() << "unexpected bone count " << instance.GetBoneCount();
			return std::vector<cmf::Transform>( BONE_COUNT );
		}
		return GetModelTransforms( instance );
	}
};

}

// Settings

TEST_F( AdditiveSpaceFixture, AdditiveSpacesAreSaved )
{
	auto file = SaveChain();
	const auto& saved = GetRootGraph( file );
	ASSERT_EQ( saved.additiveBlendNodes.size(), 1u );
	EXPECT_EQ( saved.additiveBlendNodes[0].additiveSpace, cmf::can::AdditiveSpace::ModelRotation );
	ASSERT_EQ( saved.additiveBlend1DNodes.size(), 1u );
	EXPECT_EQ( saved.additiveBlend1DNodes[0].additiveSpace, cmf::can::AdditiveSpace::ModelTransform );
	ASSERT_EQ( saved.additiveBlend2DNodes.size(), 1u );
	EXPECT_EQ( saved.additiveBlend2DNodes[0].additiveSpace, cmf::can::AdditiveSpace::ModelRotation );
}

TEST_F( AdditiveSpaceFixture, NewNodesBlendInLocalSpace )
{
	EXPECT_EQ( graph.GetSettings<cmf::AnimationAdditiveBlendSettings>( graph.AddNode( cmf::AnimationNodeType::AdditiveBlend ) )->additiveSpace, cmf::AnimationAdditiveSpace::Local );
	EXPECT_EQ( graph.GetSettings<cmf::AnimationAdditiveBlend1DSettings>( graph.AddNode( cmf::AnimationNodeType::AdditiveBlend1D ) )->additiveSpace, cmf::AnimationAdditiveSpace::Local );
	EXPECT_EQ( graph.GetSettings<cmf::AnimationAdditiveBlend2DSettings>( graph.AddNode( cmf::AnimationNodeType::AdditiveBlend2D ) )->additiveSpace, cmf::AnimationAdditiveSpace::Local );
}

TEST_F( AdditiveSpaceFixture, InvalidAdditiveSpacesAreRejected )
{
	const auto invalid = static_cast<cmf::AnimationAdditiveSpace>( 3 ); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange): tests that invalid spaces are rejected
	const auto additive = graph.AddNode( cmf::AnimationNodeType::AdditiveBlend );
	EXPECT_FALSE( graph.SetAdditiveBlend( additive, { invalid } ) );
	EXPECT_EQ( graph.GetSettings<cmf::AnimationAdditiveBlendSettings>( additive )->additiveSpace, cmf::AnimationAdditiveSpace::Local );
	EXPECT_FALSE( graph.SetAdditiveBlend( graph.AddNode( cmf::AnimationNodeType::Blend ), {} ) );

	cmf::AnimationAdditiveBlend1DSettings settings1D;
	settings1D.additiveSpace = invalid;
	EXPECT_FALSE( graph.SetAdditiveBlend1D( graph.AddNode( cmf::AnimationNodeType::AdditiveBlend1D ), settings1D ) );
	cmf::AnimationAdditiveBlend2DSettings settings2D;
	settings2D.additiveSpace = invalid;
	EXPECT_FALSE( graph.SetAdditiveBlend2D( graph.AddNode( cmf::AnimationNodeType::AdditiveBlend2D ), settings2D ) );
}

TEST_F( AdditiveSpaceFixture, InvalidAdditiveSpacesInFilesAreRejected )
{
	const auto file = SaveChain();
	ASSERT_TRUE( cmf::can::ValidateFile( file.data(), file.size() ) );
	const auto invalid = static_cast<cmf::can::AdditiveSpace>( 3 ); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange): tests that invalid spaces are rejected
	const auto expectRejected = [&file]( const auto& corrupt ) {
		auto copy = file;
		corrupt( GetRootGraph( copy ) );
		UpdateCrc( copy );
		EXPECT_FALSE( cmf::can::ValidateFile( copy.data(), copy.size() ) );
	};
	expectRejected( []( cmf::can::Graph& graph ) { graph.additiveBlendNodes[0].additiveSpace = invalid; } );
	expectRejected( []( cmf::can::Graph& graph ) { graph.additiveBlend1DNodes[0].additiveSpace = invalid; } );
	expectRejected( []( cmf::can::Graph& graph ) { graph.additiveBlend2DNodes[0].additiveSpace = invalid; } );
}

// Evaluation

TEST_F( AdditiveSpaceFixture, LocalRotationsTurnAroundTheAxesOfTheBone )
{
	// The nod turns around the x axis of Head, which the bent spine has turned to the y axis of the model
	const auto models = Evaluate( AddAdditiveBlend( cmf::AnimationAdditiveSpace::Local, BEND_ANIMATION, NOD_ANIMATION ) );
	ExpectNear( RotateZAxis( models[HEAD_BONE].rotation ), Vector3( 1.f, 0.f, 0.f ), "head z axis" );
}

TEST_F( AdditiveSpaceFixture, ModelRotationsTurnAroundTheAxesOfTheModel )
{
	// The nod turns around the x axis of the model whatever the spine does
	const auto models = Evaluate( AddAdditiveBlend( cmf::AnimationAdditiveSpace::ModelRotation, BEND_ANIMATION, NOD_ANIMATION ) );
	ExpectNear( RotateZAxis( models[HEAD_BONE].rotation ), Vector3( 0.f, -1.f, 0.f ), "head z axis" );
	EXPECT_TRUE( SameRotation( models[SPINE_BONE].rotation, RotationZ( QUARTER_TURN ) ) );
	ExpectNear( models[HEAD_BONE].position, Vector3( -1.f, 1.f, 0.f ), "head position" );
}

TEST_F( AdditiveSpaceFixture, AlphaScalesTheModelSpaceRotation )
{
	const auto models = Evaluate( AddAdditiveBlend( cmf::AnimationAdditiveSpace::ModelRotation, BEND_ANIMATION, NOD_ANIMATION, HALF ) );
	const float component = std::sqrt( HALF );
	ExpectNear( RotateZAxis( models[HEAD_BONE].rotation ), Vector3( 0.f, -component, component ), "head z axis" );
}

TEST_F( AdditiveSpaceFixture, ChildrenKeepTheirModelSpaceRotation )
{
	// Counter turns Spine and turns Head back, so Head keeps the model space rotation of the pose; added to Nod, Head
	// stays nodded in model space while the spine bends
	const auto models = Evaluate( AddAdditiveBlend( cmf::AnimationAdditiveSpace::ModelRotation, NOD_ANIMATION, COUNTER_ANIMATION ) );
	EXPECT_TRUE( SameRotation( models[SPINE_BONE].rotation, RotationZ( QUARTER_TURN ) ) );
	EXPECT_TRUE( SameRotation( models[HEAD_BONE].rotation, RotationX( QUARTER_TURN ) ) );
}

TEST_F( AdditiveSpaceFixture, BonesWithoutWeightFollowTheirParent )
{
	const auto node = AddAdditiveBlend( cmf::AnimationAdditiveSpace::ModelRotation, NOD_ANIMATION, COUNTER_ANIMATION );
	const auto weights = graph.AddNode( cmf::AnimationNodeType::BoneWeights );
	ExpectOk( graph.SetBoneWeights( weights, { { "Head", 0.f } }, 1.f ) );
	ExpectOk( graph.Connect( { weights, 0 }, { node, ADDITIVE_WEIGHTS_INPUT } ) );
	const auto models = Evaluate( node );
	// Head keeps its local rotation from the pose: the nod, turned with the spine
	EXPECT_TRUE( SameRotation( models[SPINE_BONE].rotation, RotationZ( QUARTER_TURN ) ) );
	EXPECT_TRUE( SameRotation( models[HEAD_BONE].rotation, XMQuaternionMultiply( RotationX( QUARTER_TURN ), RotationZ( QUARTER_TURN ) ) ) );
}

TEST_F( AdditiveSpaceFixture, ModelRotationAddsTranslationsInTheSpaceOfTheParent )
{
	// Shift moves Head along the x axis of the spine, which Bend turns to the y axis of the model: one unit above the
	// head of the bent spine
	const auto models = Evaluate( AddAdditiveBlend( cmf::AnimationAdditiveSpace::ModelRotation, BEND_ANIMATION, SHIFT_ANIMATION ) );
	ExpectNear( models[HEAD_BONE].position, Vector3( -1.f, 1.f + 1.f, 0.f ), "head position" );
}

TEST_F( AdditiveSpaceFixture, ModelTransformAddsTranslationsInModelSpace )
{
	// Shift moves Head along the x axis of the model
	const auto models = Evaluate( AddAdditiveBlend( cmf::AnimationAdditiveSpace::ModelTransform, BEND_ANIMATION, SHIFT_ANIMATION ) );
	ExpectNear( models[HEAD_BONE].position, Vector3( 0.f, 1.f, 0.f ), "head position" );
	ExpectNear( RotateZAxis( models[HEAD_BONE].rotation ), Vector3( 0.f, 0.f, 1.f ), "head z axis" );
}

TEST_F( AdditiveSpaceFixture, AdditiveBlendSpacesApplyTheirAnimationsInModelSpace )
{
	const auto models = Evaluate( AddAdditiveBlend1D( cmf::AnimationAdditiveSpace::ModelRotation, BEND_ANIMATION, NOD_ANIMATION ) );
	ExpectNear( RotateZAxis( models[HEAD_BONE].rotation ), Vector3( 0.f, -1.f, 0.f ), "head z axis" );
}

TEST_F( AdditiveSpaceFixture, AdditiveBlendSpacesBlendTheModelSpaceDifferences )
{
	// Nod relative to the rest pose and Nod relative to its own frame, which adds nothing, have half the weight each
	const auto node = AddAdditiveBlend1D( cmf::AnimationAdditiveSpace::ModelRotation, BEND_ANIMATION, NOD_ANIMATION );
	auto settings = *graph.GetSettings<cmf::AnimationAdditiveBlend1DSettings>( node );
	auto frameEntry = settings.entries[0];
	frameEntry.x = 1.f;
	frameEntry.basePose = cmf::AnimationAdditiveBasePose::AnimationFrame;
	settings.entries.push_back( frameEntry );
	ExpectOk( graph.SetAdditiveBlend1D( node, settings ) );
	ExpectOk( graph.SetInputConstant( { node, 0 }, HALF ) );
	const auto models = Evaluate( node );
	const float component = std::sqrt( HALF );
	ExpectNear( RotateZAxis( models[HEAD_BONE].rotation ), Vector3( 0.f, -component, component ), "head z axis" );
}

TEST_F( AdditiveSpaceFixture, AdditiveBlendSpacesTranslateInModelSpace )
{
	const auto models = Evaluate( AddAdditiveBlend1D( cmf::AnimationAdditiveSpace::ModelTransform, BEND_ANIMATION, SHIFT_ANIMATION ) );
	ExpectNear( models[HEAD_BONE].position, Vector3( 0.f, 1.f, 0.f ), "head position" );
}

}
