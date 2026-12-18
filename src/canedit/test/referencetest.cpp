// Copyright © 2026 CCP ehf.

#include "testutils.h"

#include <algorithm>
#include <iterator>

namespace canedittest
{
namespace
{

constexpr const char* CHILD_FILE = "networks/child.can";
constexpr const char* CHILD_REFERENCE = "res:/networks/child.can";
constexpr const char* TIME_PARAMETER = "time";
constexpr float HALF = 0.5f;

std::vector<uint8_t> ReadBytes( const std::filesystem::path& path )
{
	std::ifstream stream( path, std::ios::binary );
	return { std::istreambuf_iterator<char>( stream ), std::istreambuf_iterator<char>() };
}

cmf::AnimationNodeId FindReference( const cmf::AnimationGraphBuilder& graph )
{
	const auto nodes = graph.GetNodes();
	const auto it = std::find_if( nodes.begin(), nodes.end(), [&graph]( cmf::AnimationNodeId node ) { return graph.GetNode( node )->type == cmf::AnimationNodeType::NetworkReference; } );
	return it == nodes.end() ? cmf::AnimationNodeId{} : *it;
}

bool Contains( const std::vector<std::string>& messages, const std::string& text )
{
	return std::any_of( messages.begin(), messages.end(), [&text]( const std::string& message ) { return message.find( text ) != std::string::npos; } );
}

/** A document and a child network file with a "time" parameter that the tests reference. */
struct ReferenceFixture : public EditorFixture
{
	ReferenceFixture()
	{
		WriteFile( directory.GetPath() / CHILD_FILE, BuildChild( {} ) );
	}

	/** Builds a network with a "time" parameter that plays the rest pose and references the network at reference,
	* if it is set. */
	std::vector<uint8_t> BuildChild( const std::string& reference )
	{
		cmf::AnimationNetworkBuilder child( loader );
		child.SetSkeleton( CHARACTER_REFERENCE, networktest::SKELETON_NAME );
		cmf::AnimationParameter parameter;
		parameter.name = TIME_PARAMETER;
		parameter.defaultValue = HALF;
		EXPECT_NE( child.AddParameter( parameter ), cmf::AnimationNetworkBuilder::INVALID_PARAMETER );
		auto& graph = child.GetRootGraph();
		const auto output = graph.AddNode( cmf::AnimationNodeType::Output );
		auto pose = graph.AddNode( cmf::AnimationNodeType::RestPose );
		if( !reference.empty() )
		{
			pose = graph.AddNode( cmf::AnimationNodeType::NetworkReference );
			EXPECT_TRUE( graph.SetNetworkReference( pose, reference ) );
		}
		EXPECT_TRUE( graph.Connect( { pose, 0 }, { output, 0 } ) );
		std::vector<uint8_t> file;
		EXPECT_TRUE( child.Save( file ) );
		return file;
	}

	cmf::AnimationNodeId AddReference( const char* reference )
	{
		const auto node = Root().AddNode( cmf::AnimationNodeType::NetworkReference );
		EXPECT_TRUE( Root().SetNetworkReference( node, reference ) );
		EXPECT_TRUE( Root().RefreshReferenceInputs( node ) );
		EXPECT_TRUE( Root().Connect( { node, 0 }, { Output(), 0 } ) );
		return node;
	}
};

}

TEST_F( ReferenceFixture, LoaderReadsNetworkFiles )
{
	const cmf::can::Networks* loaded = nullptr;
	loader.RequestLoadNetwork( CHILD_REFERENCE, [&loaded]( const cmf::can::Networks* networks ) { loaded = networks; } );
	ASSERT_NE( loaded, nullptr );
	EXPECT_EQ( loaded->networks.size(), 1u );
	EXPECT_EQ( loader.GetReferenceCount( CHILD_REFERENCE ), 1u );
	EXPECT_TRUE( loader.IsLoaded( CHILD_REFERENCE ) );
	loader.ReleaseNetwork( CHILD_REFERENCE );
	EXPECT_EQ( loader.GetReferenceCount( CHILD_REFERENCE ), 0u );
}

TEST_F( ReferenceFixture, LoaderReportsMissingNetworkFiles )
{
	bool failed = false;
	loader.RequestLoadNetwork( "res:/missing.can", [&failed]( const cmf::can::Networks* networks ) { failed = networks == nullptr; } );
	EXPECT_TRUE( failed );
	EXPECT_NE( loader.GetError( "res:/missing.can" ), nullptr );
	loader.ReleaseNetwork( "res:/missing.can" );
	EXPECT_EQ( loader.GetError( "res:/missing.can" ), nullptr );
}

TEST_F( ReferenceFixture, LoaderValidatesNetworkFiles )
{
	auto file = BuildChild( {} );
	file.back() ^= 1;
	WriteFile( directory.GetPath() / "networks/corrupt.can", file );
	bool failed = false;
	loader.RequestLoadNetwork( "res:/networks/corrupt.can", [&failed]( const cmf::can::Networks* networks ) { failed = networks == nullptr; } );
	EXPECT_TRUE( failed );
	const auto* error = loader.GetError( "res:/networks/corrupt.can" );
	ASSERT_NE( error, nullptr );
	EXPECT_NE( error->find( "CRC mismatch" ), std::string::npos ) << *error;
	loader.ReleaseNetwork( "res:/networks/corrupt.can" );
}

TEST_F( ReferenceFixture, ReferenceNodesAreSavedAndLoaded )
{
	const auto reference = AddReference( CHILD_REFERENCE );
	ASSERT_TRUE( Root().SetInputConstant( { reference, 0 }, 1.f ) );
	ASSERT_TRUE( Root().SetReferenceInputOverridden( { reference, 0 }, true ) );
	const auto path = directory.GetPath() / "host.cane";
	std::string error;
	ASSERT_TRUE( document.SaveFile( path, error ) ) << error;

	canedit::Document loaded( loader, resolver );
	ASSERT_TRUE( loaded.LoadFile( path, error ) ) << error;
	const auto& graph = loaded.GetNetwork().GetRootGraph();
	const auto loadedReference = FindReference( graph );
	ASSERT_TRUE( loadedReference.IsSet() );
	const auto* settings = graph.GetSettings<cmf::AnimationNetworkReferenceSettings>( loadedReference );
	EXPECT_EQ( settings->networkPath, CHILD_REFERENCE );
	ASSERT_EQ( settings->inputs.size(), 1u );
	EXPECT_EQ( settings->inputs[0], ( cmf::AnimationReferenceInput{ TIME_PARAMETER, true } ) );
	EXPECT_FLOAT_EQ( graph.GetNode( loadedReference )->inputConstants[0], 1.f );
	EXPECT_TRUE( graph.GetConnection( { graph.GetOutputNode(), 0 } ).has_value() );
}

TEST_F( ReferenceFixture, StoredInputsAreKeptWhenTheNetworkChanges )
{
	AddReference( CHILD_REFERENCE );
	const auto path = directory.GetPath() / "host.cane";
	std::string error;
	ASSERT_TRUE( document.SaveFile( path, error ) ) << error;

	// The parameter is removed from the referenced network
	cmf::AnimationNetworkBuilder child( loader );
	child.SetSkeleton( CHARACTER_REFERENCE, networktest::SKELETON_NAME );
	auto& childGraph = child.GetRootGraph();
	ASSERT_TRUE( childGraph.Connect( { childGraph.AddNode( cmf::AnimationNodeType::RestPose ), 0 }, { childGraph.AddNode( cmf::AnimationNodeType::Output ), 0 } ) );
	std::vector<uint8_t> file;
	ASSERT_TRUE( child.Save( file ) );
	WriteFile( directory.GetPath() / CHILD_FILE, file );
	// The cached file is read again once no document uses it
	document.New();
	loader.Flush();

	canedit::Document loaded( loader, resolver );
	ASSERT_TRUE( loaded.LoadFile( path, error ) ) << error;
	const auto& graph = loaded.GetNetwork().GetRootGraph();
	const auto reference = FindReference( graph );
	EXPECT_EQ( graph.GetInputCount( reference ), 1u );
	EXPECT_TRUE( graph.AreReferenceInputsOutOfDate( reference ) );
}

TEST_F( ReferenceFixture, EmbeddedNetworksAreExported )
{
	ASSERT_TRUE( document.EmbedAsset( CHILD_REFERENCE ) );
	AddReference( CHILD_REFERENCE );
	const auto exported = directory.GetPath() / "host.can";
	std::string error;
	ASSERT_TRUE( document.Export( exported, error ) ) << error;

	// The child network file isn't needed anymore
	std::filesystem::remove( directory.GetPath() / CHILD_FILE );
	loader.Flush();
	cmf::AnimationNetwork network( loader );
	ASSERT_TRUE( network.Load( ReadBytes( exported ) ) );
	EXPECT_TRUE( network.IsReady() );
	EXPECT_TRUE( network.GetWarnings().empty() );
	const auto& reference = network.GetData()->graphs[0].networkReferenceNodes[0];
	EXPECT_EQ( reference.assetIndex, cmf::can::NO_INDEX );
	EXPECT_EQ( reference.embeddedNetwork, 1u );
}

TEST_F( ReferenceFixture, ReferencesToTheExportedFileAreCycles )
{
	WriteFile( directory.GetPath() / "networks/loop.can", BuildChild( "res:/networks/host.can" ) );
	AddReference( "res:/networks/loop.can" );
	EXPECT_FALSE( Contains( document.GetNetwork().GetErrors(), "cycle" ) );
	document.SetExportPath( directory.GetPath() / "networks/host.can" );
	EXPECT_TRUE( Contains( document.GetNetwork().GetErrors(), "network references form a cycle" ) );
}

}
