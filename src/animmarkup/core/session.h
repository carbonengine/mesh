// Copyright © 2026 CCP ehf.

#pragma once

#include "markerData.h"

#include <cstdint>
#include <deque>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace animmarkup
{

enum class ItemKind : uint8_t
{
	Marker,
	Range,
	Key
};

/** Identifies a marker, a range or a curve key by its track and its index in the markers, ranges or keys of a curve of
* the track. */
struct ItemRef
{
	uint32_t track = 0;
	ItemKind kind = ItemKind::Marker;
	uint32_t index = 0;
	/** Index of the curve in the track, for keys; 0 otherwise. */
	uint32_t curve = 0;

	bool operator==( const ItemRef& other ) const;
	bool operator!=( const ItemRef& other ) const;
	bool operator<( const ItemRef& other ) const;
};

/** The selected markers, ranges and keys, and the selected track and curve. */
struct Selection
{
	/** Selected items, sorted. */
	std::vector<ItemRef> items;
	/** The track that new markers and pasted items go to; the track of the last selected item, or a track whose
	* header was clicked. */
	std::optional<uint32_t> track;
	/** The selected curve of the selected track, which pasted keys go to: the curve of the last selected key, or a
	* curve whose header was clicked. */
	std::optional<uint32_t> curve;

	bool operator==( const Selection& other ) const;
};

/** The document being edited, the animation being edited, its selection and its undo history.
*
* Tracks, markers, ranges and curves are edited in the current animation; the track and item functions do nothing
* without one.
*
* Every modification goes through an edit (BeginEdit / EndEdit, or ScopedEdit); the edit functions start one
* themselves. The outermost edit records an undo step if the markers changed, so that an edit made of many changes, such
* as dragging a marker, is undone at once. When it ends, the keys of every curve are sorted by time, and of keys with the
* same time only one is kept: a selected one if there is one, otherwise the last one. Within an edit, keys keep their
* indices, so that a drag can move them past each other.
*/
class EditorSession
{
public:
	static constexpr size_t UNDO_LIMIT = 200;
	/** Name of new tracks, followed by a number when it is taken. */
	static constexpr const char* NEW_TRACK_NAME = "Track";
	static constexpr const char* NEW_MARKER_NAME = "Marker";
	static constexpr const char* NEW_RANGE_NAME = "Range";
	/** Name of new curves, followed by a number when it is taken. */
	static constexpr const char* NEW_CURVE_NAME = "Curve";

	// Document

	/** Starts an untitled document without animations. */
	void New();
	/** Opens a CAM file and makes its first animation the current one. Returns false with an error if it can't be read;
	* the document is then unchanged. */
	bool Load( const std::filesystem::path& path, std::string& error, std::vector<std::string>* warnings = nullptr );
	/** Saves to a CAM file, which becomes the file of the document. */
	bool Save( const std::filesystem::path& path, std::string& error );
	/** The file of the document; empty for an untitled document. */
	[[nodiscard]] const std::filesystem::path& GetFilePath() const;
	/** Returns true if the markers differ from the ones last opened or saved. */
	[[nodiscard]] bool IsModified() const;
	[[nodiscard]] const MarkerData& GetData() const;
	/** Changes with every edit, including undo and redo. */
	[[nodiscard]] uint64_t GetRevision() const;

	// Edits

	void SetCmfPath( const std::string& path );
	/** Sets the preview meshes, leaving out empty and repeated references. Replaces preview meshes metadata that was
	* not valid. */
	void SetPreviewMeshes( std::vector<std::string> references );
	void AddPreviewMesh( std::string reference );

	/** Adds markers for an animation and makes it the current animation. Returns false if the name is empty or the
	* animation has markers already. */
	bool AddAnimation( const std::string& name );
	/** Removes the markers of an animation. If it is the current animation, the next one becomes current. */
	void RemoveAnimation( const std::string& name );
	/** Moves the markers of an animation to another animation. Returns false if the new name is empty or the animation
	* has markers already. */
	bool RenameAnimation( const std::string& name, const std::string& newName );
	/** Sets how the current animation fades in when it is played as a runtime animation. Negative and not finite times
	* become 0. */
	void SetBlendIn( const BlendSettings& settings );
	/** Sets how the current animation fades out when it is played as a runtime animation. Negative and not finite times
	* become 0. */
	void SetBlendOut( const BlendSettings& settings );

	/** Adds a track to the current animation after the selected one, or at the end, selects it and returns its
	* index. */
	uint32_t AddTrack();
	void RemoveTrack( uint32_t track );
	/** Moves a track to another position; the other tracks keep their order. */
	void MoveTrack( uint32_t from, uint32_t to );
	void RenameTrack( uint32_t track, const std::string& name );

	/** Adds a marker to a track, selects it and returns it. Its name is the name of the selected marker, or
	* NEW_MARKER_NAME. */
	ItemRef AddMarker( uint32_t track, float time );
	/** Adds a range to a track, selects it and returns it. The times are ordered. */
	ItemRef AddRange( uint32_t track, float beginTime, float endTime );
	/** Replaces a marker. Times are made valid: negative and not finite times become 0. */
	void SetMarker( const ItemRef& item, Marker marker );
	/** Replaces a range. Times are made valid, and the end is moved to the begin if it is before it. */
	void SetRange( const ItemRef& item, Range range );
	/** Removes the selected items. */
	void DeleteSelection();

	/** Adds a curve without keys to a track, selects it and returns its index. */
	uint32_t AddCurve( uint32_t track );
	void RemoveCurve( uint32_t track, uint32_t curve );
	/** Renames a curve. Returns false if the name is empty or another curve of the animation has it. */
	bool RenameCurve( uint32_t track, uint32_t curve, const std::string& name );
	void SetCurveInterpolation( uint32_t track, uint32_t curve, cmf::Interpolation interpolation );
	/** Adds a key to a curve, or sets the value of its key at the time, selects it and returns it. The time and value
	* are made valid like the ones of SetKey. */
	ItemRef AddKey( uint32_t track, uint32_t curve, float time, float value );
	/** Replaces a key. Negative and not finite times become 0, and values that are not finite become 0. */
	void SetKey( const ItemRef& item, CurveKey key );

	/** Moves the selected items by delta seconds, and the selected keys by valueDelta too, from where they were when
	* the outermost edit began, so that a drag can call it every frame. The delta is limited so that no item moves
	* before 0. */
	void MoveSelection( float delta, float valueDelta = 0.f );
	/** Moves the begin or the end of a range. The other end moves along if they would cross. */
	void SetRangeTime( const ItemRef& item, bool end, float time );

	// Current animation

	/** Name of the animation being edited; empty without animations. */
	[[nodiscard]] const std::string& GetAnimationName() const;
	/** The animation being edited, or nullptr. */
	[[nodiscard]] const AnimationEntry* GetAnimation() const;
	/** The tracks of the animation being edited; empty without one. */
	[[nodiscard]] const std::vector<Track>& GetTracks() const;
	/** Makes an animation the current one and clears the selection. This is not an edit. */
	void SelectAnimation( const std::string& name );

	// Selection

	[[nodiscard]] const Selection& GetSelection() const;
	[[nodiscard]] bool IsSelected( const ItemRef& item ) const;
	/** Selects an item. With add, it is added to the selection, or removed if it was selected. */
	void Select( const ItemRef& item, bool add );
	/** Replaces the selected items. */
	void SetSelection( std::vector<ItemRef> items );
	/** Selects a track without items. */
	void SelectTrack( uint32_t track );
	/** Selects a curve of a track without items. */
	void SelectCurve( uint32_t track, uint32_t curve );
	void SelectAll();
	void ClearSelection();
	[[nodiscard]] const Marker* GetMarker( const ItemRef& item ) const;
	[[nodiscard]] const Range* GetRange( const ItemRef& item ) const;
	[[nodiscard]] const CurveKey* GetKey( const ItemRef& item ) const;
	/** Returns a curve of the current animation, or nullptr. */
	[[nodiscard]] const Curve* GetCurve( uint32_t track, uint32_t curve ) const;
	/** Returns the start of an item: the time of a marker or a key, or the begin of a range. */
	[[nodiscard]] float GetItemTime( const ItemRef& item ) const;

	// Clipboard

	/** Returns the selected items as text for the clipboard, or an empty string if nothing is selected. */
	[[nodiscard]] std::string CopySelection() const;
	/** Pastes items copied by CopySelection, the earliest at time, into the selected track (and the tracks after it
	* when they were copied from several tracks), and selects them. Keys copied from one curve go to the selected
	* curve; otherwise, and without a selected curve, keys go to the curve of their track with the name of the curve they
	* were copied from, and are left out if there is none. Returns false with an error if no item could be pasted. */
	bool Paste( const std::string& text, float time, std::string& error );

	// Undo

	void BeginEdit();
	void EndEdit();
	[[nodiscard]] bool IsEditing() const;
	[[nodiscard]] bool CanUndo() const;
	[[nodiscard]] bool CanRedo() const;
	bool Undo();
	bool Redo();

private:
	struct Snapshot
	{
		MarkerData data;
		std::string animation;
		Selection selection;
	};

	/** Records a change of the markers. */
	void Changed();
	[[nodiscard]] Snapshot Capture() const;
	void Restore( Snapshot snapshot );
	/** Removes selected items, tracks and curves that don't exist. */
	void ValidateSelection();
	/** Sorts the keys of the curves of the current animation and removes keys at the same time (see EditorSession).
	* The selection follows the keys. */
	void NormalizeCurves();
	/** Starts a new document with data. */
	void Reset( MarkerData data );
	/** The tracks of the current animation; an empty list that must stay empty without one. */
	std::vector<Track>& EditTracks();
	/** Makes an animation current, selecting its first track. */
	void SetCurrentAnimation( const std::string& name );
	/** Sets the blend in or blend out of the current animation. */
	void SetBlendSettings( BlendSettings AnimationEntry::* member, BlendSettings settings );

	MarkerData m_data;
	/** Name of the current animation. */
	std::string m_animation;
	std::vector<Track> m_noTracks;
	MarkerData m_savedData;
	std::filesystem::path m_filePath;
	Selection m_selection;
	uint64_t m_revision = 0;

	std::deque<Snapshot> m_undo;
	std::deque<Snapshot> m_redo;
	uint32_t m_editDepth = 0;
	Snapshot m_editStart;
	uint64_t m_editStartRevision = 0;
};

/** Keeps an edit open while it exists. */
class ScopedEdit
{
public:
	explicit ScopedEdit( EditorSession& session ) :
		m_session( &session )
	{
		m_session->BeginEdit();
	}
	~ScopedEdit() // NOLINT(bugprone-exception-escape): only running out of memory while recording the undo step throws
	{
		m_session->EndEdit();
	}
	ScopedEdit( const ScopedEdit& ) = delete;
	ScopedEdit& operator=( const ScopedEdit& ) = delete;
	ScopedEdit( ScopedEdit&& ) = delete;
	ScopedEdit& operator=( ScopedEdit&& ) = delete;

private:
	EditorSession* m_session;
};

}
