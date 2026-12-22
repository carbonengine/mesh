// Copyright © 2026 CCP ehf.

#include "panels.h"

#include "fileDialogs.h"

#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <array>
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
/** Names of the interpolations of curves, by cmf::Interpolation. */
constexpr std::array<const char*, 2> INTERPOLATION_NAMES = { "Step", "Linear" };
/** Names of the blend curves, by cmf::cam::BlendCurve. */
constexpr std::array<const char*, 2> BLEND_CURVE_NAMES = { "Linear", "Ease In Out" };
/** Width of the labels of the property fields, in font sizes. */
constexpr float LABEL_WIDTH = 9.f;
/// Frame padding is on both sides of a button label
constexpr float TWO_SIDES = 2.f;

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

/** Warns about a key past the end of the animation, which is never reached. */
void KeyEndWarning( AppContext& context, float time )
{
	const auto duration = context.animation->GetDuration();
	if( context.animation->GetAnimation() != nullptr && time > duration )
	{
		ImGui::TextColored( ERROR_TEXT, "After the end of the animation (%.3f s): only the curve before the end is played", static_cast<double>( duration ) );
	}
}

/** Draws the time and curve fields of a blend. Returns the new settings when they changed. */
std::optional<BlendSettings> BlendFields( AppContext& context, const char* id, const BlendSettings& current )
{
	ImGui::PushID( id );
	auto settings = current;
	bool changed = false;
	PropertyLabel( "Time" );
	if( const auto time = TimeField( context, "##time", settings.time ) )
	{
		settings.time = *time;
		changed = true;
	}
	PropertyLabel( "Curve" );
	auto curve = static_cast<int>( settings.curve );
	if( ImGui::Combo( "##curve", &curve, BLEND_CURVE_NAMES.data(), static_cast<int>( BLEND_CURVE_NAMES.size() ) ) )
	{
		settings.curve = static_cast<cmf::cam::BlendCurve>( curve );
		changed = true;
	}
	ImGui::PopID();
	return changed ? std::optional<BlendSettings>( settings ) : std::nullopt;
}

/** Warns about a curve that replaces a curve of the CMF animation. */
void OverrideWarning( AppContext& context, const std::string& name )
{
	const auto& names = context.animation->GetOtherCurveNames();
	if( std::binary_search( names.begin(), names.end(), name ) )
	{
		ImGui::PushStyleColor( ImGuiCol_Text, WARNING_TEXT );
		ImGui::TextWrapped( "The CMF animation has a curve '%s'; animation networks use this curve instead.", name.c_str() );
		ImGui::PopStyleColor();
	}
}
}

// File panel

void FilePanel::Draw( AppContext& context )
{
	auto& session = *context.session;
	const auto& data = session.GetData();

	SectionHeader( "CMF File" );
	HintText( "The CMF file with the animations the markers belong to." );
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

	DrawAnimations( context );

	const auto& animation = *context.animation;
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

	DrawBlending( context );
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

namespace
{

/** Draws the animations with markers; clicking one makes it the animation being edited. */
void DrawAnimationList( AppContext& context, const std::vector<std::string>& names )
{
	auto& session = *context.session;
	const auto& data = session.GetData();
	if( data.animations.empty() )
	{
		ImGui::TextDisabled( "No animations yet" );
	}
	for( const auto& entry : data.animations )
	{
		ImGui::PushID( entry.animationName.c_str() );
		// Only known once the CMF file is loaded
		const bool missing = !names.empty() && std::find( names.begin(), names.end(), entry.animationName ) == names.end();
		ImGui::PushStyleColor( ImGuiCol_Text, missing ? ERROR_TEXT : ImGui::GetStyleColorVec4( ImGuiCol_Text ) );
		if( ImGui::Selectable( entry.animationName.c_str(), entry.animationName == session.GetAnimationName() ) )
		{
			session.SelectAnimation( entry.animationName );
		}
		ImGui::PopStyleColor();
		if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
		{
			size_t markers = 0;
			size_t ranges = 0;
			for( const auto& track : entry.tracks )
			{
				markers += track.markers.size();
				ranges += track.ranges.size();
			}
			ImGui::SetTooltip( "%zu tracks, %zu markers, %zu ranges%s", entry.tracks.size(), markers, ranges, missing ? "\nThe CMF file has no animation with this name" : "" );
		}
		ImGui::PopID();
	}
}

/** Draws the combo that adds one or all of the animations of the CMF file without markers. */
void DrawAddAnimation( EditorSession& session, const std::vector<std::string>& names, const std::vector<std::string>& available )
{
	ImGui::SetNextItemWidth( -1.f );
	if( !ImGui::BeginCombo( "##addAnimation", "Add Animation..." ) )
	{
		return;
	}
	if( available.empty() )
	{
		ImGui::TextDisabled( names.empty() ? "Set a CMF file with animations" : "All animations have markers" );
	}
	else if( ImGui::Selectable( "(all)" ) )
	{
		const ScopedEdit edit( session );
		for( const auto& name : available )
		{
			session.AddAnimation( name );
		}
		session.SelectAnimation( available.front() );
	}
	for( const auto& name : available )
	{
		if( ImGui::Selectable( name.c_str() ) )
		{
			session.AddAnimation( name );
		}
	}
	ImGui::EndCombo();
}

/** Draws the combo that moves the markers of the current animation to an animation without markers, and the button
* that removes the current animation. */
void DrawChangeAnimation( EditorSession& session, const std::vector<std::string>& available )
{
	const auto current = session.GetAnimationName();
	ImGui::BeginDisabled( current.empty() );
	const float removeWidth = ImGui::CalcTextSize( "Remove" ).x + ImGui::GetStyle().FramePadding.x * TWO_SIDES;
	ImGui::SetNextItemWidth( -removeWidth - ImGui::GetStyle().ItemSpacing.x );
	if( ImGui::BeginCombo( "##changeAnimation", "Change Animation..." ) )
	{
		for( const auto& target : available )
		{
			if( ImGui::Selectable( target.c_str() ) )
			{
				session.RenameAnimation( current, target );
			}
		}
		if( available.empty() )
		{
			ImGui::TextDisabled( "No other animations without markers" );
		}
		ImGui::EndCombo();
	}
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled ) )
	{
		ImGui::SetTooltip( "Moves the markers of the selected animation to another animation" );
	}
	ImGui::SameLine();
	if( ImGui::Button( "Remove" ) )
	{
		session.RemoveAnimation( current );
	}
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "Removes the selected animation with its markers" );
	}
	ImGui::EndDisabled();
}

}

void FilePanel::DrawAnimations( AppContext& context )
{
	const auto& names = context.animation->GetAnimationNames();
	SectionHeader( "Animations" );
	HintText( "The animations that have markers. Select one to edit its markers." );
	DrawAnimationList( context, names );
	// The animations of the CMF file that have no markers yet
	std::vector<std::string> available;
	for( const auto& name : names )
	{
		if( FindAnimation( context.session->GetData(), name ) == nullptr )
		{
			available.push_back( name );
		}
	}
	DrawAddAnimation( *context.session, names, available );
	DrawChangeAnimation( *context.session, available );
}

void FilePanel::DrawBlending( AppContext& context )
{
	auto& session = *context.session;
	const auto* entry = session.GetAnimation();
	if( entry == nullptr )
	{
		return;
	}
	SectionHeader( "Blending" );
	HintText( "How animation networks fade the selected animation in and out when they play it as a runtime animation without blend settings of their own. Non-looping animations fade out before their end; all animations fade out like this when they are stopped." );
	ImGui::TextUnformatted( "Blend In" );
	if( const auto settings = BlendFields( context, "blendIn", entry->blendIn ) )
	{
		session.SetBlendIn( *settings );
	}
	ImGui::TextUnformatted( "Blend Out" );
	if( const auto settings = BlendFields( context, "blendOut", entry->blendOut ) )
	{
		session.SetBlendOut( *settings );
	}
	const auto duration = context.animation->GetDuration();
	if( context.animation->GetAnimation() != nullptr && entry->blendIn.time + entry->blendOut.time > duration )
	{
		ImGui::PushStyleColor( ImGuiCol_Text, WARNING_TEXT );
		ImGui::TextWrapped( "The blend times add up to more than the length of the animation (%.3f s): played once, both are scaled down to fit it.", static_cast<double>( duration ) );
		ImGui::PopStyleColor();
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
		switch( item.kind )
		{
		case ItemKind::Marker:
			DrawMarker( context, item );
			break;
		case ItemKind::Range:
			DrawRange( context, item );
			break;
		case ItemKind::Key:
			DrawKey( context, item );
			DrawCurve( context, item.track, item.curve );
			break;
		}
		return;
	}
	if( selection.items.size() > 1 )
	{
		const auto count = [&selection]( ItemKind kind ) { return static_cast<size_t>( std::count_if( selection.items.begin(), selection.items.end(), [kind]( const ItemRef& item ) { return item.kind == kind; } ) ); };
		SectionHeader( "Selection" );
		ImGui::Text( "%zu markers, %zu ranges and %zu keys selected", count( ItemKind::Marker ), count( ItemKind::Range ), count( ItemKind::Key ) );
		HintText( "Drag them in the timeline to move them together, or use the arrow keys. Dragging a key also changes the values of the selected keys." );
		if( ImGui::Button( "Delete Selected" ) )
		{
			session.DeleteSelection();
		}
		return;
	}
	if( selection.track && selection.curve && session.GetCurve( *selection.track, *selection.curve ) != nullptr )
	{
		DrawCurve( context, *selection.track, *selection.curve );
		return;
	}
	if( selection.track && *selection.track < session.GetTracks().size() )
	{
		DrawTrack( context, *selection.track );
		return;
	}
	HintText( "Select a marker, range, key, curve or track in the timeline to edit it." );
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
	ImGui::TextDisabled( "Track: %s", context.session->GetTracks()[item.track].name.c_str() );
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
	ImGui::TextDisabled( "Track: %s", context.session->GetTracks()[item.track].name.c_str() );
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

void PropertiesPanel::DrawKey( AppContext& context, const ItemRef& item )
{
	auto& session = *context.session;
	const auto* current = session.GetKey( item );
	if( current == nullptr )
	{
		return;
	}
	auto key = *current;
	SectionHeader( "Key" );
	ImGui::PushID( "key" );
	PropertyLabel( "Time" );
	if( const auto time = TimeField( context, "##time", key.time ) )
	{
		key.time = *time;
		session.SetKey( item, key );
	}
	KeyEndWarning( context, key.time );
	PropertyLabel( "Value" );
	if( ImGui::DragFloat( "##value", &key.value, NUMBER_DRAG_SPEED ) )
	{
		session.SetKey( item, key );
	}
	TrackEdit( session );
	ImGui::Spacing();
	if( ImGui::Button( "Go to Key" ) )
	{
		context.playback->time = key.time;
	}
	ImGui::SameLine();
	if( ImGui::Button( "Delete" ) )
	{
		session.DeleteSelection();
	}
	ImGui::PopID();
}

void PropertiesPanel::DrawCurve( AppContext& context, uint32_t track, uint32_t curve )
{
	auto& session = *context.session;
	const auto* current = session.GetCurve( track, curve );
	if( current == nullptr )
	{
		return;
	}
	SectionHeader( "Curve" );
	ImGui::TextDisabled( "Track: %s", session.GetTracks()[track].name.c_str() );
	ImGui::PushID( "curve" );
	std::string name;
	PropertyLabel( "Name" );
	if( SuggestedText( m_text, "curveName", "##name", current->name, CollectCurveNames( session.GetData() ), name ) && !session.RenameCurve( track, curve, name ) )
	{
		context.SetStatus( name.empty() ? "Curves need a name" : "The animation has a curve '" + name + "' already", true );
	}
	OverrideWarning( context, current->name );
	PropertyLabel( "Interpolation" );
	auto interpolation = static_cast<int>( current->interpolation );
	if( ImGui::Combo( "##interpolation", &interpolation, INTERPOLATION_NAMES.data(), static_cast<int>( INTERPOLATION_NAMES.size() ) ) )
	{
		session.SetCurveInterpolation( track, curve, static_cast<cmf::Interpolation>( interpolation ) );
	}
	ImGui::Text( "%zu keys, %.3f at the playhead", current->keys.size(), static_cast<double>( EvaluateCurve( *current, context.playback->time ) ) );
	if( current->keys.empty() )
	{
		HintText( "Curves without keys are not saved. Double-click the lane of the curve to add a key." );
	}

	// The values the lane shows; not saved
	auto& ranges = context.curveValueRanges;
	const auto set = ranges.find( current->name );
	bool fit = set == ranges.end();
	PropertyLabel( "Lane values" );
	if( ImGui::Checkbox( "Fit the keys", &fit ) )
	{
		if( fit )
		{
			ranges.erase( current->name );
		}
		else
		{
			ranges[current->name] = GetCurveValueRange( context, *current );
		}
	}
	if( !fit )
	{
		auto& range = ranges[current->name];
		std::array<float, 2> values = { range.min, range.max };
		PropertyLabel( "Min, max" );
		if( ImGui::DragFloat2( "##range", values.data(), NUMBER_DRAG_SPEED ) && values[0] < values[1] )
		{
			range = { values[0], values[1] };
		}
	}
	ImGui::Spacing();
	if( ImGui::Button( "Add Key at Playhead" ) )
	{
		session.AddKey( track, curve, context.playback->time, EvaluateCurve( *current, context.playback->time ) );
	}
	ImGui::SameLine();
	if( ImGui::Button( "Delete Curve" ) )
	{
		session.RemoveCurve( track, curve );
	}
	HintText( "Animation networks treat the curve as a scalar curve of type Other of the animation." );
	ImGui::PopID();
}

void PropertiesPanel::DrawTrack( AppContext& context, uint32_t track )
{
	auto& session = *context.session;
	const auto& data = session.GetData();
	const auto& current = context.session->GetTracks()[track];
	SectionHeader( "Track" );
	ImGui::PushID( "track" );
	std::string name;
	PropertyLabel( "Name" );
	if( CommitText( m_text, "trackName" + std::to_string( track ), "##name", current.name, name ) )
	{
		session.RenameTrack( track, name );
	}
	ImGui::Text( "%zu markers, %zu ranges, %zu curves", current.markers.size(), current.ranges.size(), current.curves.size() );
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
	ImGui::SameLine();
	if( ImGui::Button( "Add Curve" ) )
	{
		session.AddCurve( track );
	}
	ImGui::BeginDisabled( track == 0 );
	if( ImGui::Button( "Move Up" ) )
	{
		session.MoveTrack( track, track - 1 );
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled( track + 1 >= context.session->GetTracks().size() );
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
