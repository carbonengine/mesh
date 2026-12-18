// Copyright © 2026 CCP ehf.

#include "testutils.h"

#include "runtimeAnimations.h"

namespace canedittest
{
namespace
{

constexpr canedit::Vec2 START = { 100.f, 50.f };

TEST_F( EditorFixture, NewRuntimeAnimationNodesGetUniqueNames )
{
	const auto first = session.AddNode( cmf::AnimationNodeType::RuntimeAnimation, START );
	const auto second = session.AddNode( cmf::AnimationNodeType::RuntimeAnimation, START );
	const auto* firstSettings = Root().GetSettings<cmf::AnimationRuntimeAnimationSettings>( first );
	const auto* secondSettings = Root().GetSettings<cmf::AnimationRuntimeAnimationSettings>( second );
	ASSERT_NE( firstSettings, nullptr );
	ASSERT_NE( secondSettings, nullptr );
	EXPECT_EQ( firstSettings->name, "RuntimeAnimation" );
	EXPECT_EQ( secondSettings->name, "RuntimeAnimation2" );
	// Freed names are given again
	ASSERT_TRUE( Root().SetRuntimeAnimationName( first, "Action" ) );
	EXPECT_EQ( canedit::MakeUniqueRuntimeAnimationName( document.GetNetwork() ), "RuntimeAnimation" );
}

TEST_F( EditorFixture, RuntimeAnimationNamesAreCountedInAllGraphs )
{
	const auto subgraphNode = Root().AddNode( cmf::AnimationNodeType::Subgraph );
	auto* subgraph = Root().GetSubgraph( subgraphNode );
	ASSERT_NE( subgraph, nullptr );
	const auto inner = subgraph->AddNode( cmf::AnimationNodeType::RuntimeAnimation );
	ASSERT_TRUE( subgraph->SetRuntimeAnimationName( inner, "Action" ) );
	const auto outer = Root().AddNode( cmf::AnimationNodeType::RuntimeAnimation );
	ASSERT_TRUE( Root().SetRuntimeAnimationName( outer, "Action" ) );
	Root().AddNode( cmf::AnimationNodeType::RuntimeAnimation );
	const auto names = canedit::CountRuntimeAnimationNames( document.GetNetwork() );
	EXPECT_EQ( names, ( std::map<std::string, uint32_t>{ { "Action", 2 } } ) );
}

}
}
