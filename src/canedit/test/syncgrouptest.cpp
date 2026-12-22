// Copyright © 2026 CCP ehf.

#include "testutils.h"

#include "syncGroups.h"

#include <nlohmann/json.hpp>

#include <iterator>
#include <set>
#include <string>

namespace canedittest
{
namespace
{

constexpr const char* WALK = "walk";
constexpr const char* RUN = "run";
constexpr const char* CHILD_FILE = "networks/child.can";
constexpr const char* CHILD_REFERENCE = "res:/networks/child.can";
constexpr uint32_t COLOR_COUNT = 10;

nlohmann::json ReadJson( const std::filesystem::path& path )
{
	std::ifstream stream( path, std::ios::binary );
	const std::string text{ std::istreambuf_iterator<char>( stream ), std::istreambuf_iterator<char>() };
	return nlohmann::json::parse( text );
}

cmf::AnimationNodeId AddSample( cmf::AnimationGraphBuilder& graph, const char* group, cmf::AnimationSyncRole role )
{
	const auto sample = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
	EXPECT_TRUE( graph.SetAnimation( sample, CHARACTER_REFERENCE, networktest::MOVE_ANIMATION ) );
	EXPECT_TRUE( graph.SetSyncGroup( sample, group ) );
	EXPECT_TRUE( graph.SetSyncRole( sample, role ) );
	return sample;
}

}

TEST( SyncGroupNames, RolesHaveNames )
{
	for( const auto role : canedit::SYNC_ROLES )
	{
		EXPECT_EQ( canedit::FindSyncRole( canedit::GetSyncRoleName( role ) ), role );
	}
	EXPECT_EQ( canedit::GetSyncRoleName( cmf::AnimationSyncRole::Follower ), std::string( "Follower" ) );
	EXPECT_FALSE( canedit::FindSyncRole( "Boss" ).has_value() );
}

TEST( SyncGroupNames, ColorsDependOnlyOnTheName )
{
	EXPECT_EQ( canedit::GetSyncGroupColorIndex( WALK, COLOR_COUNT ), canedit::GetSyncGroupColorIndex( std::string( "walk" ), COLOR_COUNT ) );
	EXPECT_LT( canedit::GetSyncGroupColorIndex( RUN, COLOR_COUNT ), COLOR_COUNT );
	EXPECT_EQ( canedit::GetSyncGroupColorIndex( RUN, 0 ), 0u );
}

TEST_F( EditorFixture, SyncSettingsAreStoredInDocuments )
{
	auto& root = Root();
	const auto blend = root.AddNode( cmf::AnimationNodeType::Blend );
	ASSERT_TRUE( root.Connect( { blend, 0 }, { Output(), 0 } ) );
	ASSERT_TRUE( root.Connect( { AddSample( root, WALK, cmf::AnimationSyncRole::Follower ), 0 }, { blend, 0 } ) );
	ASSERT_TRUE( root.Connect( { AddSample( root, "", cmf::AnimationSyncRole::WeightedLeader ), 0 }, { blend, 1 } ) );

	const auto path = directory.GetPath() / "network.cane";
	std::string error;
	ASSERT_TRUE( document.SaveFile( path, error ) ) << error;
	const auto json = ReadJson( path );
	const auto& nodes = json["graph"]["nodes"];
	ASSERT_EQ( nodes.size(), 4u );
	EXPECT_EQ( nodes[2]["settings"]["syncGroup"], WALK );
	EXPECT_EQ( nodes[2]["settings"]["syncRole"], "Follower" );
	EXPECT_FALSE( nodes[3]["settings"].contains( "syncGroup" ) ) << "default values are not written";
	EXPECT_FALSE( nodes[3]["settings"].contains( "syncRole" ) );

	canedit::Document loaded( loader, resolver );
	std::vector<std::string> warnings;
	ASSERT_TRUE( loaded.LoadFile( path, error, &warnings ) ) << error;
	EXPECT_TRUE( warnings.empty() );
	EXPECT_EQ( networktest::SaveNetwork( loaded.GetNetwork() ), networktest::SaveNetwork( document.GetNetwork() ) );
}

TEST_F( EditorFixture, UnknownSyncRolesAreReported )
{
	ASSERT_TRUE( Root().Connect( { AddSample( Root(), WALK, cmf::AnimationSyncRole::Leader ), 0 }, { Output(), 0 } ) );
	const auto path = directory.GetPath() / "network.cane";
	std::string error;
	ASSERT_TRUE( document.SaveFile( path, error ) ) << error;
	auto json = ReadJson( path );
	json["graph"]["nodes"][1]["settings"]["syncRole"] = "Boss";
	const auto text = json.dump();
	WriteFile( path, { text.begin(), text.end() } );

	canedit::Document loaded( loader, resolver );
	std::vector<std::string> warnings;
	ASSERT_TRUE( loaded.LoadFile( path, error, &warnings ) ) << error;
	EXPECT_EQ( warnings, std::vector<std::string>{ "Unknown sync role 'Boss'" } );
	const auto& loadedRoot = loaded.GetNetwork().GetRootGraph();
	const auto* settings = loadedRoot.GetSettings<cmf::AnimationSampleSettings>( loadedRoot.GetNodes().at( 1 ) );
	ASSERT_NE( settings, nullptr );
	EXPECT_EQ( settings->syncGroup, WALK ) << "the rest of the settings are kept";
	EXPECT_EQ( settings->syncRole, cmf::AnimationSyncRole::WeightedLeader );
}

TEST_F( EditorFixture, SyncEditsCanBeUndone )
{
	const auto sample = session.AddNode( cmf::AnimationNodeType::AnimationSample, {} );
	{
		const canedit::ScopedEdit edit( session );
		ASSERT_TRUE( Root().SetSyncGroup( sample, WALK ) );
	}
	{
		const canedit::ScopedEdit edit( session );
		ASSERT_TRUE( Root().SetSyncRole( sample, cmf::AnimationSyncRole::Leader ) );
	}
	ASSERT_TRUE( session.Undo() );
	// Undo reloads the network, so graph references must be fetched again
	const auto* settings = Root().GetSettings<cmf::AnimationSampleSettings>( sample );
	ASSERT_NE( settings, nullptr );
	EXPECT_EQ( settings->syncGroup, WALK );
	EXPECT_EQ( settings->syncRole, cmf::AnimationSyncRole::WeightedLeader );
	ASSERT_TRUE( session.Undo() );
	EXPECT_TRUE( Root().GetSettings<cmf::AnimationSampleSettings>( sample )->syncGroup.empty() );
	ASSERT_TRUE( session.Redo() );
	ASSERT_TRUE( session.Redo() );
	EXPECT_EQ( Root().GetSettings<cmf::AnimationSampleSettings>( sample )->syncRole, cmf::AnimationSyncRole::Leader );
}

TEST_F( EditorFixture, SyncSettingsAreCopied )
{
	const auto sample = session.AddNode( cmf::AnimationNodeType::AnimationSample, {} );
	ASSERT_TRUE( Root().SetSyncGroup( sample, RUN ) );
	ASSERT_TRUE( Root().SetSyncRole( sample, cmf::AnimationSyncRole::Follower ) );
	session.SetSelection( { sample } );
	const auto result = session.Paste( session.CopySelection(), {} );
	ASSERT_EQ( result.nodes.size(), 1u );
	const auto* settings = Root().GetSettings<cmf::AnimationSampleSettings>( result.nodes[0] );
	ASSERT_NE( settings, nullptr );
	EXPECT_EQ( settings->syncGroup, RUN );
	EXPECT_EQ( settings->syncRole, cmf::AnimationSyncRole::Follower );
}

TEST_F( EditorFixture, SyncGroupsAreCollectedFromAllGraphs )
{
	// A child network with a group of its own
	cmf::AnimationNetworkBuilder child( loader );
	child.SetSkeleton( CHARACTER_REFERENCE, networktest::SKELETON_NAME );
	auto& childRoot = child.GetRootGraph();
	ASSERT_TRUE( childRoot.Connect( { AddSample( childRoot, "child", cmf::AnimationSyncRole::Leader ), 0 }, { childRoot.AddNode( cmf::AnimationNodeType::Output ), 0 } ) );
	std::vector<uint8_t> file;
	ASSERT_TRUE( child.Save( file ) );
	WriteFile( directory.GetPath() / CHILD_FILE, file );

	auto& root = Root();
	AddSample( root, WALK, cmf::AnimationSyncRole::WeightedLeader );
	const auto subgraphNode = root.AddNode( cmf::AnimationNodeType::Subgraph );
	AddSample( *root.GetSubgraph( subgraphNode ), RUN, cmf::AnimationSyncRole::WeightedLeader );
	const auto machine = root.AddNode( cmf::AnimationNodeType::StateMachine );
	const auto state = root.AddState( machine, "Idle" );
	AddSample( *root.GetStateGraph( machine, state ), "idle", cmf::AnimationSyncRole::WeightedLeader );
	const auto reference = root.AddNode( cmf::AnimationNodeType::NetworkReference );
	ASSERT_TRUE( root.SetNetworkReference( reference, CHILD_REFERENCE ) );
	AddSample( root, "", cmf::AnimationSyncRole::WeightedLeader );

	const auto& network = document.GetNetwork();
	EXPECT_EQ( canedit::CollectSyncGroups( network ), ( std::set<std::string>{ "child", "idle", RUN, WALK } ) );
	EXPECT_EQ( canedit::CollectContainedSyncGroups( network, root, subgraphNode ), ( std::set<std::string>{ RUN } ) );
	EXPECT_EQ( canedit::CollectContainedSyncGroups( network, root, machine ), ( std::set<std::string>{ "idle" } ) );
	EXPECT_EQ( canedit::CollectContainedSyncGroups( network, root, reference ), ( std::set<std::string>{ "child" } ) );
	EXPECT_TRUE( canedit::CollectContainedSyncGroups( network, root, Output() ).empty() );
	EXPECT_EQ( canedit::CollectGraphSyncGroups( network, *root.GetStateGraph( machine, state ) ), ( std::set<std::string>{ "idle" } ) );
}

}
