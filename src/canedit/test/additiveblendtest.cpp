// Copyright © 2026 CCP ehf.

#include "testutils.h"

#include "blendSpaces.h"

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
constexpr float BASE_TIME = 0.75f;
constexpr float WIDE_POSITION = 4.f;
constexpr uint32_t GRID_CELLS = 8;
constexpr const char* REST_POSE_JSON = R"("basePose": "RestPose")";

/** A document whose root graph outputs an AdditiveBlend1D and has an AdditiveBlend2D node. */
struct AdditiveBlendFixture : public EditorFixture
{
	cmf::AnimationNodeId blend1D;
	cmf::AnimationNodeId blend2D;

	AdditiveBlendFixture()
	{
		blend1D = Root().AddNode( cmf::AnimationNodeType::AdditiveBlend1D );
		blend2D = Root().AddNode( cmf::AnimationNodeType::AdditiveBlend2D );
		document.SetNodePosition( Root(), blend1D, {} );
		document.SetNodePosition( Root(), blend2D, {} );
		EXPECT_TRUE( Root().Connect( { blend1D, 0 }, { Output(), 0 } ) );
		document.MarkUnmodified();
	}

	[[nodiscard]] const cmf::AnimationAdditiveBlend1DSettings& Settings1D()
	{
		return *Root().GetSettings<cmf::AnimationAdditiveBlend1DSettings>( blend1D );
	}

	[[nodiscard]] const cmf::AnimationAdditiveBlend2DSettings& Settings2D()
	{
		return *Root().GetSettings<cmf::AnimationAdditiveBlend2DSettings>( blend2D );
	}

	static cmf::AnimationAdditiveBlend1DEntry MakeEntry1D( const char* reference, float x, cmf::AnimationAdditiveBasePose basePose, float baseTime )
	{
		cmf::AnimationAdditiveBlend1DEntry entry;
		entry.assetPath = reference;
		entry.x = x;
		entry.basePose = basePose;
		entry.baseTime = baseTime;
		return entry;
	}

	/** Settings that differ from the defaults in every field. */
	static cmf::AnimationAdditiveBlend1DSettings AllSettings1D()
	{
		cmf::AnimationAdditiveBlend1DSettings settings;
		settings.entries = { MakeEntry1D( MOVE_REFERENCE, -1.f, cmf::AnimationAdditiveBasePose::RestPose, 0.f ), MakeEntry1D( LIFT_REFERENCE, WIDE_POSITION, cmf::AnimationAdditiveBasePose::AnimationFrame, BASE_TIME ) };
		settings.entries[0].animationName = networktest::MOVE_ANIMATION;
		settings.inputName = "lean";
		settings.minX = -WIDE_POSITION;
		settings.maxX = WIDE_POSITION;
		settings.synchronized = true;
		settings.extrapolateSpeed = true;
		settings.smoothing = cmf::AnimationBlendSmoothing::EaseInOut;
		settings.smoothingTime = BASE_TIME;
		settings.additiveSpace = cmf::AnimationAdditiveSpace::ModelRotation;
		return settings;
	}

	static cmf::AnimationAdditiveBlend2DSettings AllSettings2D()
	{
		cmf::AnimationAdditiveBlend2DSettings settings;
		cmf::AnimationAdditiveBlend2DEntry entry;
		entry.assetPath = SLOW_REFERENCE;
		entry.x = 1.f;
		entry.y = -1.f;
		entry.basePose = cmf::AnimationAdditiveBasePose::RestPose;
		settings.entries = { entry };
		entry.assetPath = MOVE_REFERENCE;
		entry.y = 1.f;
		entry.basePose = cmf::AnimationAdditiveBasePose::AnimationFrame;
		entry.baseTime = BASE_TIME;
		settings.entries.push_back( entry );
		settings.inputNameX = "lean";
		settings.inputNameY = "pitch";
		settings.minX = -WIDE_POSITION;
		settings.maxY = WIDE_POSITION;
		settings.synchronized = true;
		settings.smoothingY = cmf::AnimationBlendSmoothing::EaseInOut;
		settings.smoothingTimeX = BASE_TIME;
		settings.additiveSpace = cmf::AnimationAdditiveSpace::ModelTransform;
		return settings;
	}

	static bool SameSettings( const cmf::AnimationAdditiveBlend1DSettings& a, const cmf::AnimationAdditiveBlend1DSettings& b )
	{
		return a.entries == b.entries && a.inputName == b.inputName && a.minX == b.minX && a.maxX == b.maxX && a.synchronized == b.synchronized && a.extrapolateSpeed == b.extrapolateSpeed && a.smoothing == b.smoothing && a.smoothingTime == b.smoothingTime && a.additiveSpace == b.additiveSpace;
	}

	static bool SameSettings( const cmf::AnimationAdditiveBlend2DSettings& a, const cmf::AnimationAdditiveBlend2DSettings& b )
	{
		return a.entries == b.entries && a.inputNameX == b.inputNameX && a.inputNameY == b.inputNameY && a.minX == b.minX && a.maxX == b.maxX && a.minY == b.minY && a.maxY == b.maxY && a.synchronized == b.synchronized && a.extrapolateSpeed == b.extrapolateSpeed && a.smoothingX == b.smoothingX && a.smoothingY == b.smoothingY && a.smoothingTimeX == b.smoothingTimeX && a.smoothingTimeY == b.smoothingTimeY && a.mode == b.mode && a.additiveSpace == b.additiveSpace;
	}

	/** Checks that the animations of a node are relative to their first frame, like added animations. */
	template <typename Settings>
	static void ExpectFirstFrameBases( const Settings& settings )
	{
		for( const auto& entry : settings.entries )
		{
			EXPECT_EQ( entry.basePose, cmf::AnimationAdditiveBasePose::AnimationFrame );
			EXPECT_EQ( entry.baseTime, 0.f );
		}
	}

	/** Opens the view of a node and leaves it again. */
	void ExpectView( cmf::AnimationNodeId node )
	{
		EXPECT_TRUE( canedit::IsBlendSpace( Root(), node ) );
		ASSERT_TRUE( session.EnterSubgraph( node ) );
		EXPECT_EQ( session.GetBlendSpace(), node );
		EXPECT_TRUE( session.LeaveSubgraph() );
	}

	/** Returns the node of a type in the root graph of a document. */
	static cmf::AnimationNodeId FindNode( const canedit::Document& loaded, cmf::AnimationNodeType type )
	{
		const auto& root = loaded.GetNetwork().GetRootGraph();
		const auto nodes = root.GetNodes();
		const auto found = std::find_if( nodes.begin(), nodes.end(), [&root, type]( cmf::AnimationNodeId node ) { return root.GetNode( node )->type == type; } );
		return found == nodes.end() ? cmf::AnimationNodeId{} : *found;
	}
};

}

TEST_F( AdditiveBlendFixture, AdditiveNodesOpenTheBlendSpaceView )
{
	ExpectView( blend1D );
	ExpectView( blend2D );
	EXPECT_TRUE( canedit::GetBlend1DView( Root(), blend1D ).has_value() );
	EXPECT_FALSE( canedit::GetBlend1DView( Root(), blend2D ).has_value() );
	EXPECT_TRUE( canedit::GetBlend2DView( Root(), blend2D ).has_value() );
	EXPECT_EQ( canedit::GetBlendSpaceDimensions( cmf::AnimationNodeType::AdditiveBlend2D ), 2u );
}

TEST_F( AdditiveBlendFixture, AddedAnimationsAreRelativeToTheirFirstFrame )
{
	ASSERT_TRUE( session.EnterSubgraph( blend1D ) );
	session.AddBlendSpaceEntries( { MOVE_REFERENCE, LIFT_REFERENCE } );
	EXPECT_EQ( session.GetBlendSpaceEntryCount(), 2u );
	EXPECT_EQ( Settings1D().entries.at( 1 ).x, 1.f );
	ExpectFirstFrameBases( Settings1D() );

	ASSERT_TRUE( session.LeaveSubgraph() );
	ASSERT_TRUE( session.EnterSubgraph( blend2D ) );
	session.AddBlendSpaceEntries( { MOVE_REFERENCE, LIFT_REFERENCE, SLOW_REFERENCE } );
	EXPECT_EQ( session.GetBlendSpaceEntryCount(), 3u );
	EXPECT_EQ( Settings2D().entries.at( 1 ).y, 1.f );
	ExpectFirstFrameBases( Settings2D() );
	ASSERT_TRUE( session.RemoveBlendSpaceEntry( 0 ) );
	EXPECT_EQ( session.GetBlendSpaceEntryCount(), 2u );
}

TEST_F( AdditiveBlendFixture, MovingKeepsTheBasePose )
{
	ASSERT_TRUE( Root().SetAdditiveBlend1D( blend1D, AllSettings1D() ) );
	ASSERT_TRUE( session.EnterSubgraph( blend1D ) );
	ASSERT_TRUE( session.SetBlendSpaceEntryPosition( 0, WIDE_POSITION * 2.f ) );
	const auto& moved = Settings1D().entries.at( 0 );
	EXPECT_EQ( moved.x, WIDE_POSITION * 2.f );
	EXPECT_EQ( moved.basePose, cmf::AnimationAdditiveBasePose::RestPose );
	EXPECT_EQ( Settings1D().entries.at( 1 ).baseTime, BASE_TIME );
}

TEST_F( AdditiveBlendFixture, SettingsSurviveSaving )
{
	const auto settings1D = AllSettings1D();
	const auto settings2D = AllSettings2D();
	ASSERT_TRUE( Root().SetAdditiveBlend1D( blend1D, settings1D ) );
	ASSERT_TRUE( Root().SetAdditiveBlend2D( blend2D, settings2D ) );
	document.SetBlendGrid( Root(), blend2D, { GRID_CELLS, GRID_CELLS } );
	const auto text = document.Serialize();
	EXPECT_NE( text.find( REST_POSE_JSON ), std::string::npos );

	canedit::Document loaded( loader, resolver );
	std::string error;
	std::vector<std::string> warnings;
	ASSERT_TRUE( loaded.Deserialize( text, error, &warnings ) ) << error;
	EXPECT_TRUE( warnings.empty() );
	const auto& root = loaded.GetNetwork().GetRootGraph();
	const auto loaded1D = FindNode( loaded, cmf::AnimationNodeType::AdditiveBlend1D );
	const auto loaded2D = FindNode( loaded, cmf::AnimationNodeType::AdditiveBlend2D );
	ASSERT_TRUE( loaded1D.IsSet() && loaded2D.IsSet() );
	EXPECT_TRUE( SameSettings( *root.GetSettings<cmf::AnimationAdditiveBlend1DSettings>( loaded1D ), settings1D ) );
	EXPECT_TRUE( SameSettings( *root.GetSettings<cmf::AnimationAdditiveBlend2DSettings>( loaded2D ), settings2D ) );
	EXPECT_EQ( root.GetInputName( { loaded2D, 1 } ), "pitch" );
	const canedit::BlendGrid expected = { GRID_CELLS, GRID_CELLS };
	EXPECT_EQ( loaded.GetBlendGrid( root, loaded2D ), expected );
}

TEST_F( AdditiveBlendFixture, UnknownBasePosesAreReported )
{
	ASSERT_TRUE( Root().SetAdditiveBlend1D( blend1D, AllSettings1D() ) );
	auto text = document.Serialize();
	const std::string known = REST_POSE_JSON;
	const auto position = text.find( known );
	ASSERT_NE( position, std::string::npos );
	text.replace( position, known.size(), R"("basePose": "Sideways")" );

	canedit::Document loaded( loader, resolver );
	std::string error;
	std::vector<std::string> warnings;
	ASSERT_TRUE( loaded.Deserialize( text, error, &warnings ) ) << error;
	ASSERT_EQ( warnings.size(), 1u );
	EXPECT_NE( warnings[0].find( "Unknown base pose 'Sideways'" ), std::string::npos );
	// The animation keeps the default base pose
	const auto& root = loaded.GetNetwork().GetRootGraph();
	EXPECT_EQ( root.GetSettings<cmf::AnimationAdditiveBlend1DSettings>( FindNode( loaded, cmf::AnimationNodeType::AdditiveBlend1D ) )->entries[0].basePose, cmf::AnimationAdditiveBasePose::AnimationFrame );
}

TEST_F( AdditiveBlendFixture, AdditiveSpacesOfAdditiveBlendNodesSurviveSaving )
{
	const auto additive = Root().AddNode( cmf::AnimationNodeType::AdditiveBlend );
	document.SetNodePosition( Root(), additive, {} );
	const auto text = document.Serialize();
	// Local is the default and isn't written
	EXPECT_EQ( text.find( "additiveSpace" ), std::string::npos );
	ASSERT_TRUE( Root().SetAdditiveBlend( additive, { cmf::AnimationAdditiveSpace::ModelTransform } ) );

	canedit::Document loaded( loader, resolver );
	std::string error;
	std::vector<std::string> warnings;
	ASSERT_TRUE( loaded.Deserialize( document.Serialize(), error, &warnings ) ) << error;
	EXPECT_TRUE( warnings.empty() );
	const auto loadedNode = FindNode( loaded, cmf::AnimationNodeType::AdditiveBlend );
	ASSERT_TRUE( loadedNode.IsSet() );
	EXPECT_EQ( loaded.GetNetwork().GetRootGraph().GetSettings<cmf::AnimationAdditiveBlendSettings>( loadedNode )->additiveSpace, cmf::AnimationAdditiveSpace::ModelTransform );
}

TEST_F( AdditiveBlendFixture, UnknownAdditiveSpacesAreReported )
{
	ASSERT_TRUE( Root().SetAdditiveBlend1D( blend1D, AllSettings1D() ) );
	auto text = document.Serialize();
	const std::string known = R"("additiveSpace": "ModelRotation")";
	const auto position = text.find( known );
	ASSERT_NE( position, std::string::npos );
	text.replace( position, known.size(), R"("additiveSpace": "World")" );

	canedit::Document loaded( loader, resolver );
	std::string error;
	std::vector<std::string> warnings;
	ASSERT_TRUE( loaded.Deserialize( text, error, &warnings ) ) << error;
	ASSERT_EQ( warnings.size(), 1u );
	EXPECT_NE( warnings[0].find( "Unknown additive space 'World'" ), std::string::npos );
	const auto& root = loaded.GetNetwork().GetRootGraph();
	EXPECT_EQ( root.GetSettings<cmf::AnimationAdditiveBlend1DSettings>( FindNode( loaded, cmf::AnimationNodeType::AdditiveBlend1D ) )->additiveSpace, cmf::AnimationAdditiveSpace::Local );
}

TEST_F( AdditiveBlendFixture, SettingsSurviveCopying )
{
	const auto settings = AllSettings2D();
	ASSERT_TRUE( Root().SetAdditiveBlend2D( blend2D, settings ) );
	session.Select( blend2D );
	const auto pasted = session.Paste( session.CopySelection(), PASTE_ORIGIN );
	ASSERT_TRUE( pasted.error.empty() ) << pasted.error;
	ASSERT_EQ( pasted.nodes.size(), 1u );
	EXPECT_TRUE( SameSettings( *Root().GetSettings<cmf::AnimationAdditiveBlend2DSettings>( pasted.nodes[0] ), settings ) );
}

}
