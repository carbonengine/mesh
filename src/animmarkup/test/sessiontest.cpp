// Copyright © 2026 CCP ehf.

#include "session.h"
#include "testutils.h"

#include <cmath>
#include <limits>

namespace animmarkuptest
{
namespace
{

using animmarkup::EditorSession;
using animmarkup::ItemKind;
using animmarkup::ItemRef;
using animmarkup::ScopedEdit;

constexpr float HALF_SECOND = 0.5f;
constexpr float ONE_SECOND = 1.f;
constexpr float TWO_SECONDS = 2.f;
constexpr float THREE_SECONDS = 3.f;
constexpr float SMALL_STEP = 0.1f;
constexpr float DRAG_DISTANCE = 0.3f;

/** A session editing the Move animation, with one track holding a marker at 0.5 s and a range from 1 s to 2 s. */
struct SessionFixture : public ::testing::Test
{
	EditorSession session;
	ItemRef marker;
	ItemRef range;

	SessionFixture()
	{
		session.New();
		session.SetCmfPath( CHARACTER_REFERENCE );
		session.AddAnimation( networktest::MOVE_ANIMATION );
		const auto track = session.AddTrack();
		marker = session.AddMarker( track, HALF_SECOND );
		range = session.AddRange( track, TWO_SECONDS, ONE_SECOND );
	}
};

TEST( Session, NewDocumentsAreEmptyAndUnmodified )
{
	EditorSession session;
	session.New();
	EXPECT_TRUE( session.GetData().animations.empty() );
	EXPECT_EQ( session.GetAnimation(), nullptr );
	EXPECT_TRUE( session.GetTracks().empty() );
	EXPECT_FALSE( session.IsModified() );
	EXPECT_TRUE( session.GetFilePath().empty() );
	EXPECT_FALSE( session.CanUndo() );
}

TEST_F( SessionFixture, ItemsAreAddedToTracksAndSelected )
{
	const auto& track = session.GetTracks().at( 0 );
	EXPECT_EQ( track.name, EditorSession::NEW_TRACK_NAME );
	ASSERT_EQ( track.markers.size(), 1u );
	EXPECT_EQ( track.markers[0].time, HALF_SECOND );
	EXPECT_EQ( track.markers[0].name, EditorSession::NEW_MARKER_NAME );
	ASSERT_EQ( track.ranges.size(), 1u );
	EXPECT_EQ( track.ranges[0].beginTime, ONE_SECOND ) << "range times are ordered";
	EXPECT_EQ( track.ranges[0].endTime, TWO_SECONDS );
	EXPECT_EQ( session.GetSelection().items, std::vector<ItemRef>{ range } );
	EXPECT_EQ( session.GetSelection().track, 0u );
	EXPECT_TRUE( session.IsModified() );
}

TEST_F( SessionFixture, NewMarkersTakeTheNameOfTheSelectedMarker )
{
	auto edited = *session.GetMarker( marker );
	edited.name = "Footstep";
	session.SetMarker( marker, edited );
	session.Select( marker, false );
	const auto added = session.AddMarker( 0, TWO_SECONDS );
	EXPECT_EQ( session.GetMarker( added )->name, "Footstep" );
}

TEST_F( SessionFixture, EditsAreUndoneAndRedone )
{
	const auto before = session.GetData();
	session.DeleteSelection();
	EXPECT_TRUE( session.GetTracks()[0].ranges.empty() );
	ASSERT_TRUE( session.Undo() );
	EXPECT_EQ( session.GetData(), before );
	EXPECT_EQ( session.GetSelection().items, std::vector<ItemRef>{ range } ) << "undo restores the selection";
	ASSERT_TRUE( session.Redo() );
	EXPECT_TRUE( session.GetTracks()[0].ranges.empty() );
	EXPECT_FALSE( session.Redo() );
}

TEST_F( SessionFixture, SelectionChangesAreNotUndoSteps )
{
	session.Select( marker, false );
	session.SelectAll();
	ASSERT_TRUE( session.Undo() );
	EXPECT_EQ( session.GetTracks()[0].ranges.size(), 0u ) << "the last edit added the range";
}

TEST_F( SessionFixture, DragsAreOneUndoStep )
{
	session.Select( marker, false );
	session.Select( range, true );
	{
		const ScopedEdit edit( session );
		session.MoveSelection( SMALL_STEP );
		session.MoveSelection( DRAG_DISTANCE );
	}
	EXPECT_FLOAT_EQ( session.GetMarker( marker )->time, HALF_SECOND + DRAG_DISTANCE ) << "moves are relative to the start of the drag";
	EXPECT_FLOAT_EQ( session.GetRange( range )->beginTime, ONE_SECOND + DRAG_DISTANCE );
	EXPECT_FLOAT_EQ( session.GetRange( range )->endTime, TWO_SECONDS + DRAG_DISTANCE );
	ASSERT_TRUE( session.Undo() );
	EXPECT_EQ( session.GetMarker( marker )->time, HALF_SECOND );
}

TEST_F( SessionFixture, ItemsDontMoveBeforeTheStart )
{
	session.Select( marker, false );
	session.Select( range, true );
	session.MoveSelection( -TWO_SECONDS );
	EXPECT_EQ( session.GetMarker( marker )->time, 0.f );
	EXPECT_FLOAT_EQ( session.GetRange( range )->beginTime, ONE_SECOND - HALF_SECOND ) << "the items keep their distance";
}

TEST_F( SessionFixture, RangeEndsPushEachOther )
{
	session.SetRangeTime( range, false, THREE_SECONDS );
	EXPECT_EQ( session.GetRange( range )->beginTime, THREE_SECONDS );
	EXPECT_EQ( session.GetRange( range )->endTime, THREE_SECONDS );
	session.SetRangeTime( range, true, HALF_SECOND );
	EXPECT_EQ( session.GetRange( range )->beginTime, HALF_SECOND );
	EXPECT_EQ( session.GetRange( range )->endTime, HALF_SECOND );
}

TEST_F( SessionFixture, InvalidValuesAreCleaned )
{
	auto edited = *session.GetMarker( marker );
	edited.time = -1.f;
	edited.numericArgument = std::numeric_limits<float>::quiet_NaN();
	session.SetMarker( marker, edited );
	EXPECT_EQ( session.GetMarker( marker )->time, 0.f );
	EXPECT_EQ( session.GetMarker( marker )->numericArgument, 0.f );

	auto editedRange = *session.GetRange( range );
	editedRange.endTime = 0.f;
	session.SetRange( range, editedRange );
	EXPECT_EQ( session.GetRange( range )->endTime, ONE_SECOND ) << "ranges don't end before they begin";
}

TEST_F( SessionFixture, BlendSettingsAreEditedAndUndone )
{
	session.SetBlendIn( { HALF_SECOND, cmf::cam::BlendCurve::EaseInOut } );
	session.SetBlendOut( { ONE_SECOND, cmf::cam::BlendCurve::Linear } );
	EXPECT_EQ( session.GetAnimation()->blendIn, ( animmarkup::BlendSettings{ HALF_SECOND, cmf::cam::BlendCurve::EaseInOut } ) );
	EXPECT_EQ( session.GetAnimation()->blendOut, ( animmarkup::BlendSettings{ ONE_SECOND, cmf::cam::BlendCurve::Linear } ) );
	ASSERT_TRUE( session.Undo() );
	EXPECT_EQ( session.GetAnimation()->blendOut, animmarkup::BlendSettings{} );
	EXPECT_EQ( session.GetAnimation()->blendIn.time, HALF_SECOND );
	// Setting the same values is not an edit
	const auto revision = session.GetRevision();
	session.SetBlendIn( { HALF_SECOND, cmf::cam::BlendCurve::EaseInOut } );
	EXPECT_EQ( session.GetRevision(), revision );
	// Other animations keep their blend settings
	session.AddAnimation( networktest::LIFT_ANIMATION );
	EXPECT_EQ( session.GetAnimation()->blendIn, animmarkup::BlendSettings{} );
}

TEST_F( SessionFixture, InvalidBlendTimesAreCleaned )
{
	session.SetBlendIn( { -1.f, cmf::cam::BlendCurve::Linear } );
	EXPECT_EQ( session.GetAnimation()->blendIn.time, 0.f );
	session.SetBlendOut( { std::numeric_limits<float>::infinity(), cmf::cam::BlendCurve::EaseInOut } );
	EXPECT_EQ( session.GetAnimation()->blendOut.time, 0.f );
	EXPECT_EQ( session.GetAnimation()->blendOut.curve, cmf::cam::BlendCurve::EaseInOut );
}

TEST( Session, BlendSettingsNeedAnAnimation )
{
	EditorSession session;
	session.New();
	session.SetBlendIn( { HALF_SECOND, cmf::cam::BlendCurve::Linear } );
	EXPECT_FALSE( session.IsModified() );
	EXPECT_FALSE( session.CanUndo() );
}

TEST_F( SessionFixture, TracksAreAddedMovedAndRemoved )
{
	session.SelectTrack( 0 );
	const auto second = session.AddTrack();
	EXPECT_EQ( second, 1u );
	EXPECT_EQ( session.GetTracks()[1].name, "Track 2" );
	session.RenameTrack( 1, "Sounds" );
	session.Select( marker, false );
	session.MoveTrack( 0, 1 );
	EXPECT_EQ( session.GetTracks()[0].name, "Sounds" );
	EXPECT_EQ( session.GetSelection().items, ( std::vector<ItemRef>{ { 1, ItemKind::Marker, 0 } } ) ) << "the selection follows the track";
	EXPECT_EQ( session.GetSelection().track, 1u );
	session.RemoveTrack( 1 );
	ASSERT_EQ( session.GetTracks().size(), 1u );
	EXPECT_TRUE( session.GetSelection().items.empty() );
	EXPECT_EQ( session.GetSelection().track, 0u );
}

TEST_F( SessionFixture, NewTracksGoAfterTheSelectedTrack )
{
	session.RenameTrack( 0, "First" );
	session.AddTrack();
	session.RenameTrack( 1, "Last" );
	session.SelectTrack( 0 );
	EXPECT_EQ( session.AddTrack(), 1u );
	EXPECT_EQ( session.GetTracks()[2].name, "Last" );
}

TEST_F( SessionFixture, ItemsAreCopiedAndPasted )
{
	session.AddTrack();
	session.Select( marker, false );
	session.Select( range, true );
	const auto text = session.CopySelection();
	ASSERT_FALSE( text.empty() );
	session.SelectTrack( 1 );
	std::string error;
	ASSERT_TRUE( session.Paste( text, TWO_SECONDS, error ) ) << error;
	const auto& pasted = session.GetTracks()[1];
	ASSERT_EQ( pasted.markers.size(), 1u );
	ASSERT_EQ( pasted.ranges.size(), 1u );
	EXPECT_EQ( pasted.markers[0].time, TWO_SECONDS ) << "the earliest item goes to the paste time";
	EXPECT_FLOAT_EQ( pasted.ranges[0].beginTime, TWO_SECONDS + HALF_SECOND );
	EXPECT_EQ( session.GetSelection().items.size(), 2u );
	EXPECT_EQ( session.GetSelection().items.front().track, 1u );

	// One undo step
	ASSERT_TRUE( session.Undo() );
	EXPECT_TRUE( session.GetTracks()[1].markers.empty() );
}

TEST_F( SessionFixture, PastingTextThatIsNotMarkersFails )
{
	std::string error;
	EXPECT_FALSE( session.Paste( "hello", 0.f, error ) );
	EXPECT_FALSE( error.empty() );
	EXPECT_FALSE( session.Paste( R"({ "format": "something else", "items": [ {} ] })", 0.f, error ) );
}

TEST( Session, PastingIntoAnAnimationWithoutTracksAddsATrack )
{
	EditorSession source;
	source.New();
	source.AddAnimation( networktest::MOVE_ANIMATION );
	source.AddMarker( source.AddTrack(), 1.f );
	const auto text = source.CopySelection();

	EditorSession session;
	session.New();
	std::string error;
	EXPECT_FALSE( session.Paste( text, 0.f, error ) ) << "there is no animation to paste into";
	EXPECT_FALSE( session.CanUndo() );
	session.AddAnimation( networktest::LIFT_ANIMATION );
	ASSERT_TRUE( session.Paste( text, 0.f, error ) ) << error;
	ASSERT_EQ( session.GetTracks().size(), 1u );
	EXPECT_EQ( session.GetTracks()[0].markers.size(), 1u );
}

TEST( Session, TrackEditsNeedAnAnimation )
{
	EditorSession session;
	session.New();
	session.AddTrack();
	EXPECT_EQ( session.AddMarker( 0, 1.f ), ItemRef{} );
	EXPECT_TRUE( session.GetTracks().empty() );
	EXPECT_FALSE( session.CanUndo() );
}

TEST_F( SessionFixture, AnimationsAreAddedSortedAndBecomeCurrent )
{
	EXPECT_FALSE( session.AddAnimation( networktest::MOVE_ANIMATION ) ) << "the animation has markers already";
	EXPECT_FALSE( session.AddAnimation( "" ) );
	ASSERT_TRUE( session.AddAnimation( networktest::LIFT_ANIMATION ) );
	EXPECT_EQ( session.GetAnimationName(), networktest::LIFT_ANIMATION );
	EXPECT_TRUE( session.GetTracks().empty() );
	EXPECT_TRUE( session.GetSelection().items.empty() );
	const auto& animations = session.GetData().animations;
	ASSERT_EQ( animations.size(), 2u );
	EXPECT_EQ( animations[0].animationName, networktest::LIFT_ANIMATION );
	EXPECT_EQ( animations[1].animationName, networktest::MOVE_ANIMATION );

	// Undo returns to the animation that was edited
	ASSERT_TRUE( session.Undo() );
	EXPECT_EQ( session.GetAnimationName(), networktest::MOVE_ANIMATION );
	EXPECT_EQ( session.GetData().animations.size(), 1u );
}

TEST_F( SessionFixture, SwitchingAnimationsIsNotAnEdit )
{
	session.AddAnimation( networktest::LIFT_ANIMATION );
	session.AddMarker( session.AddTrack(), ONE_SECOND );
	session.SelectAnimation( networktest::MOVE_ANIMATION );
	EXPECT_EQ( session.GetAnimationName(), networktest::MOVE_ANIMATION );
	EXPECT_TRUE( session.GetSelection().items.empty() );
	EXPECT_EQ( session.GetSelection().track, 0u );
	ASSERT_EQ( session.GetTracks().size(), 1u );
	EXPECT_EQ( session.GetTracks()[0].ranges.size(), 1u );
	session.SelectAnimation( "Unknown" );
	EXPECT_EQ( session.GetAnimationName(), networktest::MOVE_ANIMATION );

	// The last edit added the marker to Lift
	ASSERT_TRUE( session.Undo() );
	EXPECT_EQ( session.GetAnimationName(), networktest::LIFT_ANIMATION );
	EXPECT_TRUE( session.GetTracks()[0].markers.empty() );
}

TEST_F( SessionFixture, RemovingTheCurrentAnimationSelectsTheNextOne )
{
	session.AddAnimation( networktest::LIFT_ANIMATION );
	session.AddAnimation( networktest::SLOW_ANIMATION );
	session.SelectAnimation( networktest::MOVE_ANIMATION );
	session.RemoveAnimation( networktest::MOVE_ANIMATION );
	EXPECT_EQ( session.GetAnimationName(), networktest::SLOW_ANIMATION );
	session.RemoveAnimation( networktest::SLOW_ANIMATION );
	EXPECT_EQ( session.GetAnimationName(), networktest::LIFT_ANIMATION );
	session.RemoveAnimation( networktest::LIFT_ANIMATION );
	EXPECT_TRUE( session.GetAnimationName().empty() );
	EXPECT_EQ( session.GetAnimation(), nullptr );
	ASSERT_TRUE( session.Undo() );
	EXPECT_EQ( session.GetAnimationName(), networktest::LIFT_ANIMATION );
}

TEST_F( SessionFixture, RenamedAnimationsKeepTheirMarkers )
{
	session.AddAnimation( networktest::LIFT_ANIMATION );
	EXPECT_FALSE( session.RenameAnimation( networktest::MOVE_ANIMATION, networktest::LIFT_ANIMATION ) ) << "Lift has markers already";
	EXPECT_FALSE( session.RenameAnimation( networktest::MOVE_ANIMATION, "" ) );
	session.SelectAnimation( networktest::MOVE_ANIMATION );
	ASSERT_TRUE( session.RenameAnimation( networktest::MOVE_ANIMATION, networktest::SLOW_ANIMATION ) );
	EXPECT_EQ( session.GetAnimationName(), networktest::SLOW_ANIMATION );
	ASSERT_EQ( session.GetTracks().size(), 1u );
	EXPECT_EQ( session.GetTracks()[0].markers.size(), 1u );
	const auto& animations = session.GetData().animations;
	ASSERT_EQ( animations.size(), 2u );
	EXPECT_EQ( animations[0].animationName, networktest::LIFT_ANIMATION );
	EXPECT_EQ( animations[1].animationName, networktest::SLOW_ANIMATION );
}

TEST_F( SessionFixture, ItemsArePastedIntoOtherAnimations )
{
	session.Select( marker, false );
	const auto text = session.CopySelection();
	session.AddAnimation( networktest::LIFT_ANIMATION );
	session.AddTrack();
	std::string error;
	ASSERT_TRUE( session.Paste( text, ONE_SECOND, error ) ) << error;
	ASSERT_EQ( session.GetTracks()[0].markers.size(), 1u );
	EXPECT_EQ( session.GetTracks()[0].markers[0].time, ONE_SECOND );
}

TEST_F( SessionFixture, PreviewMeshesSkipEmptyAndRepeatedReferences )
{
	session.SetPreviewMeshes( { "", "body.cmf", "head.cmf", "body.cmf" } );
	EXPECT_EQ( session.GetData().previewMeshes, ( std::vector<std::string>{ "body.cmf", "head.cmf" } ) );
	session.AddPreviewMesh( "head.cmf" );
	EXPECT_EQ( session.GetData().previewMeshes.size(), 2u );
}

TEST_F( SessionFixture, DocumentsAreSavedAndOpened )
{
	const TemporaryDirectory directory;
	const auto path = directory.GetPath() / "walk.cam";
	session.SetPreviewMeshes( { "res:/body.cmf" } );
	std::string error;
	ASSERT_TRUE( session.Save( path, error ) ) << error;
	EXPECT_FALSE( session.IsModified() );
	EXPECT_EQ( session.GetFilePath(), path );

	// Undoing past the save modifies the document, redoing returns to the saved state
	ASSERT_TRUE( session.Undo() );
	EXPECT_TRUE( session.IsModified() );
	ASSERT_TRUE( session.Redo() );
	EXPECT_FALSE( session.IsModified() );

	EditorSession opened;
	ASSERT_TRUE( opened.Load( path, error ) ) << error;
	EXPECT_EQ( opened.GetData(), session.GetData() );
	EXPECT_EQ( opened.GetAnimationName(), networktest::MOVE_ANIMATION ) << "the first animation becomes current";
	EXPECT_FALSE( opened.IsModified() );
	EXPECT_FALSE( opened.CanUndo() );
	EXPECT_EQ( opened.GetSelection().track, 0u );
}

TEST_F( SessionFixture, IncompleteDocumentsAreNotSaved )
{
	const TemporaryDirectory directory;
	session.SetCmfPath( "" );
	std::string error;
	EXPECT_FALSE( session.Save( directory.GetPath() / "walk.cam", error ) );
	EXPECT_TRUE( session.GetFilePath().empty() );
	EXPECT_TRUE( session.IsModified() );
}

TEST_F( SessionFixture, FailedOpensKeepTheDocument )
{
	const auto before = session.GetData();
	std::string error;
	EXPECT_FALSE( session.Load( "missing.cam", error ) );
	EXPECT_EQ( session.GetData(), before );
	EXPECT_TRUE( session.CanUndo() );
}

/** The session of SessionFixture with a second track, and a curve in each track: Ramp in the first, with keys at 0.5 s
* and 1 s, and Other in the second, without keys. */
struct CurveFixture : public SessionFixture
{
	/** Indices of the curves in their tracks. */
	static constexpr uint32_t RAMP = 0;
	static constexpr uint32_t OTHER = 0;

	CurveFixture()
	{
		session.AddTrack();
		EXPECT_EQ( session.AddCurve( 0 ), RAMP );
		session.RenameCurve( 0, RAMP, "Ramp" );
		session.AddKey( 0, RAMP, ONE_SECOND, TWO_SECONDS );
		session.AddKey( 0, RAMP, HALF_SECOND, ONE_SECOND );
		EXPECT_EQ( session.AddCurve( 1 ), OTHER );
		session.RenameCurve( 1, OTHER, "Other" );
	}

	[[nodiscard]] const animmarkup::Curve& Ramp() const
	{
		return *session.GetCurve( 0, RAMP );
	}

	[[nodiscard]] static ItemRef Key( uint32_t track, uint32_t curve, uint32_t index )
	{
		return { track, ItemKind::Key, index, curve };
	}
};

TEST_F( SessionFixture, CurvesAreAddedRenamedAndRemoved )
{
	const auto second = session.AddTrack();
	const auto first = session.AddCurve( 0 );
	EXPECT_EQ( session.GetCurve( 0, first )->name, EditorSession::NEW_CURVE_NAME );
	EXPECT_EQ( session.GetSelection().track, 0u );
	EXPECT_EQ( session.GetSelection().curve, first );
	const auto added = session.AddCurve( second );
	EXPECT_EQ( session.GetCurve( second, added )->name, std::string( EditorSession::NEW_CURVE_NAME ) + " 2" ) << "names are unique in the animation";
	EXPECT_FALSE( session.RenameCurve( second, added, EditorSession::NEW_CURVE_NAME ) );
	EXPECT_FALSE( session.RenameCurve( second, added, "" ) );
	EXPECT_TRUE( session.RenameCurve( second, added, "Lean" ) );
	EXPECT_EQ( session.GetCurve( second, added )->name, "Lean" );
	session.SetCurveInterpolation( second, added, cmf::Interpolation::Step );
	EXPECT_EQ( session.GetCurve( second, added )->interpolation, cmf::Interpolation::Step );
	session.RemoveCurve( 0, first );
	EXPECT_TRUE( session.GetTracks()[0].curves.empty() );
	EXPECT_FALSE( session.GetSelection().curve.has_value() );
	ASSERT_TRUE( session.Undo() );
	EXPECT_EQ( session.GetTracks()[0].curves.size(), 1u );
}

TEST_F( CurveFixture, KeysAreSortedByTimeAndSelected )
{
	ASSERT_EQ( Ramp().keys.size(), 2u );
	EXPECT_EQ( Ramp().keys[0], ( animmarkup::CurveKey{ HALF_SECOND, ONE_SECOND } ) );
	EXPECT_EQ( Ramp().keys[1], ( animmarkup::CurveKey{ ONE_SECOND, TWO_SECONDS } ) );
	const auto early = session.AddKey( 0, RAMP, SMALL_STEP, 0.f );
	EXPECT_EQ( early, Key( 0, RAMP, 0 ) );
	EXPECT_EQ( session.GetSelection().items, std::vector<ItemRef>{ early } ) << "the selection follows the sorted key";
	EXPECT_EQ( session.GetSelection().curve, RAMP );
	session.DeleteSelection();
	const auto replaced = session.AddKey( 0, RAMP, ONE_SECOND, THREE_SECONDS );
	EXPECT_EQ( replaced, Key( 0, RAMP, 1 ) );
	EXPECT_EQ( Ramp().keys.size(), 2u ) << "a key at the same time replaces the value";
	EXPECT_EQ( Ramp().keys[1].value, THREE_SECONDS );
	EXPECT_EQ( session.GetItemTime( replaced ), ONE_SECOND );
}

TEST_F( CurveFixture, DraggedKeysAreSortedWhenTheDragEnds )
{
	session.Select( Key( 0, RAMP, 0 ), false );
	{
		const ScopedEdit edit( session );
		session.MoveSelection( ONE_SECOND, HALF_SECOND );
		// Keys keep their indices during the drag
		EXPECT_FLOAT_EQ( session.GetKey( Key( 0, RAMP, 0 ) )->time, HALF_SECOND + ONE_SECOND );
		EXPECT_FLOAT_EQ( session.GetKey( Key( 0, RAMP, 0 ) )->value, ONE_SECOND + HALF_SECOND );
	}
	EXPECT_EQ( Ramp().keys[0].time, ONE_SECOND );
	EXPECT_FLOAT_EQ( Ramp().keys[1].time, HALF_SECOND + ONE_SECOND );
	EXPECT_EQ( session.GetSelection().items, std::vector<ItemRef>{ Key( 0, RAMP, 1 ) } );
	ASSERT_TRUE( session.Undo() );
	EXPECT_EQ( Ramp().keys[0].time, HALF_SECOND );
}

TEST_F( CurveFixture, KeysMovedOntoOtherKeysReplaceThem )
{
	session.Select( Key( 0, RAMP, 0 ), false );
	session.MoveSelection( HALF_SECOND );
	ASSERT_EQ( Ramp().keys.size(), 1u );
	EXPECT_EQ( Ramp().keys[0], ( animmarkup::CurveKey{ ONE_SECOND, ONE_SECOND } ) ) << "the moved key is kept";
	EXPECT_EQ( session.GetSelection().items, std::vector<ItemRef>{ Key( 0, RAMP, 0 ) } );
}

TEST_F( CurveFixture, KeysAreEditedSelectedAndDeleted )
{
	session.SetKey( Key( 0, RAMP, 1 ), { -1.f, std::nanf( "" ) } );
	EXPECT_EQ( Ramp().keys[0], ( animmarkup::CurveKey{ 0.f, 0.f } ) ) << "invalid times and values become 0, and the keys are sorted";
	session.SelectAll();
	EXPECT_EQ( session.GetSelection().items.size(), 4u ) << "the marker, the range and the two keys";
	session.SetSelection( { Key( 0, RAMP, 0 ), Key( 0, RAMP, 1 ) } );
	EXPECT_EQ( session.GetSelection().curve, RAMP );
	session.DeleteSelection();
	EXPECT_TRUE( Ramp().keys.empty() );
	EXPECT_EQ( session.GetTracks()[0].markers.size(), 1u );
}

TEST_F( CurveFixture, KeysArePastedIntoTheSelectedCurve )
{
	session.SetSelection( { Key( 0, RAMP, 0 ), Key( 0, RAMP, 1 ) } );
	const auto text = session.CopySelection();
	session.SelectCurve( 1, OTHER );
	std::string error;
	ASSERT_TRUE( session.Paste( text, TWO_SECONDS, error ) ) << error;
	const auto& keys = session.GetCurve( 1, OTHER )->keys;
	ASSERT_EQ( keys.size(), 2u );
	EXPECT_EQ( keys[0], ( animmarkup::CurveKey{ TWO_SECONDS, ONE_SECOND } ) );
	EXPECT_FLOAT_EQ( keys[1].time, TWO_SECONDS + HALF_SECOND );
	EXPECT_EQ( session.GetSelection().items.size(), 2u );
	EXPECT_EQ( session.GetSelection().curve, OTHER );
}

TEST_F( CurveFixture, KeysArePastedIntoTheCurveWithTheirNameWithoutASelectedCurve )
{
	session.SetSelection( { Key( 0, RAMP, 1 ) } );
	const auto text = session.CopySelection();
	session.SelectTrack( 0 );
	std::string error;
	ASSERT_TRUE( session.Paste( text, TWO_SECONDS, error ) ) << error;
	EXPECT_EQ( Ramp().keys.size(), 3u );
	EXPECT_EQ( Ramp().keys[2], ( animmarkup::CurveKey{ TWO_SECONDS, TWO_SECONDS } ) );

	session.SelectTrack( 1 );
	EXPECT_FALSE( session.Paste( text, 0.f, error ) ) << "the second track has no curve Ramp";
	EXPECT_NE( error.find( "curve" ), std::string::npos ) << error;
}
}
}
