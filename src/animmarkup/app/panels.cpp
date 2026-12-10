// Copyright © 2026 CCP ehf.

#include "panels.h"

#include "fileDialogs.h"

#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <filesystem>
#include <limits>
#include <optional>

// ImGui uses C-style variadic functions for formatted text
// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)

namespace animmarkup
{
namespace
{

constexpr ImVec4 ERROR_TEXT = { 1.f, 0.45f, 0.4f, 1.f };
constexpr ImVec4 WARNING_TEXT = { 1.f, 0.75f, 0.35f, 1.f };
/** Space kept to the right of a path field for its buttons, in frame heights. */
constexpr float BROWSE_BUTTON_SPACE = 3.5f;
constexpr float BROWSE_REMOVE_BUTTONS_SPACE = 7.5f;
constexpr float TIME_DRAG_SPEED = 0.005f;
constexpr float NUMBER_DRAG_SPEED = 0.01f;
/** Width of the labels of the property fields, in font sizes. */
constexpr float LABEL_WIDTH = 9.f;

void HintText( const char* text )
{
	ImGui::PushStyleColor( ImGuiCol_Text, ImGui::GetStyleColorVec4( ImGuiCol_TextDisabled ) );
	ImGui::TextWrapped( "%s", text );
	ImGui::PopStyleColor();
}

void SectionHeader( const char* text )
{
	ImGui::Spacing();
	ImGui::SeparatorText( text );
}

/** Starts a row of a property: the label on the left, the field filling the rest. */
void PropertyLabel( const char* label )
{
	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted( label );
	ImGui::SameLine( ImGui::GetFontSize() * LABEL_WIDTH );
	ImGui::SetNextItemWidth( -1.f );
}

/** Shows a text field that applies its value when editing ends. Returns true and sets result when it does. */
bool CommitText( std::map<std::string, std::string>& texts, const std::string& key, const char* label, const std::string& current, std::string& result )
{
	auto& buffer = texts[key];
	if( ImGui::GetActiveID() != ImGui::GetID( label ) )
	{
		buffer = current;
	}
	ImGui::InputText( label, &buffer );
	if( ImGui::IsItemDeactivatedAfterEdit() && buffer != current )
	{
		result = buffer;
		return true;
	}
	return false;
}

/** A text field with a button that lists suggestions. Returns true and sets result when the text is committed or a
* suggestion is picked. */
bool SuggestedText( std::map<std::string, std::string>& texts, const std::string& key, const char* label, const std::string& current, const std::vector<std::string>& suggestions, std::string& result )
{
	ImGui::PushID( label );
	const auto buttonWidth = ImGui::GetFrameHeight();
	ImGui::SetNextItemWidth( ImGui::GetContentRegionAvail().x - buttonWidth );
	bool changed = CommitText( texts, key, "##text", current, result );
	ImGui::SameLine( 0.f, 0.f );
	ImGui::BeginDisabled( suggestions.empty() );
	if( ImGui::BeginCombo( "##suggestions", nullptr, ImGuiComboFlags_NoPreview | ImGuiComboFlags_PopupAlignLeft ) )
	{
		for( const auto& suggestion : suggestions )
		{
			if( ImGui::Selectable( suggestion.c_str(), suggestion == current ) && suggestion != current )
			{
				result = suggestion;
				changed = true;
			}
		}
		ImGui::EndCombo();
	}
	ImGui::EndDisabled();
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled ) )
	{
		ImGui::SetTooltip( suggestions.empty() ? "No names in the file yet" : "Names used in the file" );
	}
	ImGui::PopID();
	return changed;
}

/** Asks for a CMF file and returns its reference, using a prefix if the file is in a prefix directory. */
std::optional<std::string> BrowseCmf( AppContext& context, const char* title )
{
	const auto path = editorcommon::dialogs::OpenCmf( title );
	if( !path )
	{
		return std::nullopt;
	}
	return context.resolver->MakeReference( std::filesystem::u8path( *path ) );
}

/** A time field in seconds, edited as one undo step. Returns the new value when it changed. */
std::optional<float> TimeField( AppContext& context, const char* label, float time )
{
	float value = time;
	const bool changed = ImGui::DragFloat( label, &value, TIME_DRAG_SPEED, 0.f, std::numeric_limits<float>::max(), "%.3f s", ImGuiSliderFlags_AlwaysClamp );
	TrackEdit( *context.session );
	return changed ? std::optional<float>( value ) : std::nullopt;
}

/** Warns about a time past the end of the animation, which networks clamp to the end. */
void EndWarning( AppContext& context, float time )
{
	const auto duration = context.animation->GetDuration();
	if( context.animation->GetAnimation() != nullptr && time > duration )
	{
		ImGui::TextColored( ERROR_TEXT, "After the end of the animation (%.3f s): played at its end", static_cast<double>( duration ) );
	}
}

}

// File panel

void FilePanel::Draw( AppContext& context )
{
	auto& session = *context.session;
	const auto& data = session.GetData();

	SectionHeader( "Animation" );
	HintText( "The CMF file and the animation the markers belong to." );
	std::string reference;
	ImGui::SetNextItemWidth( -ImGui::GetFrameHeight() * BROWSE_BUTTON_SPACE );
	if( CommitText( m_text, "cmfPath", "##cmfPath", data.cmfPath, reference ) )
	{
		session.SetCmfPath( reference );
	}
	ImGui::SameLine();
	if( ImGui::Button( "Browse##cmfPath" ) )
	{
		if( const auto browsed = BrowseCmf( context, "Select Animation File" ) )
		{
			session.SetCmfPath( *browsed );
		}
	}

	const auto& animation = *context.animation;
	const auto& names = animation.GetAnimationNames();
	ImGui::SetNextItemWidth( -1.f );
	const auto preview = data.animationName.empty() ? std::string( "(select an animation)" ) : data.animationName;
	if( ImGui::BeginCombo( "##animation", preview.c_str() ) )
	{
		for( const auto& name : names )
		{
			if( ImGui::Selectable( name.c_str(), name == data.animationName ) )
			{
				session.SetAnimationName( name );
			}
		}
		if( names.empty() )
		{
			ImGui::TextDisabled( "The CMF file has no animations" );
		}
		ImGui::EndCombo();
	}
	if( !animation.GetError().empty() )
	{
		ImGui::PushStyleColor( ImGuiCol_Text, WARNING_TEXT );
		ImGui::TextWrapped( "%s", animation.GetError().c_str() );
		ImGui::PopStyleColor();
	}
	else
	{
		ImGui::TextDisabled( "Length %.3f s", static_cast<double>( animation.GetDuration() ) );
	}

	DrawPreviewMeshes( context );

	if( !data.otherMetadata.empty() )
	{
		SectionHeader( "Metadata" );
		HintText( "Other metadata of the file, saved unchanged." );
		for( const auto& [key, value] : data.otherMetadata )
		{
			ImGui::TextWrapped( "%s: %s", key.c_str(), value.c_str() );
		}
	}
}

void FilePanel::DrawPreviewMeshes( AppContext& context )
{
	auto& session = *context.session;
	const auto& data = session.GetData();
	SectionHeader( "Preview Meshes" );
	HintText( "Meshes shown together in the preview, stored in the metadata of the file." );
	if( data.invalidPreviewMeshes )
	{
		ImGui::PushStyleColor( ImGuiCol_Text, WARNING_TEXT );
		ImGui::TextWrapped( "The preview meshes in the metadata are not valid; they are kept unchanged until the list is edited: %s", data.invalidPreviewMeshes->c_str() );
		ImGui::PopStyleColor();
	}
	// Edits apply to a copy, so that the list isn't changed while it is drawn
	auto meshes = data.previewMeshes;
	bool changed = false;
	std::string reference;
	for( size_t i = 0; i < meshes.size(); ++i )
	{
		ImGui::PushID( static_cast<int>( i ) );
		ImGui::SetNextItemWidth( -ImGui::GetFrameHeight() * BROWSE_REMOVE_BUTTONS_SPACE );
		if( CommitText( m_text, "previewMesh" + std::to_string( i ), "##previewMesh", meshes[i], reference ) )
		{
			meshes[i] = reference;
			changed = true;
		}
		ImGui::SameLine();
		if( ImGui::Button( "Browse" ) )
		{
			if( const auto browsed = BrowseCmf( context, "Select Preview Mesh" ) )
			{
				meshes[i] = *browsed;
				changed = true;
			}
		}
		ImGui::SameLine();
		if( ImGui::Button( "Remove" ) )
		{
			meshes[i].clear(); // Empty references are dropped from the list
			changed = true;
		}
		ImGui::PopID();
	}
	if( meshes.empty() )
	{
		HintText( "None: the preview shows the CMF file of the animation." );
	}
	if( ImGui::Button( "Add Mesh..." ) )
	{
		for( const auto& path : editorcommon::dialogs::OpenCmfFiles( "Add Preview Meshes" ) )
		{
			meshes.push_back( context.resolver->MakeReference( std::filesystem::u8path( path ) ) );
			changed = true;
		}
	}
	if( changed )
	{
		session.SetPreviewMeshes( std::move( meshes ) );
	}
}

// Properties panel

void PropertiesPanel::Draw( AppContext& context )
{
	auto& session = *context.session;
	const auto& selection = session.GetSelection();
	if( selection.items.size() == 1 )
	{
		const auto& item = selection.items.front();
		if( item.kind == ItemKind::Marker )
		{
			DrawMarker( context, item );
		}
		else
		{
			DrawRange( context, item );
		}
		return;
	}
	if( selection.items.size() > 1 )
	{
		const auto markers = std::count_if( selection.items.begin(), selection.items.end(), []( const ItemRef& item ) { return item.kind == ItemKind::Marker; } );
		SectionHeader( "Selection" );
		ImGui::Text( "%zu markers and %zu ranges selected", static_cast<size_t>( markers ), selection.items.size() - static_cast<size_t>( markers ) );
		HintText( "Drag them in the timeline to move them together, or use the arrow keys." );
		if( ImGui::Button( "Delete Selected" ) )
		{
			session.DeleteSelection();
		}
		return;
	}
	if( selection.track && *selection.track < session.GetData().tracks.size() )
	{
		DrawTrack( context, *selection.track );
		return;
	}
	HintText( "Select a marker, range or track in the timeline to edit it." );
}

void PropertiesPanel::DrawMarker( AppContext& context, const ItemRef& item )
{
	auto& session = *context.session;
	const auto* current = session.GetMarker( item );
	if( current == nullptr )
	{
		return;
	}
	auto marker = *current;
	const auto& data = session.GetData();
	SectionHeader( "Marker" );
	ImGui::TextDisabled( "Track: %s", data.tracks[item.track].name.c_str() );
	ImGui::PushID( "marker" );
	std::string text;
	PropertyLabel( "Name" );
	if( SuggestedText( m_text, "markerName", "##name", marker.name, CollectMarkerNames( data ), text ) )
	{
		marker.name = text;
		session.SetMarker( item, marker );
	}
	PropertyLabel( "Time" );
	if( const auto time = TimeField( context, "##time", marker.time ) )
	{
		marker.time = *time;
		session.SetMarker( item, marker );
	}
	EndWarning( context, marker.time );
	PropertyLabel( "String argument" );
	if( SuggestedText( m_text, "markerString", "##string", marker.stringArgument, CollectStringArguments( data ), text ) )
	{
		marker.stringArgument = text;
		session.SetMarker( item, marker );
	}
	PropertyLabel( "Number argument" );
	if( ImGui::DragFloat( "##number", &marker.numericArgument, NUMBER_DRAG_SPEED ) )
	{
		session.SetMarker( item, marker );
	}
	TrackEdit( session );
	ImGui::Spacing();
	if( ImGui::Button( "Go to Marker" ) )
	{
		context.playback->time = marker.time;
	}
	ImGui::SameLine();
	if( ImGui::Button( "Delete" ) )
	{
		session.DeleteSelection();
	}
	ImGui::PopID();
}

void PropertiesPanel::DrawRange( AppContext& context, const ItemRef& item )
{
	auto& session = *context.session;
	const auto* current = session.GetRange( item );
	if( current == nullptr )
	{
		return;
	}
	auto range = *current;
	const auto& data = session.GetData();
	SectionHeader( "Range" );
	ImGui::TextDisabled( "Track: %s", data.tracks[item.track].name.c_str() );
	ImGui::PushID( "range" );
	std::string text;
	PropertyLabel( "Name" );
	if( SuggestedText( m_text, "rangeName", "##name", range.name, CollectRangeNames( data ), text ) )
	{
		range.name = text;
		session.SetRange( item, range );
	}
	PropertyLabel( "Begin" );
	if( const auto time = TimeField( context, "##begin", range.beginTime ) )
	{
		session.SetRangeTime( item, false, *time );
	}
	PropertyLabel( "End" );
	if( const auto time = TimeField( context, "##end", range.endTime ) )
	{
		session.SetRangeTime( item, true, *time );
	}
	ImGui::TextDisabled( "Length %.3f s", static_cast<double>( range.endTime - range.beginTime ) );
	EndWarning( context, range.endTime );
	PropertyLabel( "String argument" );
	if( SuggestedText( m_text, "rangeString", "##string", range.stringArgument, CollectStringArguments( data ), text ) )
	{
		range.stringArgument = text;
		session.SetRange( item, range );
	}
	PropertyLabel( "Number argument" );
	if( ImGui::DragFloat( "##number", &range.numericArgument, NUMBER_DRAG_SPEED ) )
	{
		session.SetRange( item, range );
	}
	TrackEdit( session );
	ImGui::Spacing();
	if( ImGui::Button( "Go to Begin" ) )
	{
		context.playback->time = range.beginTime;
	}
	ImGui::SameLine();
	if( ImGui::Button( "Go to End" ) )
	{
		context.playback->time = range.endTime;
	}
	ImGui::SameLine();
	if( ImGui::Button( "Delete" ) )
	{
		session.DeleteSelection();
	}
	ImGui::PopID();
}

void PropertiesPanel::DrawTrack( AppContext& context, uint32_t track )
{
	auto& session = *context.session;
	const auto& data = session.GetData();
	const auto& current = data.tracks[track];
	SectionHeader( "Track" );
	ImGui::PushID( "track" );
	std::string name;
	PropertyLabel( "Name" );
	if( CommitText( m_text, "trackName" + std::to_string( track ), "##name", current.name, name ) )
	{
		session.RenameTrack( track, name );
	}
	ImGui::Text( "%zu markers, %zu ranges", current.markers.size(), current.ranges.size() );
	HintText( "The track name is passed along with the events of its markers." );
	ImGui::Spacing();
	if( ImGui::Button( "Add Marker at Playhead" ) )
	{
		session.AddMarker( track, context.playback->time );
	}
	ImGui::SameLine();
	if( ImGui::Button( "Add Range" ) )
	{
		session.AddRange( track, context.playback->time, context.playback->time );
	}
	ImGui::BeginDisabled( track == 0 );
	if( ImGui::Button( "Move Up" ) )
	{
		session.MoveTrack( track, track - 1 );
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled( track + 1 >= data.tracks.size() );
	if( ImGui::Button( "Move Down" ) )
	{
		session.MoveTrack( track, track + 1 );
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	if( ImGui::Button( "Delete Track" ) )
	{
		session.RemoveTrack( track );
	}
	ImGui::PopID();
}

}

// NOLINTEND(cppcoreguidelines-pro-type-vararg)
