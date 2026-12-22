// Copyright © 2026 CCP ehf.

#include "animationSource.h"
#include "testutils.h"

namespace animmarkuptest
{
namespace
{

using AnimationSource = animmarkup::AnimationSource;

TEST_F( AssetFixture, AnimationsAreFoundInTheCmfFile )
{
	AnimationSource source;
	source.Update( loader, CHARACTER_REFERENCE, networktest::SLOW_ANIMATION );
	EXPECT_TRUE( source.GetError().empty() ) << source.GetError();
	ASSERT_NE( source.GetAnimation(), nullptr );
	EXPECT_EQ( source.GetDuration(), networktest::SLOW_DURATION );
	EXPECT_EQ( source.GetAnimationNames(), ( std::vector<std::string>{ networktest::MOVE_ANIMATION, networktest::LIFT_ANIMATION, networktest::SLOW_ANIMATION } ) );
	ASSERT_NE( source.GetSkeleton(), nullptr );
	EXPECT_EQ( source.GetSkeleton()->bones.size(), networktest::BONE_COUNT );
}

TEST_F( AssetFixture, MissingAnimationsAreReported )
{
	AnimationSource source;
	source.Update( loader, CHARACTER_REFERENCE, "Dance" );
	EXPECT_EQ( source.GetAnimation(), nullptr );
	EXPECT_EQ( source.GetDuration(), 0.f );
	EXPECT_FALSE( source.GetError().empty() );
	EXPECT_EQ( source.GetAnimationNames().size(), 3u ) << "the animations can still be chosen";

	source.Update( loader, CHARACTER_REFERENCE, "" );
	EXPECT_FALSE( source.GetError().empty() );
}

TEST_F( AssetFixture, MissingFilesAreReported )
{
	AnimationSource source;
	source.Update( loader, "res:/missing.cmf", networktest::MOVE_ANIMATION );
	EXPECT_FALSE( source.GetError().empty() );
	EXPECT_EQ( source.GetSkeleton(), nullptr );
	EXPECT_TRUE( source.GetAnimationNames().empty() );

	source.Update( loader, "", networktest::MOVE_ANIMATION );
	EXPECT_FALSE( source.GetError().empty() );
}

TEST_F( AssetFixture, FilesAreReadAgainAfterReload )
{
	AnimationSource source;
	source.Update( loader, "res:/late.cmf", networktest::MOVE_ANIMATION );
	EXPECT_FALSE( source.GetError().empty() );
	WriteFile( directory.GetPath() / "late.cmf", asset.BuildCmfFile() );
	source.Update( loader, "res:/late.cmf", networktest::MOVE_ANIMATION );
	EXPECT_FALSE( source.GetError().empty() ) << "failures are remembered";
	source.Reload();
	source.Update( loader, "res:/late.cmf", networktest::MOVE_ANIMATION );
	EXPECT_TRUE( source.GetError().empty() ) << source.GetError();
}

TEST_F( AssetFixture, PosesAreSampledAtClampedTimes )
{
	AnimationSource source;
	source.Update( loader, CHARACTER_REFERENCE, networktest::MOVE_ANIMATION );
	ASSERT_NE( source.GetSkeleton(), nullptr );
	cmf::SkeletonPose pose;
	std::vector<std::string> names;
	std::vector<float> weights;
	source.Sample( 1.f, *source.GetSkeleton(), pose, names, weights );
	ASSERT_EQ( pose.boneTransforms.size(), networktest::BONE_COUNT );
	EXPECT_FLOAT_EQ( pose.boneTransforms[networktest::CHILD_BONE].position.x, 1.f );
	EXPECT_TRUE( names.empty() );

	source.Sample( networktest::ANIMATION_DURATION + 1.f, *source.GetSkeleton(), pose, names, weights );
	EXPECT_FLOAT_EQ( pose.boneTransforms[networktest::CHILD_BONE].position.x, networktest::ANIMATION_DURATION );
}

TEST_F( AssetFixture, MissingAnimationsGiveTheRestPose )
{
	AnimationSource source;
	source.Update( loader, CHARACTER_REFERENCE, "Dance" );
	cmf::SkeletonPose pose;
	std::vector<std::string> names;
	std::vector<float> weights;
	source.Sample( 1.f, *source.GetSkeleton(), pose, names, weights );
	ASSERT_EQ( pose.boneTransforms.size(), networktest::BONE_COUNT );
	EXPECT_EQ( pose.boneTransforms[networktest::CHILD_BONE].position.x, 0.f );
}

}
}
