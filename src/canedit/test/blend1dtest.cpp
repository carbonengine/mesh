// Copyright © 2026 CCP ehf.

#include "testutils.h"

#include <algorithm>
#include <string>
#include <vector>

namespace canedittest
{
namespace
{

constexpr const char* MOVE_REFERENCE = "res:/animations/move.cmf";
constexpr const char* LIFT_REFERENCE = "res:/animations/lift.cmf";
constexpr const char* SLOW_REFERENCE = "res:/animations/slow.cmf";
constexpr canedit::Vec2 PASTE_ORIGIN = { 400.f, 300.f };
constexpr float WIDE_POSITION = 4.f;
constexpr float DRAGGED_POSITION = 2.5f;
constexpr float SMOOTHING_TIME = 3.f;
constexpr float MIN_POSITION = -2.f;
constexpr uint32_t GRID_CELLS = 8;

/** A document whose root graph outputs a Blend1D node. */
struct Blend1DFixture : public EditorFixture
{
	cmf::AnimationNodeId blend;

	Blend1DFixture()
	{
		blend = Root().AddNode( cmf::AnimationNodeType::Blend1D );
		document.SetNodePosition( Root(), blend, {} );
		EXPECT_TRUE( Root().Connect( { blend, 0 }, { Output(), 0 } ) );
		document.MarkUnmodified();
	}

	[[nodiscard]] const cmf::AnimationBlend1DSettings& Settings()
	{
		return *Root().GetSettings<cmf::AnimationBlend1DSettings>( blend );
	}

	/** Settings that differ from the defaults in every field. */
	static cmf::AnimationBlend1DSettings AllSettings()
	{
		cmf::AnimationBlend1DSettings settings;
		settings.entries = { { MOVE_REFERENCE, networktest::MOVE_ANIMATION, -1.f }, { LIFT_REFERENCE, "", WIDE_POSITION } };
		settings.inputName = "speed";
		settings.minX = MIN_POSITION;
		settings.maxX = WIDE_POSITION;
		settings.synchronized = true;
		settings.extrapolateSpeed = true;
		settings.smoothing = cmf::AnimationBlendSmoothing::EaseInOut;
		settings.smoothingTime = SMOOTHING_TIME;
		return settings;
	}

	static bool SameSettings( const cmf::AnimationBlend1DSettings& a, const cmf::AnimationBlend1DSettings& b )
	{
		return a.entries == b.entries && a.inputName == b.inputName && a.minX == b.minX && a.maxX == b.maxX && a.synchronized == b.synchronized && a.extrapolateSpeed == b.extrapolateSpeed && a.smoothing == b.smoothing && a.smoothingTime == b.smoothingTime;
	}

	[[nodiscard]] std::vector<float> Positions()
	{
		std::vector<float> positions;
		for( const auto& entry : Settings().entries )
		{
			positions.push_back( entry.x );
		}
		return positions;
	}
};

}

TEST_F( Blend1DFixture, Blend1DNodesOpenTheirOwnView )
{
	EXPECT_TRUE( session.CanEnter( blend ) );
	EXPECT_FALSE( session.CanEnter( Output() ) );
	ASSERT_TRUE( session.EnterSubgraph( blend ) );
	EXPECT_EQ( session.GetBlendSpace(), blend );
	EXPECT_FALSE( session.GetStateMachine().IsSet() );
	// The view shows the node in the graph that contains it, and nothing inside it can be entered
	EXPECT_EQ( &session.GetGraph(), &Root() );
	EXPECT_FALSE( session.CanEnter( blend ) );

	// The view survives a round trip through locations, like after an undo
	EXPECT_EQ( document.FindPath( document.LocatePath( session.GetGraphPath() ) ), session.GetGraphPath() );

	ASSERT_TRUE( session.LeaveSubgraph() );
	EXPECT_FALSE( session.GetBlendSpace().IsSet() );
	EXPECT_TRUE( session.IsSelected( blend ) );
}

TEST_F( Blend1DFixture, NodesCannotBeAddedOrPastedInTheView )
{
	session.Select( blend );
	const auto copied = session.CopySelection();
	ASSERT_FALSE( copied.empty() );
	ASSERT_TRUE( session.EnterSubgraph( blend ) );
	EXPECT_FALSE( session.AddNode( cmf::AnimationNodeType::RestPose, {} ).IsSet() );
	EXPECT_FALSE( session.Paste( copied, PASTE_ORIGIN ).error.empty() );
	EXPECT_TRUE( session.CopySelection().empty() );
	EXPECT_EQ( Root().GetNodes().size(), 2u );
}

TEST_F( Blend1DFixture, AddedAnimationsAreSpacedAfterTheExistingOnes )
{
	ASSERT_TRUE( session.EnterSubgraph( blend ) );
	// Animations added to a node without animations start at its minimum, and the range is set around them
	session.AddBlendSpaceEntries( { MOVE_REFERENCE, LIFT_REFERENCE } );
	EXPECT_EQ( Positions(), ( std::vector<float>{ 0.f, 1.f } ) );
	EXPECT_EQ( Settings().minX, -1.f );
	EXPECT_EQ( Settings().maxX, 2.f );
	EXPECT_EQ( Settings().entries[1].assetPath, LIFT_REFERENCE );
	EXPECT_EQ( session.GetSelectedBlendSpaceEntry(), 1u );

	// Later animations follow the spacing of the existing ones, and the range is left to the user
	ASSERT_TRUE( session.SetBlendSpaceEntryPosition( 1, WIDE_POSITION ) );
	session.AddBlendSpaceEntries( { SLOW_REFERENCE } );
	EXPECT_EQ( Positions(), ( std::vector<float>{ 0.f, WIDE_POSITION, WIDE_POSITION * 2.f } ) );
	EXPECT_EQ( Settings().maxX, 2.f );

	// Each operation is one undo step
	ASSERT_TRUE( session.Undo() );
	EXPECT_EQ( Positions(), ( std::vector<float>{ 0.f, WIDE_POSITION } ) );
	ASSERT_TRUE( session.Undo() );
	EXPECT_EQ( Positions(), ( std::vector<float>{ 0.f, 1.f } ) );
	// Undo keeps the Blend1D view open
	EXPECT_EQ( session.GetBlendSpace(), blend );
	ASSERT_TRUE( session.Undo() );
	EXPECT_TRUE( Settings().entries.empty() );
}

TEST_F( Blend1DFixture, DraggingIsASingleUndoStep )
{
	ASSERT_TRUE( session.EnterSubgraph( blend ) );
	session.AddBlendSpaceEntries( { MOVE_REFERENCE, LIFT_REFERENCE } );
	session.BeginEdit();
	ASSERT_TRUE( session.SetBlendSpaceEntryPosition( 1, WIDE_POSITION ) );
	ASSERT_TRUE( session.SetBlendSpaceEntryPosition( 1, DRAGGED_POSITION ) );
	session.EndEdit();
	EXPECT_EQ( Positions(), ( std::vector<float>{ 0.f, DRAGGED_POSITION } ) );
	ASSERT_TRUE( session.Undo() );
	EXPECT_EQ( Positions(), ( std::vector<float>{ 0.f, 1.f } ) );
	EXPECT_FALSE( session.SetBlendSpaceEntryPosition( 2, 0.f ) );
}

TEST_F( Blend1DFixture, DeletingRemovesTheSelectedAnimation )
{
	ASSERT_TRUE( session.EnterSubgraph( blend ) );
	session.AddBlendSpaceEntries( { MOVE_REFERENCE, LIFT_REFERENCE, SLOW_REFERENCE } );
	session.SelectBlendSpaceEntry( 2 );
	ASSERT_TRUE( session.RemoveBlendSpaceEntry( 0 ) );
	// The selection follows the animation that shifted down
	EXPECT_EQ( session.GetSelectedBlendSpaceEntry(), 1u );
	session.DeleteSelection();
	ASSERT_EQ( Settings().entries.size(), 1u );
	EXPECT_EQ( Settings().entries[0].assetPath, LIFT_REFERENCE );
	EXPECT_FALSE( session.GetSelectedBlendSpaceEntry().has_value() );
	// The node itself stays
	EXPECT_TRUE( Root().IsValid( blend ) );
	session.SelectBlendSpaceEntry( 1 );
	EXPECT_FALSE( session.GetSelectedBlendSpaceEntry().has_value() );
}

TEST_F( Blend1DFixture, SettingsSurviveSaving )
{
	const auto settings = AllSettings();
	ASSERT_TRUE( Root().SetBlend1D( blend, settings ) );
	canedit::Document loaded( loader, resolver );
	std::string error;
	std::vector<std::string> warnings;
	ASSERT_TRUE( loaded.Deserialize( document.Serialize(), error, &warnings ) ) << error;
	EXPECT_TRUE( warnings.empty() );
	const auto& root = loaded.GetNetwork().GetRootGraph();
	const auto nodes = root.GetNodes();
	const auto loadedBlend = std::find_if( nodes.begin(), nodes.end(), [&root]( cmf::AnimationNodeId node ) { return root.GetNode( node )->type == cmf::AnimationNodeType::Blend1D; } );
	ASSERT_NE( loadedBlend, nodes.end() );
	EXPECT_TRUE( SameSettings( *root.GetSettings<cmf::AnimationBlend1DSettings>( *loadedBlend ), settings ) );
	EXPECT_EQ( root.GetInputName( { *loadedBlend, 0 } ), settings.inputName );
}

TEST_F( Blend1DFixture, OnlyTheXGridIsStored )
{
	document.SetBlendGrid( Root(), blend, { GRID_CELLS, GRID_CELLS } );
	const auto text = document.Serialize();
	EXPECT_NE( text.find( "gridX" ), std::string::npos );
	EXPECT_EQ( text.find( "gridY" ), std::string::npos );
	canedit::Document loaded( loader, resolver );
	std::string error;
	ASSERT_TRUE( loaded.Deserialize( text, error ) ) << error;
	const auto& root = loaded.GetNetwork().GetRootGraph();
	const auto nodes = root.GetNodes();
	const auto loadedBlend = std::find_if( nodes.begin(), nodes.end(), [&root]( cmf::AnimationNodeId node ) { return root.GetNode( node )->type == cmf::AnimationNodeType::Blend1D; } );
	ASSERT_NE( loadedBlend, nodes.end() );
	const canedit::BlendGrid expected = { GRID_CELLS, 0 };
	EXPECT_EQ( loaded.GetBlendGrid( root, *loadedBlend ), expected );
}

TEST_F( Blend1DFixture, SettingsSurviveCopying )
{
	const auto settings = AllSettings();
	ASSERT_TRUE( Root().SetBlend1D( blend, settings ) );
	session.Select( blend );
	const auto pasted = session.Paste( session.CopySelection(), PASTE_ORIGIN );
	ASSERT_TRUE( pasted.error.empty() ) << pasted.error;
	ASSERT_EQ( pasted.nodes.size(), 1u );
	EXPECT_TRUE( SameSettings( *Root().GetSettings<cmf::AnimationBlend1DSettings>( pasted.nodes[0] ), settings ) );
}

TEST_F( Blend1DFixture, UnknownSmoothingModesAreReported )
{
	auto text = document.Serialize();
	const std::string mode = "\"Linear\"";
	const auto position = text.find( mode, text.find( "\"smoothing\"" ) );
	ASSERT_NE( position, std::string::npos );
	text.replace( position, mode.size(), "\"Bouncy\"" );
	canedit::Document loaded( loader, resolver );
	std::string error;
	std::vector<std::string> warnings;
	ASSERT_TRUE( loaded.Deserialize( text, error, &warnings ) ) << error;
	EXPECT_NE( std::find( warnings.begin(), warnings.end(), "Unknown smoothing mode 'Bouncy'" ), warnings.end() );
}

}
