// Copyright © 2026 CCP ehf.

#include "gtest/gtest.h"

#include "networktestutils.h"

#include "cmf/animationnetworkinstance.h"

#include <algorithm>
#include <string>
#include <vector>

namespace networktest
{
namespace
{

constexpr const char* CAM_PATH = "markers/lift.cam";
constexpr const char* UPPER_CASE_CAM_PATH = "markers/LIFT.CAM";
constexpr float HALF = 0.5f;
constexpr float EPSILON = 1e-5f;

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

/** Returns a CAM file with one marker for an animation of ASSET_PATH. */
std::vector<uint8_t> MakeCamFile( const char* animationName )
{
	cmf::MemoryAllocator allocator;
	cmf::cam::MarkerFile markers;
	markers.cmfPath = allocator.AllocateString( ASSET_PATH );
	cmf::cam::AnimationMarkers animation;
	animation.animationName = allocator.AllocateString( animationName );
	cmf::cam::Track track;
	track.name = allocator.AllocateString( "Events" );
	cmf::cam::Marker marker;
	marker.name = allocator.AllocateString( "Peak" );
	marker.time = 1.f;
	cmf::Modify( track.markers, allocator ).push_back( marker );
	cmf::Modify( animation.tracks, allocator ).push_back( track );
	cmf::Modify( markers.animations, allocator ).push_back( animation );
	std::vector<uint8_t> file;
	ExpectOk( cmf::SaveAnimationMarkers( markers, file ) );
	return file;
}

/** Networks whose root graph outputs an AnimationSample node. The skeleton comes from ASSET_PATH. */
struct MarkerLoadingFixture : public ::testing::Test
{
	TestAsset asset;
	FakeLoader loader;

	MarkerLoadingFixture()
	{
		loader.AddAsset( ASSET_PATH, &asset.data );
		loader.AddCam( CAM_PATH, MakeCamFile( LIFT_ANIMATION ) );
	}

	/** Builds a network sampling an animation of an asset; the animation name is the one stored in the node. */
	std::vector<uint8_t> BuildSampleNetwork( const char* assetPath, const char* animationName )
	{
		cmf::AnimationNetworkBuilder builder( loader );
		const auto output = SetUpNetwork( builder );
		auto& root = builder.GetRootGraph();
		const auto sample = root.AddNode( cmf::AnimationNodeType::AnimationSample );
		ExpectOk( root.SetAnimation( sample, assetPath, animationName ) );
		ExpectOk( root.Connect( { sample, 0 }, { output, 0 } ) );
		return SaveNetwork( builder );
	}
};

TEST_F( MarkerLoadingFixture, SampleNodePlaysTheAnimationItNames )
{
	cmf::AnimationNetwork network( loader );
	ExpectOk( network.Load( BuildSampleNetwork( CAM_PATH, LIFT_ANIMATION ) ) );
	ASSERT_TRUE( network.IsReady() ) << Join( network.GetErrors() );
	EXPECT_TRUE( network.GetWarnings().empty() ) << Join( network.GetWarnings() );

	const auto& data = *network.GetData();
	const auto& sample = data.graphs[0].animationSampleNodes[0];
	EXPECT_EQ( cmf::ToStdStringView( sample.animationName ), LIFT_ANIMATION );
	const auto* animation = network.GetAnimation( sample );
	ASSERT_NE( animation, nullptr );
	EXPECT_EQ( cmf::ToStdStringView( animation->name ), LIFT_ANIMATION );

	const auto* markers = network.GetAssetMarkers( sample.assetIndex );
	ASSERT_NE( markers, nullptr );
	EXPECT_NE( cmf::cam::FindAnimationMarkers( *markers, LIFT_ANIMATION ), nullptr );
	EXPECT_EQ( network.GetAssetData( sample.assetIndex ), &asset.data );
	EXPECT_EQ( network.GetAssetMarkers( data.skeletonAsset ), nullptr );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	const auto& leaf = instance.GetLocalTransforms()[LEAF_BONE].position;
	EXPECT_NEAR( leaf.y, LiftPosition( HALF ).y, EPSILON );
}

TEST_F( MarkerLoadingFixture, AnimationsWithoutMarkersPlayFromTheCmfFile )
{
	cmf::AnimationNetwork network( loader );
	ExpectOk( network.Load( BuildSampleNetwork( CAM_PATH, MOVE_ANIMATION ) ) );
	ASSERT_TRUE( network.IsReady() ) << Join( network.GetErrors() );
	EXPECT_TRUE( network.GetWarnings().empty() ) << Join( network.GetWarnings() );

	const auto& sample = network.GetData()->graphs[0].animationSampleNodes[0];
	const auto* animation = network.GetAnimation( sample );
	ASSERT_NE( animation, nullptr );
	EXPECT_EQ( cmf::ToStdStringView( animation->name ), MOVE_ANIMATION );
	const auto* markers = network.GetAssetMarkers( sample.assetIndex );
	ASSERT_NE( markers, nullptr );
	EXPECT_EQ( cmf::cam::FindAnimationMarkers( *markers, MOVE_ANIMATION ), nullptr );

	cmf::AnimationNetworkInstance instance( network );
	instance.Update( HALF );
	EXPECT_TRUE( instance.Evaluate() );
}

TEST_F( MarkerLoadingFixture, CamExtensionIsCaseInsensitive )
{
	loader.AddCam( UPPER_CASE_CAM_PATH, MakeCamFile( LIFT_ANIMATION ) );
	cmf::AnimationNetwork network( loader );
	ExpectOk( network.Load( BuildSampleNetwork( UPPER_CASE_CAM_PATH, LIFT_ANIMATION ) ) );
	ASSERT_TRUE( network.IsReady() ) << Join( network.GetErrors() );
	EXPECT_NE( network.GetAssetMarkers( network.GetData()->graphs[0].animationSampleNodes[0].assetIndex ), nullptr );
	// The builder that saved the network requested it too
	const auto& requests = loader.GetCamRequests();
	EXPECT_FALSE( requests.empty() );
	EXPECT_TRUE( std::all_of( requests.begin(), requests.end(), []( const std::string& path ) { return path == UPPER_CASE_CAM_PATH; } ) );
}

TEST_F( MarkerLoadingFixture, BuilderResolvesTheAnimationOfCamFiles )
{
	cmf::AnimationNetworkBuilder builder( loader );
	const auto output = SetUpNetwork( builder );
	auto& root = builder.GetRootGraph();
	const auto sample = root.AddNode( cmf::AnimationNodeType::AnimationSample );
	ExpectOk( root.SetAnimation( sample, CAM_PATH, LIFT_ANIMATION ) );
	ExpectOk( root.Connect( { sample, 0 }, { output, 0 } ) );
	EXPECT_TRUE( builder.IsReady() ) << Join( builder.GetErrors() );
	EXPECT_TRUE( builder.GetWarnings().empty() ) << Join( builder.GetWarnings() );

	const auto* animation = builder.GetAnimation( CAM_PATH, LIFT_ANIMATION );
	ASSERT_NE( animation, nullptr );
	EXPECT_EQ( cmf::ToStdStringView( animation->name ), LIFT_ANIMATION );
	const auto* other = builder.GetAnimation( CAM_PATH, MOVE_ANIMATION );
	ASSERT_NE( other, nullptr );
	EXPECT_EQ( cmf::ToStdStringView( other->name ), MOVE_ANIMATION );
	EXPECT_EQ( builder.GetAssetData( CAM_PATH ), &asset.data );
	ASSERT_NE( builder.GetAssetMarkers( CAM_PATH ), nullptr );
	EXPECT_EQ( builder.GetAssetMarkers( ASSET_PATH ), nullptr );
	const auto* plain = builder.GetAnimation( ASSET_PATH, MOVE_ANIMATION );
	ASSERT_NE( plain, nullptr );
	EXPECT_EQ( cmf::ToStdStringView( plain->name ), MOVE_ANIMATION );
}

TEST_F( MarkerLoadingFixture, MissingAnimationIsAWarning )
{
	const std::string expected = "animation 'Missing' of 'markers/lift.cam' not found in 'assets/character.cmf'";

	cmf::AnimationNetworkBuilder builder( loader );
	const auto output = SetUpNetwork( builder );
	auto& root = builder.GetRootGraph();
	const auto sample = root.AddNode( cmf::AnimationNodeType::AnimationSample );
	ExpectOk( root.SetAnimation( sample, CAM_PATH, "Missing" ) );
	ExpectOk( root.Connect( { sample, 0 }, { output, 0 } ) );
	EXPECT_TRUE( builder.IsReady() );
	EXPECT_TRUE( Contains( builder.GetWarnings(), expected ) ) << Join( builder.GetWarnings() );

	cmf::AnimationNetwork network( loader );
	ExpectOk( network.Load( SaveNetwork( builder ) ) );
	EXPECT_TRUE( network.IsReady() );
	EXPECT_TRUE( Contains( network.GetWarnings(), expected ) ) << Join( network.GetWarnings() );
}

TEST_F( MarkerLoadingFixture, FailedLoadsAreWarnings )
{
	constexpr const char* unknownCam = "markers/unknown.cam";
	constexpr const char* brokenCam = "markers/broken.cam";
	cmf::MemoryAllocator allocator;
	cmf::cam::MarkerFile markers;
	markers.cmfPath = allocator.AllocateString( "assets/unknown.cmf" );
	std::vector<uint8_t> file;
	ExpectOk( cmf::SaveAnimationMarkers( markers, file ) );
	loader.AddCam( brokenCam, file );

	for( const auto* path : { unknownCam, brokenCam } )
	{
		cmf::AnimationNetwork network( loader );
		ExpectOk( network.Load( BuildSampleNetwork( path, "" ) ) );
		EXPECT_TRUE( network.IsReady() );
		EXPECT_TRUE( Contains( network.GetWarnings(), std::string( "failed to load animation asset '" ) + path + "'" ) ) << Join( network.GetWarnings() );
	}
}

TEST_F( MarkerLoadingFixture, LoadsAsynchronouslyAndReleasesBothFiles )
{
	loader.SetDeferred( true );
	{
		cmf::AnimationNetwork network( loader );
		ExpectOk( network.Load( BuildSampleNetwork( CAM_PATH, "" ) ) );
		EXPECT_TRUE( network.HasPendingAssets() );
		// The CAM file and the skeleton come first; the CMF file of the CAM file is requested once it is loaded
		loader.Complete();
		EXPECT_TRUE( network.HasPendingAssets() );
		loader.Complete();
		EXPECT_FALSE( network.HasPendingAssets() );
		EXPECT_TRUE( network.IsReady() ) << Join( network.GetErrors() );
	}
	EXPECT_EQ( loader.GetCamReferenceBalance( CAM_PATH ), 0 );
	EXPECT_EQ( loader.GetReferenceBalance( ASSET_PATH ), 0 );
}

TEST_F( MarkerLoadingFixture, UnloadingWhileTheCamFileLoadsReleasesIt )
{
	loader.SetDeferred( true );
	{
		cmf::AnimationNetwork network( loader );
		ExpectOk( network.Load( BuildSampleNetwork( CAM_PATH, "" ) ) );
	}
	loader.Complete();
	EXPECT_EQ( loader.GetCamReferenceBalance( CAM_PATH ), 0 );
	EXPECT_EQ( loader.GetReferenceBalance( ASSET_PATH ), 0 );
}

TEST_F( MarkerLoadingFixture, BuilderReleasesBothFiles )
{
	{
		cmf::AnimationNetworkBuilder builder( loader );
		auto& root = builder.GetRootGraph();
		const auto sample = root.AddNode( cmf::AnimationNodeType::AnimationSample );
		ExpectOk( root.SetAnimation( sample, CAM_PATH, "" ) );
		EXPECT_EQ( loader.GetCamReferenceBalance( CAM_PATH ), 1 );
		EXPECT_EQ( loader.GetReferenceBalance( ASSET_PATH ), 1 );
		// Changing the asset releases the CAM file and its CMF file
		ExpectOk( root.SetAnimation( sample, ASSET_PATH, LIFT_ANIMATION ) );
		EXPECT_EQ( loader.GetCamReferenceBalance( CAM_PATH ), 0 );
		EXPECT_EQ( loader.GetReferenceBalance( ASSET_PATH ), 1 );
		ExpectOk( root.SetAnimation( sample, CAM_PATH, "" ) );
	}
	EXPECT_EQ( loader.GetCamReferenceBalance( CAM_PATH ), 0 );
	EXPECT_EQ( loader.GetReferenceBalance( ASSET_PATH ), 0 );
}

TEST_F( MarkerLoadingFixture, BlendSpaceEntriesPlayCamFiles )
{
	cmf::AnimationNetworkBuilder builder( loader );
	const auto output = SetUpNetwork( builder );
	auto& root = builder.GetRootGraph();
	const auto blend = root.AddNode( cmf::AnimationNodeType::Blend1D );
	cmf::AnimationBlend1DSettings settings;
	settings.entries = { { CAM_PATH, LIFT_ANIMATION, 0.f }, { ASSET_PATH, MOVE_ANIMATION, 1.f } };
	ExpectOk( root.SetBlend1D( blend, settings ) );
	ExpectOk( root.Connect( { blend, 0 }, { output, 0 } ) );
	EXPECT_TRUE( builder.GetWarnings().empty() ) << Join( builder.GetWarnings() );

	cmf::AnimationNetwork network( loader );
	ExpectOk( network.Load( SaveNetwork( builder ) ) );
	ASSERT_TRUE( network.IsReady() ) << Join( network.GetErrors() );
	EXPECT_EQ( cmf::ToStdStringView( network.GetData()->graphs[0].blend1DNodes[0].entries[0].animationName ), LIFT_ANIMATION );

	// x is 0, so only the CAM entry contributes
	cmf::AnimationNetworkInstance instance( network );
	instance.Update( HALF );
	ASSERT_TRUE( instance.Evaluate() );
	EXPECT_NEAR( instance.GetLocalTransforms()[LEAF_BONE].position.y, LiftPosition( HALF ).y, EPSILON );
}

TEST_F( MarkerLoadingFixture, CamFilesCantHoldTheSkeleton )
{
	const std::string expected = "is a CAM file; the skeleton must come from a CMF file";
	cmf::AnimationNetworkBuilder builder( loader );
	builder.SetSkeleton( CAM_PATH, SKELETON_NAME );
	EXPECT_EQ( builder.GetSkeleton(), nullptr );
	EXPECT_TRUE( Contains( builder.GetErrors(), expected ) ) << Join( builder.GetErrors() );
}

TEST_F( MarkerLoadingFixture, CamFilesCantBeEmbedded )
{
	cmf::AnimationNetworkBuilder builder( loader );
	const auto result = builder.EmbedAsset( CAM_PATH, MakeCamFile( LIFT_ANIMATION ) );
	EXPECT_FALSE( result );
	EXPECT_NE( result.error.find( "CAM files can't be embedded" ), std::string::npos ) << result.error;
}

TEST_F( MarkerLoadingFixture, LoadersWithoutCamSupportReportFailures )
{
	struct CmfOnlyLoader : public cmf::AnimationAssetLoader
	{
		const cmf::Data* data = nullptr;
		void RequestLoadCmf( std::string_view /*path*/, CmfCallback onLoaded ) override
		{
			onLoaded( data );
		}
		void ReleaseCmf( std::string_view /*path*/ ) override
		{
		}
	};
	CmfOnlyLoader cmfOnly;
	cmfOnly.data = &asset.data;
	cmf::AnimationNetwork network( cmfOnly );
	ExpectOk( network.Load( BuildSampleNetwork( CAM_PATH, "" ) ) );
	EXPECT_TRUE( network.IsReady() );
	EXPECT_TRUE( Contains( network.GetWarnings(), "failed to load animation asset 'markers/lift.cam'" ) ) << Join( network.GetWarnings() );
}

}
}
