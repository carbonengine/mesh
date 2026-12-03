// Copyright © 2026 CCP ehf.

#include "testutils.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <utility>
#include <string>
#include <vector>

namespace canedittest
{
namespace
{

constexpr const char* WALK_REFERENCE = "res:/animations/walk.cmf";
constexpr canedit::Vec2 PASTE_ORIGIN = { 400.f, 300.f };
constexpr float EPSILON = 0.0001f;
constexpr float DIAGONAL = 0.70711f;
constexpr float DRAGGED_X = 0.25f;
constexpr float DRAGGED_Y = -0.5f;
constexpr float SMOOTHING_TIME_X = 2.f;
constexpr float SMOOTHING_TIME_Y = 0.5f;
constexpr float RANGE = 3.f;
/** Animations placed near the center are within this distance of it. */
constexpr float HALF_RANGE_LIMIT = 0.5f;
/** The center and the eight directions around it. */
constexpr size_t DIRECTION_COUNT = 9;
constexpr canedit::BlendGrid GRID = { 4, 6 };
/** A grid larger than MAX_BLEND_GRID, as written in a document. */
constexpr const char* LARGE_GRID = "5000";

std::vector<std::string> MakeReferences( size_t count )
{
	std::vector<std::string> references;
	references.reserve( count );
	for( size_t i = 0; i < count; ++i )
	{
		references.push_back( "res:/animations/direction" + std::to_string( i ) + ".cmf" );
	}
	return references;
}

/** A document whose root graph outputs a Blend2D node. */
struct Blend2DFixture : public EditorFixture
{
	cmf::AnimationNodeId blend;

	Blend2DFixture()
	{
		blend = Root().AddNode( cmf::AnimationNodeType::Blend2D );
		document.SetNodePosition( Root(), blend, {} );
		EXPECT_TRUE( Root().Connect( { blend, 0 }, { Output(), 0 } ) );
		document.MarkUnmodified();
	}

	[[nodiscard]] const cmf::AnimationBlend2DSettings& Settings()
	{
		return *Root().GetSettings<cmf::AnimationBlend2DSettings>( blend );
	}

	void ExpectPosition( uint32_t entry, float x, float y )
	{
		ASSERT_LT( entry, Settings().entries.size() );
		EXPECT_NEAR( Settings().entries[entry].x, x, EPSILON ) << "animation " << entry;
		EXPECT_NEAR( Settings().entries[entry].y, y, EPSILON ) << "animation " << entry;
	}

	/** Settings that differ from the defaults in every field. */
	static cmf::AnimationBlend2DSettings AllSettings()
	{
		cmf::AnimationBlend2DSettings settings;
		settings.entries = { { WALK_REFERENCE, networktest::MOVE_ANIMATION, 0.f, 1.f }, { WALK_REFERENCE, "", 1.f, -1.f } };
		settings.inputNameX = "speed";
		settings.inputNameY = "turn";
		settings.minX = -RANGE;
		settings.maxX = RANGE;
		settings.minY = -RANGE;
		settings.maxY = RANGE;
		settings.synchronized = true;
		settings.extrapolateSpeed = true;
		settings.smoothingX = cmf::AnimationBlendSmoothing::EaseInOut;
		settings.smoothingTimeX = SMOOTHING_TIME_X;
		settings.smoothingTimeY = SMOOTHING_TIME_Y;
		return settings;
	}

	/** Loads a document and returns the grid of its Blend2D node. */
	canedit::BlendGrid LoadGrid( const std::string& text, std::vector<std::string>& warnings )
	{
		canedit::Document loaded( loader, resolver );
		std::string error;
		EXPECT_TRUE( loaded.Deserialize( text, error, &warnings ) ) << error;
		const auto& root = loaded.GetNetwork().GetRootGraph();
		for( const auto node : root.GetNodes() )
		{
			if( root.GetNode( node )->type == cmf::AnimationNodeType::Blend2D )
			{
				return loaded.GetBlendGrid( root, node );
			}
		}
		ADD_FAILURE() << "no Blend2D node";
		return {};
	}

	static bool SameSettings( const cmf::AnimationBlend2DSettings& a, const cmf::AnimationBlend2DSettings& b )
	{
		return a.entries == b.entries && a.inputNameX == b.inputNameX && a.inputNameY == b.inputNameY && a.minX == b.minX && a.maxX == b.maxX && a.minY == b.minY && a.maxY == b.maxY && a.synchronized == b.synchronized && a.extrapolateSpeed == b.extrapolateSpeed && a.smoothingX == b.smoothingX && a.smoothingY == b.smoothingY && a.smoothingTimeX == b.smoothingTimeX && a.smoothingTimeY == b.smoothingTimeY && a.mode == b.mode;
	}
};

}

TEST_F( Blend2DFixture, Blend2DNodesOpenTheirOwnView )
{
	EXPECT_TRUE( session.CanEnter( blend ) );
	ASSERT_TRUE( session.EnterSubgraph( blend ) );
	EXPECT_EQ( session.GetBlendSpace(), blend );
	EXPECT_EQ( &session.GetGraph(), &Root() );
	EXPECT_FALSE( session.CanEnter( blend ) );
	EXPECT_EQ( document.FindPath( document.LocatePath( session.GetGraphPath() ) ), session.GetGraphPath() );
	ASSERT_TRUE( session.LeaveSubgraph() );
	EXPECT_TRUE( session.IsSelected( blend ) );
}

TEST_F( Blend2DFixture, TheFirstAnimationsSurroundTheCenter )
{
	ASSERT_TRUE( session.EnterSubgraph( blend ) );
	session.AddBlendSpaceEntries( MakeReferences( DIRECTION_COUNT ) );
	ASSERT_EQ( Settings().entries.size(), DIRECTION_COUNT );
	// The center, then clockwise from the top
	const std::array<std::pair<float, float>, DIRECTION_COUNT> expected = { { { 0.f, 0.f }, { 0.f, 1.f }, { DIAGONAL, DIAGONAL }, { 1.f, 0.f }, { DIAGONAL, -DIAGONAL }, { 0.f, -1.f }, { -DIAGONAL, -DIAGONAL }, { -1.f, 0.f }, { -DIAGONAL, DIAGONAL } } };
	for( uint32_t i = 0; i < DIRECTION_COUNT; ++i )
	{
		ExpectPosition( i, expected.at( i ).first, expected.at( i ).second );
	}
	EXPECT_EQ( session.GetSelectedBlendSpaceEntry(), static_cast<uint32_t>( DIRECTION_COUNT - 1 ) );
}

TEST_F( Blend2DFixture, TheFirstAnimationsSetTheRanges )
{
	ASSERT_TRUE( session.EnterSubgraph( blend ) );
	session.AddBlendSpaceEntries( MakeReferences( DIRECTION_COUNT ) );
	EXPECT_EQ( Settings().minX, -1.f );
	EXPECT_EQ( Settings().maxX, 1.f );
	EXPECT_EQ( Settings().minY, -1.f );
	EXPECT_EQ( Settings().maxY, 1.f );
	// Adding is one undo step
	ASSERT_TRUE( session.Undo() );
	EXPECT_TRUE( Settings().entries.empty() );
}

TEST_F( Blend2DFixture, LaterAnimationsGoToAFreePlaceNearTheCenter )
{
	ASSERT_TRUE( session.EnterSubgraph( blend ) );
	session.AddBlendSpaceEntries( MakeReferences( 2 ) );
	session.AddBlendSpaceEntries( { WALK_REFERENCE, WALK_REFERENCE } );
	const auto& entries = Settings().entries;
	ASSERT_EQ( entries.size(), 4u );
	std::set<std::pair<float, float>> positions;
	for( const auto& entry : entries )
	{
		positions.emplace( entry.x, entry.y );
	}
	EXPECT_EQ( positions.size(), entries.size() );
	EXPECT_LT( std::hypot( entries[2].x, entries[2].y ), HALF_RANGE_LIMIT );
	EXPECT_LT( std::hypot( entries[3].x, entries[3].y ), HALF_RANGE_LIMIT );
}

TEST_F( Blend2DFixture, DraggingMovesBothCoordinatesInOneStep )
{
	ASSERT_TRUE( session.EnterSubgraph( blend ) );
	session.AddBlendSpaceEntries( MakeReferences( 2 ) );
	session.BeginEdit();
	ASSERT_TRUE( session.SetBlendSpaceEntryPosition( 1, DRAGGED_X, 0.f ) );
	ASSERT_TRUE( session.SetBlendSpaceEntryPosition( 1, DRAGGED_X, DRAGGED_Y ) );
	session.EndEdit();
	ExpectPosition( 1, DRAGGED_X, DRAGGED_Y );
	ASSERT_TRUE( session.Undo() );
	ExpectPosition( 1, 0.f, 1.f );
	session.SelectBlendSpaceEntry( 0 );
	session.DeleteSelection();
	ASSERT_EQ( Settings().entries.size(), 1u );
	ExpectPosition( 0, 0.f, 1.f );
}

TEST_F( Blend2DFixture, SettingsSurviveSaving )
{
	const auto settings = AllSettings();
	ASSERT_TRUE( Root().SetBlend2D( blend, settings ) );
	canedit::Document loaded( loader, resolver );
	std::string error;
	std::vector<std::string> warnings;
	ASSERT_TRUE( loaded.Deserialize( document.Serialize(), error, &warnings ) ) << error;
	EXPECT_TRUE( warnings.empty() );
	const auto& root = loaded.GetNetwork().GetRootGraph();
	const auto nodes = root.GetNodes();
	const auto loadedBlend = std::find_if( nodes.begin(), nodes.end(), [&root]( cmf::AnimationNodeId node ) { return root.GetNode( node )->type == cmf::AnimationNodeType::Blend2D; } );
	ASSERT_NE( loadedBlend, nodes.end() );
	EXPECT_TRUE( SameSettings( *root.GetSettings<cmf::AnimationBlend2DSettings>( *loadedBlend ), settings ) );
	EXPECT_EQ( root.GetInputName( { *loadedBlend, 1 } ), "turn" );
}

TEST_F( Blend2DFixture, SettingsSurviveCopying )
{
	const auto settings = AllSettings();
	ASSERT_TRUE( Root().SetBlend2D( blend, settings ) );
	session.Select( blend );
	const auto pasted = session.Paste( session.CopySelection(), PASTE_ORIGIN );
	ASSERT_TRUE( pasted.error.empty() ) << pasted.error;
	ASSERT_EQ( pasted.nodes.size(), 1u );
	EXPECT_TRUE( SameSettings( *Root().GetSettings<cmf::AnimationBlend2DSettings>( pasted.nodes[0] ), settings ) );
}

TEST_F( Blend2DFixture, GridsAreAutomaticByDefault )
{
	EXPECT_EQ( document.GetBlendGrid( Root(), blend ), canedit::BlendGrid{} );
	const auto text = document.Serialize();
	EXPECT_EQ( text.find( "gridX" ), std::string::npos );
	EXPECT_EQ( text.find( "gridY" ), std::string::npos );
}

TEST_F( Blend2DFixture, GridsSurviveSaving )
{
	session.BeginEdit();
	document.SetBlendGrid( Root(), blend, GRID );
	session.EndEdit();
	EXPECT_TRUE( document.IsModified() );
	std::vector<std::string> warnings;
	EXPECT_EQ( LoadGrid( document.Serialize(), warnings ), GRID );
	EXPECT_TRUE( warnings.empty() );
}

TEST_F( Blend2DFixture, GridsSurviveCopying )
{
	document.SetBlendGrid( Root(), blend, GRID );
	session.Select( blend );
	const auto pasted = session.Paste( session.CopySelection(), PASTE_ORIGIN );
	ASSERT_EQ( pasted.nodes.size(), 1u );
	EXPECT_EQ( document.GetBlendGrid( Root(), pasted.nodes[0] ), GRID );
}

TEST_F( Blend2DFixture, GridChangesCanBeUndone )
{
	session.BeginEdit();
	document.SetBlendGrid( Root(), blend, GRID );
	session.EndEdit();
	ASSERT_TRUE( session.Undo() );
	EXPECT_EQ( document.GetBlendGrid( Root(), blend ), canedit::BlendGrid{} );
	ASSERT_TRUE( session.Redo() );
	EXPECT_EQ( document.GetBlendGrid( Root(), blend ), GRID );
}

TEST_F( Blend2DFixture, LargeGridsAreLimited )
{
	document.SetBlendGrid( Root(), blend, { canedit::MAX_BLEND_GRID + 1, GRID.y } );
	EXPECT_EQ( document.GetBlendGrid( Root(), blend ).x, canedit::MAX_BLEND_GRID );

	document.SetBlendGrid( Root(), blend, GRID );
	auto text = document.Serialize();
	const auto key = text.find( "\"gridX\"" );
	ASSERT_NE( key, std::string::npos );
	const auto value = text.find( std::to_string( GRID.x ), key );
	ASSERT_NE( value, std::string::npos );
	text.replace( value, 1, LARGE_GRID );
	std::vector<std::string> warnings;
	EXPECT_EQ( LoadGrid( text, warnings ).x, canedit::MAX_BLEND_GRID );
	EXPECT_NE( std::find( warnings.begin(), warnings.end(), std::string( "Grid " ) + LARGE_GRID + " is limited to 1000" ), warnings.end() );
}

TEST_F( Blend2DFixture, UnknownModesAreReported )
{
	auto text = document.Serialize();
	const std::string mode = "\"Triangulation\"";
	const auto position = text.find( mode, text.find( "\"mode\"" ) );
	ASSERT_NE( position, std::string::npos );
	text.replace( position, mode.size(), "\"Radial\"" );
	canedit::Document loaded( loader, resolver );
	std::string error;
	std::vector<std::string> warnings;
	ASSERT_TRUE( loaded.Deserialize( text, error, &warnings ) ) << error;
	EXPECT_NE( std::find( warnings.begin(), warnings.end(), "Unknown blend mode 'Radial'" ), warnings.end() );
}

}
