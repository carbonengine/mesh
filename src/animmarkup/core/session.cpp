// Copyright © 2026 CCP ehf.

#include "session.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <tuple>

namespace animmarkup
{
namespace
{

/** Identifies clipboard text written by CopySelection. */
constexpr const char* CLIPBOARD_FORMAT = "animmarkup.items";

/** Returns a valid time: negative and not finite times become 0. */
float CleanTime( float time )
{
	return std::isfinite( time ) && time > 0.f ? time : 0.f;
}

float CleanNumber( float value )
{
	return std::isfinite( value ) ? value : 0.f;
}

/** Sorts items and removes repeated ones. */
void SortItems( std::vector<ItemRef>& items )
{
	std::sort( items.begin(), items.end() );
	items.erase( std::unique( items.begin(), items.end() ), items.end() );
}

}

bool ItemRef::operator==( const ItemRef& other ) const
{
	return track == other.track && kind == other.kind && index == other.index;
}

bool ItemRef::operator!=( const ItemRef& other ) const
{
	return !( *this == other );
}

bool ItemRef::operator<( const ItemRef& other ) const
{
	return std::tie( track, kind, index ) < std::tie( other.track, other.kind, other.index );
}

bool Selection::operator==( const Selection& other ) const
{
	return items == other.items && track == other.track;
}

// Document

void EditorSession::New()
{
	Reset( {} );
	m_filePath.clear();
}

bool EditorSession::Load( const std::filesystem::path& path, std::string& error, std::vector<std::string>* warnings )
{
	MarkerData data;
	if( !LoadMarkerFile( path, data, error, warnings ) )
	{
		return false;
	}
	Reset( std::move( data ) );
	m_filePath = path;
	if( !m_data.animations.empty() )
	{
		SetCurrentAnimation( m_data.animations.front().animationName );
	}
	return true;
}

bool EditorSession::Save( const std::filesystem::path& path, std::string& error )
{
	if( !SaveMarkerFile( path, m_data, error ) )
	{
		return false;
	}
	m_filePath = path;
	m_savedData = m_data;
	return true;
}

const std::filesystem::path& EditorSession::GetFilePath() const
{
	return m_filePath;
}

bool EditorSession::IsModified() const
{
	return m_data != m_savedData;
}

const MarkerData& EditorSession::GetData() const
{
	return m_data;
}

uint64_t EditorSession::GetRevision() const
{
	return m_revision;
}

void EditorSession::Reset( MarkerData data )
{
	m_data = std::move( data );
	m_savedData = m_data;
	m_animation.clear();
	m_selection = {};
	m_undo.clear();
	m_redo.clear();
	m_editDepth = 0;
	m_editStart = {};
	Changed();
}

// Edits

void EditorSession::SetCmfPath( const std::string& path )
{
	if( path != m_data.cmfPath )
	{
		const ScopedEdit edit( *this );
		m_data.cmfPath = path;
		Changed();
	}
}


void EditorSession::SetPreviewMeshes( std::vector<std::string> references )
{
	std::vector<std::string> meshes;
	for( auto& reference : references )
	{
		if( !reference.empty() && std::find( meshes.begin(), meshes.end(), reference ) == meshes.end() )
		{
			meshes.push_back( std::move( reference ) );
		}
	}
	if( meshes == m_data.previewMeshes && !m_data.invalidPreviewMeshes )
	{
		return;
	}
	const ScopedEdit edit( *this );
	m_data.previewMeshes = std::move( meshes );
	m_data.invalidPreviewMeshes.reset();
	Changed();
}

void EditorSession::AddPreviewMesh( std::string reference )
{
	auto meshes = m_data.previewMeshes;
	meshes.push_back( std::move( reference ) );
	SetPreviewMeshes( std::move( meshes ) );
}

bool EditorSession::AddAnimation( const std::string& name )
{
	if( name.empty() || FindAnimation( m_data, name ) != nullptr )
	{
		return false;
	}
	const ScopedEdit edit( *this );
	auto& animations = m_data.animations;
	const auto position = std::find_if( animations.begin(), animations.end(), [&name]( const AnimationEntry& entry ) { return entry.animationName > name; } );
	AnimationEntry entry;
	entry.animationName = name;
	animations.insert( position, std::move( entry ) );
	SetCurrentAnimation( name );
	Changed();
	return true;
}

void EditorSession::RemoveAnimation( const std::string& name )
{
	auto& animations = m_data.animations;
	const auto it = std::find_if( animations.begin(), animations.end(), [&name]( const AnimationEntry& entry ) { return entry.animationName == name; } );
	if( it == animations.end() )
	{
		return;
	}
	const ScopedEdit edit( *this );
	const auto index = static_cast<size_t>( it - animations.begin() );
	animations.erase( it );
	if( name == m_animation )
	{
		m_animation.clear();
		m_selection = {};
		if( !animations.empty() )
		{
			SetCurrentAnimation( animations[std::min( index, animations.size() - 1 )].animationName );
		}
	}
	Changed();
}

bool EditorSession::RenameAnimation( const std::string& name, const std::string& newName )
{
	auto* entry = FindAnimation( m_data, name );
	if( entry == nullptr || name == newName )
	{
		return entry != nullptr;
	}
	if( newName.empty() || FindAnimation( m_data, newName ) != nullptr )
	{
		return false;
	}
	const ScopedEdit edit( *this );
	entry->animationName = newName;
	std::stable_sort( m_data.animations.begin(), m_data.animations.end(), []( const AnimationEntry& a, const AnimationEntry& b ) { return a.animationName < b.animationName; } );
	if( m_animation == name )
	{
		m_animation = newName;
	}
	Changed();
	return true;
}

uint32_t EditorSession::AddTrack()
{
	if( GetAnimation() == nullptr )
	{
		return 0;
	}
	const ScopedEdit edit( *this );
	auto& tracks = EditTracks();
	const auto count = static_cast<uint32_t>( tracks.size() );
	const auto track = m_selection.track && *m_selection.track < count ? *m_selection.track + 1 : count;
	Track added;
	added.name = MakeUniqueTrackName( tracks, NEW_TRACK_NAME );
	tracks.insert( tracks.begin() + track, std::move( added ) );
	m_selection = {};
	m_selection.track = track;
	Changed();
	return track;
}

void EditorSession::RemoveTrack( uint32_t track )
{
	if( track >= EditTracks().size() )
	{
		return;
	}
	const ScopedEdit edit( *this );
	EditTracks().erase( EditTracks().begin() + track );
	m_selection = {};
	if( !EditTracks().empty() )
	{
		m_selection.track = std::min( track, static_cast<uint32_t>( EditTracks().size() - 1 ) );
	}
	Changed();
}

void EditorSession::MoveTrack( uint32_t from, uint32_t to )
{
	const auto count = static_cast<uint32_t>( EditTracks().size() );
	if( from >= count || to >= count || from == to )
	{
		return;
	}
	const ScopedEdit edit( *this );
	auto moved = std::move( EditTracks()[from] );
	EditTracks().erase( EditTracks().begin() + from );
	EditTracks().insert( EditTracks().begin() + to, std::move( moved ) );
	// The selection follows the tracks
	const auto remap = [from, to]( uint32_t track ) {
		if( track == from )
		{
			return to;
		}
		if( from < to && track > from && track <= to )
		{
			return track - 1;
		}
		if( to < from && track >= to && track < from )
		{
			return track + 1;
		}
		return track;
	};
	for( auto& item : m_selection.items )
	{
		item.track = remap( item.track );
	}
	SortItems( m_selection.items );
	if( m_selection.track )
	{
		m_selection.track = remap( *m_selection.track );
	}
	Changed();
}

void EditorSession::RenameTrack( uint32_t track, const std::string& name )
{
	if( track >= EditTracks().size() || EditTracks()[track].name == name )
	{
		return;
	}
	const ScopedEdit edit( *this );
	EditTracks()[track].name = name;
	Changed();
}

ItemRef EditorSession::AddMarker( uint32_t track, float time )
{
	if( track >= EditTracks().size() )
	{
		return {};
	}
	const ScopedEdit edit( *this );
	Marker marker;
	marker.time = CleanTime( time );
	marker.name = NEW_MARKER_NAME;
	// New markers are often more of the same, such as footsteps
	if( m_selection.items.size() == 1 )
	{
		if( const auto* selected = GetMarker( m_selection.items.front() ) )
		{
			marker.name = selected->name;
		}
	}
	auto& markers = EditTracks()[track].markers;
	markers.push_back( std::move( marker ) );
	const ItemRef item{ track, ItemKind::Marker, static_cast<uint32_t>( markers.size() - 1 ) };
	Select( item, false );
	Changed();
	return item;
}

ItemRef EditorSession::AddRange( uint32_t track, float beginTime, float endTime )
{
	if( track >= EditTracks().size() )
	{
		return {};
	}
	const ScopedEdit edit( *this );
	Range range;
	beginTime = CleanTime( beginTime );
	endTime = CleanTime( endTime );
	range.beginTime = std::min( beginTime, endTime );
	range.endTime = std::max( beginTime, endTime );
	range.name = NEW_RANGE_NAME;
	if( m_selection.items.size() == 1 )
	{
		if( const auto* selected = GetRange( m_selection.items.front() ) )
		{
			range.name = selected->name;
		}
	}
	auto& ranges = EditTracks()[track].ranges;
	ranges.push_back( std::move( range ) );
	const ItemRef item{ track, ItemKind::Range, static_cast<uint32_t>( ranges.size() - 1 ) };
	Select( item, false );
	Changed();
	return item;
}

void EditorSession::SetMarker( const ItemRef& item, Marker marker )
{
	const auto* current = GetMarker( item );
	marker.time = CleanTime( marker.time );
	marker.numericArgument = CleanNumber( marker.numericArgument );
	if( current == nullptr || *current == marker )
	{
		return;
	}
	const ScopedEdit edit( *this );
	EditTracks()[item.track].markers[item.index] = std::move( marker );
	Changed();
}

void EditorSession::SetRange( const ItemRef& item, Range range )
{
	const auto* current = GetRange( item );
	range.beginTime = CleanTime( range.beginTime );
	range.endTime = std::max( CleanTime( range.endTime ), range.beginTime );
	range.numericArgument = CleanNumber( range.numericArgument );
	if( current == nullptr || *current == range )
	{
		return;
	}
	const ScopedEdit edit( *this );
	EditTracks()[item.track].ranges[item.index] = std::move( range );
	Changed();
}

void EditorSession::DeleteSelection()
{
	if( m_selection.items.empty() )
	{
		return;
	}
	const ScopedEdit edit( *this );
	// Selected items are sorted, so they are erased from the back of each list
	for( auto it = m_selection.items.rbegin(); it != m_selection.items.rend(); ++it )
	{
		if( it->track >= EditTracks().size() )
		{
			continue;
		}
		auto& track = EditTracks()[it->track];
		if( it->kind == ItemKind::Marker && it->index < track.markers.size() )
		{
			track.markers.erase( track.markers.begin() + it->index );
		}
		else if( it->kind == ItemKind::Range && it->index < track.ranges.size() )
		{
			track.ranges.erase( track.ranges.begin() + it->index );
		}
	}
	m_selection.items.clear();
	Changed();
}

void EditorSession::MoveSelection( float delta )
{
	if( m_selection.items.empty() || !std::isfinite( delta ) )
	{
		return;
	}
	const ScopedEdit edit( *this );
	// Times move from where they were when the drag began
	const auto* originAnimation = FindAnimation( m_editStart.data, m_animation );
	if( originAnimation == nullptr )
	{
		return;
	}
	const auto& origin = *originAnimation;
	const auto originTime = [&origin]( const ItemRef& item ) {
		const auto& track = origin.tracks[item.track];
		return item.kind == ItemKind::Marker ? track.markers[item.index].time : track.ranges[item.index].beginTime;
	};
	const auto isValid = [&origin]( const ItemRef& item ) {
		return item.track < origin.tracks.size() && item.index < ( item.kind == ItemKind::Marker ? origin.tracks[item.track].markers.size() : origin.tracks[item.track].ranges.size() );
	};
	float earliest = std::numeric_limits<float>::max();
	for( const auto& item : m_selection.items )
	{
		if( isValid( item ) )
		{
			earliest = std::min( earliest, originTime( item ) );
		}
	}
	delta = std::max( delta, -earliest );
	bool changed = false;
	for( const auto& item : m_selection.items )
	{
		if( !isValid( item ) || item.track >= EditTracks().size() )
		{
			continue;
		}
		const auto& source = origin.tracks[item.track];
		auto& target = EditTracks()[item.track];
		if( item.kind == ItemKind::Marker && item.index < target.markers.size() )
		{
			const auto time = CleanTime( source.markers[item.index].time + delta );
			changed = changed || target.markers[item.index].time != time;
			target.markers[item.index].time = time;
		}
		else if( item.kind == ItemKind::Range && item.index < target.ranges.size() )
		{
			const auto& range = source.ranges[item.index];
			const auto begin = CleanTime( range.beginTime + delta );
			const auto end = std::max( CleanTime( range.endTime + delta ), begin );
			changed = changed || target.ranges[item.index].beginTime != begin || target.ranges[item.index].endTime != end;
			target.ranges[item.index].beginTime = begin;
			target.ranges[item.index].endTime = end;
		}
	}
	if( changed )
	{
		Changed();
	}
}

void EditorSession::SetRangeTime( const ItemRef& item, bool end, float time )
{
	const auto* current = GetRange( item );
	if( current == nullptr )
	{
		return;
	}
	auto range = *current;
	time = CleanTime( time );
	if( end )
	{
		range.endTime = time;
		range.beginTime = std::min( range.beginTime, time );
	}
	else
	{
		range.beginTime = time;
		range.endTime = std::max( range.endTime, time );
	}
	SetRange( item, std::move( range ) );
}

// Current animation

const std::string& EditorSession::GetAnimationName() const
{
	return m_animation;
}

const AnimationEntry* EditorSession::GetAnimation() const
{
	return m_animation.empty() ? nullptr : FindAnimation( m_data, m_animation );
}

const std::vector<Track>& EditorSession::GetTracks() const
{
	static const std::vector<Track> noTracks;
	const auto* animation = GetAnimation();
	return animation ? animation->tracks : noTracks;
}

void EditorSession::SelectAnimation( const std::string& name )
{
	if( name != m_animation && FindAnimation( m_data, name ) != nullptr )
	{
		SetCurrentAnimation( name );
		Changed();
	}
}

void EditorSession::SetCurrentAnimation( const std::string& name )
{
	m_animation = name;
	m_selection = {};
	if( !GetTracks().empty() )
	{
		m_selection.track = 0;
	}
}

std::vector<Track>& EditorSession::EditTracks()
{
	auto* animation = m_animation.empty() ? nullptr : FindAnimation( m_data, m_animation );
	m_noTracks.clear();
	return animation ? animation->tracks : m_noTracks;
}

// Selection

const Selection& EditorSession::GetSelection() const
{
	return m_selection;
}

bool EditorSession::IsSelected( const ItemRef& item ) const
{
	return std::binary_search( m_selection.items.begin(), m_selection.items.end(), item );
}

void EditorSession::Select( const ItemRef& item, bool add )
{
	if( !add )
	{
		m_selection.items = { item };
	}
	else if( IsSelected( item ) )
	{
		m_selection.items.erase( std::find( m_selection.items.begin(), m_selection.items.end(), item ) );
	}
	else
	{
		m_selection.items.push_back( item );
		SortItems( m_selection.items );
	}
	m_selection.track = item.track;
	ValidateSelection();
}

void EditorSession::SetSelection( std::vector<ItemRef> items )
{
	if( !items.empty() )
	{
		m_selection.track = items.back().track;
	}
	m_selection.items = std::move( items );
	SortItems( m_selection.items );
	ValidateSelection();
}

void EditorSession::SelectTrack( uint32_t track )
{
	m_selection.items.clear();
	m_selection.track = track;
	ValidateSelection();
}

void EditorSession::SelectAll()
{
	std::vector<ItemRef> items;
	for( uint32_t t = 0; t < GetTracks().size(); ++t )
	{
		for( uint32_t i = 0; i < GetTracks()[t].markers.size(); ++i )
		{
			items.push_back( { t, ItemKind::Marker, i } );
		}
		for( uint32_t i = 0; i < GetTracks()[t].ranges.size(); ++i )
		{
			items.push_back( { t, ItemKind::Range, i } );
		}
	}
	const auto track = m_selection.track;
	SetSelection( std::move( items ) );
	m_selection.track = track;
	ValidateSelection();
}

void EditorSession::ClearSelection()
{
	m_selection.items.clear();
}

const Marker* EditorSession::GetMarker( const ItemRef& item ) const
{
	if( item.kind != ItemKind::Marker || item.track >= GetTracks().size() || item.index >= GetTracks()[item.track].markers.size() )
	{
		return nullptr;
	}
	return &GetTracks()[item.track].markers[item.index];
}

const Range* EditorSession::GetRange( const ItemRef& item ) const
{
	if( item.kind != ItemKind::Range || item.track >= GetTracks().size() || item.index >= GetTracks()[item.track].ranges.size() )
	{
		return nullptr;
	}
	return &GetTracks()[item.track].ranges[item.index];
}

float EditorSession::GetItemTime( const ItemRef& item ) const
{
	if( const auto* marker = GetMarker( item ) )
	{
		return marker->time;
	}
	if( const auto* range = GetRange( item ) )
	{
		return range->beginTime;
	}
	return 0.f;
}

void EditorSession::ValidateSelection()
{
	auto& items = m_selection.items;
	items.erase( std::remove_if( items.begin(), items.end(), [this]( const ItemRef& item ) { return GetMarker( item ) == nullptr && GetRange( item ) == nullptr; } ), items.end() );
	if( m_selection.track && *m_selection.track >= GetTracks().size() )
	{
		m_selection.track.reset();
	}
}

// Clipboard

std::string EditorSession::CopySelection() const
{
	if( m_selection.items.empty() )
	{
		return {};
	}
	uint32_t firstTrack = std::numeric_limits<uint32_t>::max();
	float earliest = std::numeric_limits<float>::max();
	for( const auto& item : m_selection.items )
	{
		firstTrack = std::min( firstTrack, item.track );
		earliest = std::min( earliest, GetItemTime( item ) );
	}
	nlohmann::json items = nlohmann::json::array();
	for( const auto& item : m_selection.items )
	{
		nlohmann::json json;
		json["track"] = item.track - firstTrack;
		if( const auto* marker = GetMarker( item ) )
		{
			json["kind"] = "marker";
			json["time"] = marker->time - earliest;
			json["name"] = marker->name;
			json["stringArgument"] = marker->stringArgument;
			json["numericArgument"] = marker->numericArgument;
		}
		else if( const auto* range = GetRange( item ) )
		{
			json["kind"] = "range";
			json["beginTime"] = range->beginTime - earliest;
			json["endTime"] = range->endTime - earliest;
			json["name"] = range->name;
			json["stringArgument"] = range->stringArgument;
			json["numericArgument"] = range->numericArgument;
		}
		items.push_back( std::move( json ) );
	}
	nlohmann::json json;
	json["format"] = CLIPBOARD_FORMAT;
	json["items"] = std::move( items );
	return json.dump();
}

bool EditorSession::Paste( const std::string& text, float time, std::string& error )
{
	const auto json = nlohmann::json::parse( text, nullptr, false );
	if( json.is_discarded() || !json.is_object() || json.value( "format", "" ) != CLIPBOARD_FORMAT || !json.contains( "items" ) || !json["items"].is_array() || json["items"].empty() )
	{
		error = "The clipboard holds no markers";
		return false;
	}
	if( GetAnimation() == nullptr )
	{
		error = "Add an animation first";
		return false;
	}
	time = CleanTime( time );
	const ScopedEdit edit( *this );
	if( EditTracks().empty() )
	{
		AddTrack();
	}
	const auto lastTrack = static_cast<uint32_t>( EditTracks().size() - 1 );
	const auto firstTrack = std::min( m_selection.track.value_or( 0 ), lastTrack );
	std::vector<ItemRef> pasted;
	for( const auto& item : json["items"] )
	{
		if( !item.is_object() )
		{
			continue;
		}
		const auto offset = item.value( "track", 0u );
		const auto track = offset > lastTrack - firstTrack ? lastTrack : firstTrack + offset;
		const auto kind = item.value( "kind", "" );
		if( kind == "marker" )
		{
			Marker marker;
			marker.time = CleanTime( time + item.value( "time", 0.f ) );
			marker.name = item.value( "name", "" );
			marker.stringArgument = item.value( "stringArgument", "" );
			marker.numericArgument = CleanNumber( item.value( "numericArgument", 0.f ) );
			auto& markers = EditTracks()[track].markers;
			markers.push_back( std::move( marker ) );
			pasted.push_back( { track, ItemKind::Marker, static_cast<uint32_t>( markers.size() - 1 ) } );
		}
		else if( kind == "range" )
		{
			Range range;
			range.beginTime = CleanTime( time + item.value( "beginTime", 0.f ) );
			range.endTime = std::max( CleanTime( time + item.value( "endTime", 0.f ) ), range.beginTime );
			range.name = item.value( "name", "" );
			range.stringArgument = item.value( "stringArgument", "" );
			range.numericArgument = CleanNumber( item.value( "numericArgument", 0.f ) );
			auto& ranges = EditTracks()[track].ranges;
			ranges.push_back( std::move( range ) );
			pasted.push_back( { track, ItemKind::Range, static_cast<uint32_t>( ranges.size() - 1 ) } );
		}
	}
	if( pasted.empty() )
	{
		error = "The clipboard holds no markers";
		return false;
	}
	const auto track = m_selection.track;
	SetSelection( std::move( pasted ) );
	m_selection.track = track ? track : std::optional<uint32_t>( firstTrack );
	Changed();
	return true;
}

// Undo

void EditorSession::Changed()
{
	++m_revision;
}

EditorSession::Snapshot EditorSession::Capture() const
{
	return { m_data, m_animation, m_selection };
}

void EditorSession::Restore( Snapshot snapshot )
{
	m_data = std::move( snapshot.data );
	m_animation = std::move( snapshot.animation );
	m_selection = std::move( snapshot.selection );
	ValidateSelection();
	Changed();
}

void EditorSession::BeginEdit()
{
	if( m_editDepth++ == 0 )
	{
		m_editStart = Capture();
		m_editStartRevision = m_revision;
	}
}

void EditorSession::EndEdit()
{
	if( m_editDepth == 0 )
	{
		return;
	}
	if( --m_editDepth == 0 && m_revision != m_editStartRevision && m_data != m_editStart.data )
	{
		m_redo.clear();
		m_undo.push_back( std::move( m_editStart ) );
		while( m_undo.size() > UNDO_LIMIT )
		{
			m_undo.pop_front();
		}
		m_editStart = {};
	}
}

bool EditorSession::IsEditing() const
{
	return m_editDepth > 0;
}

bool EditorSession::CanUndo() const
{
	return !m_undo.empty();
}

bool EditorSession::CanRedo() const
{
	return !m_redo.empty();
}

bool EditorSession::Undo()
{
	if( m_undo.empty() || m_editDepth > 0 )
	{
		return false;
	}
	m_redo.push_back( Capture() );
	auto snapshot = std::move( m_undo.back() );
	m_undo.pop_back();
	Restore( std::move( snapshot ) );
	return true;
}

bool EditorSession::Redo()
{
	if( m_redo.empty() || m_editDepth > 0 )
	{
		return false;
	}
	m_undo.push_back( Capture() );
	auto snapshot = std::move( m_redo.back() );
	m_redo.pop_back();
	Restore( std::move( snapshot ) );
	return true;
}

}
