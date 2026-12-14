// Copyright © 2026 CCP ehf.

#include "testutils.h"

namespace canedittest
{
namespace
{

using PathResolver = editorcommon::PathResolver;

TEST( PathResolver, PlainPathsAreFilePaths )
{
	PathResolver resolver;
	resolver.SetPrefixes( { { "res", "/content" } } );
	EXPECT_EQ( resolver.Resolve( "characters/a.cmf" ), std::filesystem::path( "characters/a.cmf" ) );
	// Single letters are drive letters, not prefixes
	EXPECT_EQ( resolver.Resolve( "c:/content/a.cmf" ), std::filesystem::path( "c:/content/a.cmf" ) );
}

TEST( PathResolver, PrefixesMapToDirectories )
{
	PathResolver resolver;
	resolver.SetPrefixes( { { "res", "/content" } } );
	const auto expected = std::filesystem::path( "/content/characters/a.cmf" ).lexically_normal();
	EXPECT_EQ( resolver.Resolve( "res:/characters/a.cmf" ), expected );
	EXPECT_EQ( resolver.Resolve( "res:characters/a.cmf" ), expected );
	EXPECT_EQ( resolver.Resolve( "res://characters/a.cmf" ), expected );
}

TEST( PathResolver, UnknownPrefixesAreErrors )
{
	const PathResolver resolver;
	std::string error;
	EXPECT_FALSE( resolver.Resolve( "art:/a.cmf", &error ).has_value() );
	EXPECT_EQ( error, "Unknown path prefix 'art'" );
}

TEST( PathResolver, ReferencesUseTheMostSpecificPrefix )
{
	PathResolver resolver;
	resolver.SetPrefixes( { { "res", "/content" }, { "chars", "/content/characters/" } } );
	EXPECT_EQ( resolver.MakeReference( "/content/characters/soldier/a.cmf" ), "chars:/soldier/a.cmf" );
	EXPECT_EQ( resolver.MakeReference( "/content/props/b.cmf" ), "res:/props/b.cmf" );
	EXPECT_EQ( resolver.MakeReference( "/contents/b.cmf" ), "/contents/b.cmf" ) << "only whole directory names match";
	EXPECT_EQ( resolver.MakeReference( "/other/c.cmf" ), "/other/c.cmf" );
}

TEST( PathResolver, PrefixNamesAreValidated )
{
	EXPECT_TRUE( PathResolver::ValidatePrefixName( "res" ).empty() );
	EXPECT_FALSE( PathResolver::ValidatePrefixName( "c" ).empty() );
	EXPECT_FALSE( PathResolver::ValidatePrefixName( "my prefix" ).empty() );
}

TEST_F( EditorFixture, LoaderSharesFilesBetweenReferences )
{
	const cmf::Data* first = nullptr;
	const cmf::Data* second = nullptr;
	loader.RequestLoadCmf( CHARACTER_REFERENCE, [&first]( const cmf::Data* data ) { first = data; } );
	loader.RequestLoadCmf( CHARACTER_REFERENCE, [&second]( const cmf::Data* data ) { second = data; } );
	ASSERT_NE( first, nullptr );
	EXPECT_EQ( first, second );
	EXPECT_EQ( first->skeletons.size(), 1u );
	// The document's skeleton reference is the third one
	EXPECT_EQ( loader.GetReferenceCount( CHARACTER_REFERENCE ), 3u );
	loader.ReleaseCmf( CHARACTER_REFERENCE );
	loader.ReleaseCmf( CHARACTER_REFERENCE );
	EXPECT_EQ( loader.GetReferenceCount( CHARACTER_REFERENCE ), 1u );
	EXPECT_TRUE( loader.IsLoaded( CHARACTER_REFERENCE ) );
}

TEST_F( EditorFixture, LoaderReportsMissingFilesWhileTheyAreReferenced )
{
	const cmf::Data* data = &asset.data;
	loader.RequestLoadCmf( "res:/missing.cmf", [&data]( const cmf::Data* loaded ) { data = loaded; } );
	EXPECT_EQ( data, nullptr );
	ASSERT_NE( loader.GetError( "res:/missing.cmf" ), nullptr );
	EXPECT_NE( loader.GetError( "res:/missing.cmf" )->find( "Cannot open" ), std::string::npos );
	EXPECT_EQ( loader.GetErrors().size(), 1u );

	loader.ReleaseCmf( "res:/missing.cmf" );
	EXPECT_EQ( loader.GetError( "res:/missing.cmf" ), nullptr );
	EXPECT_TRUE( loader.GetErrors().empty() );
}

TEST_F( EditorFixture, LoaderReportsInvalidFiles )
{
	WriteFile( directory.GetPath() / "broken.cmf", { 1, 2, 3 } );
	loader.RequestLoadCmf( "res:/broken.cmf", []( const cmf::Data* ) {} );
	ASSERT_NE( loader.GetError( "res:/broken.cmf" ), nullptr );
	EXPECT_NE( loader.GetError( "res:/broken.cmf" )->find( "invalid CMF file" ), std::string::npos );
	loader.ReleaseCmf( "res:/broken.cmf" );
}

/** Returns a CAM file with a marker for the Move animation of the character file. */
std::vector<uint8_t> MakeCamFile()
{
	cmf::MemoryAllocator allocator;
	cmf::cam::MarkerFile markers;
	markers.cmfPath = allocator.AllocateString( CHARACTER_REFERENCE );
	cmf::cam::AnimationMarkers move;
	move.animationName = allocator.AllocateString( networktest::MOVE_ANIMATION );
	cmf::cam::Track track;
	track.name = allocator.AllocateString( "Feet" );
	cmf::cam::Marker marker;
	marker.name = allocator.AllocateString( "Step" );
	marker.time = 1.f;
	cmf::Modify( track.markers, allocator ).push_back( marker );
	cmf::Modify( move.tracks, allocator ).push_back( track );
	cmf::Modify( markers.animations, allocator ).push_back( move );
	std::vector<uint8_t> file;
	EXPECT_TRUE( cmf::SaveAnimationMarkers( markers, file ) );
	return file;
}

constexpr const char* CAM_REFERENCE = "res:/markers/move.cam";

TEST_F( EditorFixture, LoaderLoadsCamFiles )
{
	WriteFile( directory.GetPath() / "markers" / "move.cam", MakeCamFile() );
	const cmf::cam::MarkerFile* loaded = nullptr;
	loader.RequestLoadCam( CAM_REFERENCE, [&loaded]( const cmf::cam::MarkerFile* markers ) { loaded = markers; } );
	ASSERT_NE( loaded, nullptr );
	ASSERT_EQ( loaded->animations.size(), 1u );
	EXPECT_EQ( cmf::ToStdStringView( loaded->animations[0].animationName ), networktest::MOVE_ANIMATION );
	EXPECT_TRUE( loader.IsLoaded( CAM_REFERENCE ) );
	EXPECT_EQ( loader.GetReferenceCount( CAM_REFERENCE ), 1u );
	loader.ReleaseCam( CAM_REFERENCE );
	EXPECT_EQ( loader.GetReferenceCount( CAM_REFERENCE ), 0u );
}

TEST_F( EditorFixture, NetworksLoadAnimationsThroughCamFiles )
{
	WriteFile( directory.GetPath() / "markers" / "move.cam", MakeCamFile() );
	auto& graph = Root();
	const auto sample = graph.AddNode( cmf::AnimationNodeType::AnimationSample );
	EXPECT_TRUE( graph.SetAnimation( sample, CAM_REFERENCE, networktest::MOVE_ANIMATION ) );
	const auto& network = document.GetNetwork();
	EXPECT_NE( network.GetAssetMarkers( CAM_REFERENCE ), nullptr );
	const auto* animation = network.GetAnimation( CAM_REFERENCE, networktest::MOVE_ANIMATION );
	ASSERT_NE( animation, nullptr );
	EXPECT_EQ( cmf::ToStdStringView( animation->name ), networktest::MOVE_ANIMATION );
	EXPECT_EQ( loader.GetReferenceCount( CAM_REFERENCE ), 1u );
}

TEST_F( EditorFixture, LoaderReportsInvalidCamFiles )
{
	WriteFile( directory.GetPath() / "broken.cam", { 1, 2, 3 } );
	const cmf::cam::MarkerFile* loaded = nullptr;
	loader.RequestLoadCam( "res:/broken.cam", [&loaded]( const cmf::cam::MarkerFile* markers ) { loaded = markers; } );
	EXPECT_EQ( loaded, nullptr );
	ASSERT_NE( loader.GetError( "res:/broken.cam" ), nullptr );
	EXPECT_NE( loader.GetError( "res:/broken.cam" )->find( "invalid CAM file" ), std::string::npos );
	EXPECT_EQ( loader.GetErrors().size(), 1u );
	loader.ReleaseCam( "res:/broken.cam" );
	EXPECT_TRUE( loader.GetErrors().empty() );
}
}
}
