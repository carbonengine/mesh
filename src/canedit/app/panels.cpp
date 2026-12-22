// Copyright © 2026 CCP ehf.

#include "panels.h"

#include "blendSpaces.h"
#include "networkDialogs.h"
#include "graphCanvas.h"
#include "markerTimeline.h"
#include "nodeInfo.h"
#include "preview.h"
#include "syncGroups.h"

#include <cmf/animationmarkers.h>

#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <tuple>
#include <type_traits>

// ImGui uses C-style variadic functions for formatted text
// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)

namespace canedit
{
namespace
{

constexpr float DRAG_SPEED = 0.01f;
constexpr float DEFAULT_RANGE_MAX = 1.f;
constexpr ImVec4 ERROR_TEXT = { 1.f, 0.4f, 0.35f, 1.f };
constexpr ImVec4 WARNING_TEXT = { 1.f, 0.75f, 0.3f, 1.f };
constexpr ImVec4 HINT_TEXT = { 0.65f, 0.65f, 0.65f, 1.f };
constexpr ImVec4 OK_TEXT = { 0.5f, 0.9f, 0.5f, 1.f };
/** Height of multiline text fields, in text lines. */
constexpr float MULTILINE_LINES = 4.f;
/** Width of the category color swatch in the palette, relative to the font size. */
constexpr float SWATCH_WIDTH = 0.6f;
/** Space left next to a reference field for its buttons, in frame heights. */
constexpr float BROWSE_BUTTON_SPACE = 3.f;
constexpr float BROWSE_CLEAR_BUTTONS_SPACE = 5.f;
/** Space left next to a bone weight for its remove button, in frame heights. */
constexpr float REMOVE_BUTTON_SPACE = 1.5f;
/** Width of the value column of the parameter table relative to the name column. */
constexpr float VALUE_COLUMN_WEIGHT = 1.5f;
constexpr float HALF = 0.5f;
/** Frame padding is applied on both sides of a widget. */
constexpr float TWO_SIDES = 2.f;

/** Drag speed of integer fields, in values per pixel. */
constexpr float INTEGER_DRAG_SPEED = 0.1f;
/** Largest magnitude of integer fields: 2^24, up to which floats hold every whole number exactly. */
constexpr int MAX_INTEGER = 1 << 24;

/** Drag speed of Blend1D positions, relative to the x range of the node. */
constexpr float POSITION_DRAG_SPEED = 0.005f;
/** Width of the position column of the Blend1D animation table, relative to the font size. */
constexpr float POSITION_COLUMN_WIDTH = 6.f;
/** Width of the file column of the Blend1D animation table relative to the animation column. */
constexpr float FILE_COLUMN_WEIGHT = 2.f;
/** Drag speed of smoothing times and base times, in seconds per pixel. */
constexpr float SMOOTHING_TIME_DRAG_SPEED = 0.01f;
/** Width of the base pose column of the additive animation table, relative to the font size. */
constexpr float BASE_POSE_COLUMN_WIDTH = 9.f;
constexpr std::array<cmf::AnimationAdditiveBasePose, 2> BASE_POSES = { cmf::AnimationAdditiveBasePose::RestPose, cmf::AnimationAdditiveBasePose::AnimationFrame };
constexpr ImVec4 SELECTED_ROW = { 0.3f, 0.4f, 0.6f, 0.35f };
constexpr std::array<cmf::AnimationBlendSmoothing, 2> SMOOTHING_MODES = { cmf::AnimationBlendSmoothing::Linear, cmf::AnimationBlendSmoothing::EaseInOut };

const char* GetSmoothingLabel( cmf::AnimationBlendSmoothing smoothing )
{
	// Every smoothing mode needs a case; there is deliberately no default case
	switch( smoothing )
	{
	case cmf::AnimationBlendSmoothing::Linear:
		return "Linear";
	case cmf::AnimationBlendSmoothing::EaseInOut:
		return "Ease in/out";
	}
	return "Linear";
}

const char* GetBasePoseLabel( cmf::AnimationAdditiveBasePose basePose )
{
	// Every base pose needs a case; there is deliberately no default case
	switch( basePose )
	{
	case cmf::AnimationAdditiveBasePose::RestPose:
		return "Rest pose";
	case cmf::AnimationAdditiveBasePose::AnimationFrame:
		return "Animation frame";
	}
	return "Rest pose";
}

const char* GetAdditiveSpaceLabel( cmf::AnimationAdditiveSpace space )
{
	// Every additive space needs a case; there is deliberately no default case
	switch( space )
	{
	case cmf::AnimationAdditiveSpace::Local:
		return "Local";
	case cmf::AnimationAdditiveSpace::ModelRotation:
		return "Model space rotation";
	case cmf::AnimationAdditiveSpace::ModelTransform:
		return "Model space transform";
	}
	return "Local";
}

const char* GetAdditiveSpaceHint( cmf::AnimationAdditiveSpace space )
{
	// Every additive space needs a case; there is deliberately no default case
	switch( space )
	{
	case cmf::AnimationAdditiveSpace::Local:
		return "Differences are computed and added to the local transform of each bone.";
	case cmf::AnimationAdditiveSpace::ModelRotation:
		return "Rotation differences are computed and applied in model space, so bones keep their model space orientation when their parents change. Translations and scales are local.";
	case cmf::AnimationAdditiveSpace::ModelTransform:
		return "Rotation and translation differences are computed and applied in model space. Scales are local.";
	}
	return "";
}

constexpr std::array<cmf::AnimationAdditiveSpace, 3> ADDITIVE_SPACES = { cmf::AnimationAdditiveSpace::Local, cmf::AnimationAdditiveSpace::ModelRotation, cmf::AnimationAdditiveSpace::ModelTransform };

/** Draws the additive space of an additive node. apply sets the edited settings on the node. */
template <typename Apply>
void DrawAdditiveSpace( EditorSession& session, cmf::AnimationAdditiveSpace& space, const Apply& apply )
{
	const auto current = space;
	if( ImGui::BeginCombo( "Additive space", GetAdditiveSpaceLabel( current ) ) )
	{
		for( const auto candidate : ADDITIVE_SPACES )
		{
			if( ImGui::Selectable( GetAdditiveSpaceLabel( candidate ), candidate == current ) && candidate != current )
			{
				const ScopedEdit edit( session );
				space = candidate;
				apply();
			}
			if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
			{
				ImGui::SetTooltip( "%s", GetAdditiveSpaceHint( candidate ) );
			}
		}
		ImGui::EndCombo();
	}
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "%s", GetAdditiveSpaceHint( current ) );
	}
}

/** Draws the grid of an axis of a blend view, 0 meaning automatic. apply sets the edited grid on the node. */
template <typename Apply>
void DrawGridField( EditorSession& session, const char* label, uint32_t& cells, const Apply& apply )
{
	int value = static_cast<int>( cells );
	if( ImGui::DragInt( label, &value, INTEGER_DRAG_SPEED, 0, static_cast<int>( MAX_BLEND_GRID ), value > 0 ? "%d" : "%d (auto)", ImGuiSliderFlags_AlwaysClamp ) )
	{
		cells = static_cast<uint32_t>( std::max( value, 0 ) );
		apply();
	}
	TrackEdit( session );
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "Grid cells between the minimum and the maximum in the blend view; Ctrl snaps dragged animations to them. 0 adapts the grid to the zoom." );
	}
}

/** Returns the drag speed of positions on an axis, so that dragging across a field covers a useful part of its range. */
float GetPositionDragSpeed( float minimum, float maximum )
{
	const float range = maximum - minimum;
	return std::isfinite( range ) && range > 0.f ? range * POSITION_DRAG_SPEED : DRAG_SPEED;
}

/** Draws the options all blend space nodes share: synchronization and speed extrapolation. apply sets the edited
* settings on the node. */
template <typename Settings, typename Apply>
void DrawBlendSpaceOptions( EditorSession& session, Settings& edited, const Apply& apply, const char* extrapolateHint )
{
	if( ImGui::Checkbox( "Synchronized", &edited.synchronized ) )
	{
		const ScopedEdit edit( session );
		apply();
	}
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "Play all animations in the same phase, with a cycle length blended from their durations." );
	}
	if( ImGui::Checkbox( "Extrapolate speed", &edited.extrapolateSpeed ) )
	{
		const ScopedEdit edit( session );
		apply();
	}
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "%s", extrapolateHint );
	}
}

/** Draws the smoothing mode and time of an input of a blend space node. apply sets the edited settings on the
* node. */
template <typename Apply>
void DrawSmoothing( EditorSession& session, cmf::AnimationBlendSmoothing& mode, float& time, const Apply& apply )
{
	const auto current = mode;
	if( ImGui::BeginCombo( "Smoothing", GetSmoothingLabel( current ) ) )
	{
		for( const auto candidate : SMOOTHING_MODES )
		{
			if( ImGui::Selectable( GetSmoothingLabel( candidate ), candidate == current ) && candidate != current )
			{
				const ScopedEdit edit( session );
				mode = candidate;
				apply();
			}
		}
		ImGui::EndCombo();
	}
	// The format shows that a time of 0 turns smoothing off
	if( ImGui::DragFloat( "Smoothing time", &time, SMOOTHING_TIME_DRAG_SPEED, 0.f, std::numeric_limits<float>::max(), time > 0.f ? "%.2f s" : "%.0f s (off)" ) )
	{
		apply();
	}
	TrackEdit( session );
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "Time the value takes to cross the whole range; 0 turns smoothing off." );
	}
}

/** Returns the names of the animations of a loaded CMF file of the network. */
std::vector<std::string> GetAnimationNames( const AppContext& context, const std::string& assetPath )
{
	std::vector<std::string> names;
	if( const auto* data = context.document->GetNetwork().GetAssetData( assetPath ) )
	{
		for( const auto& animation : data->animations )
		{
			names.push_back( cmf::ToStdString( animation.name ) );
		}
	}
	return names;
}

/** Returns the duration of an animation of a loaded CMF or CAM file of the network, or nullopt if it is not loaded. An
* empty name selects the first animation. */
std::optional<float> GetAnimationDuration( const AppContext& context, const std::string& assetPath, const std::string& animationName )
{
	if( const auto* animation = context.document->GetNetwork().GetAnimation( assetPath, animationName ) )
	{
		return animation->duration;
	}
	return std::nullopt;
}

/** Returns the names of the animations a loaded CAM file has markers for, tagged as having markers; empty for other
* files. */
std::map<std::string, std::string> GetMarkedAnimationNames( const AppContext& context, const std::string& assetPath )
{
	std::map<std::string, std::string> names;
	if( const auto* markers = context.document->GetNetwork().GetAssetMarkers( assetPath ) )
	{
		for( const auto& animation : markers->animations )
		{
			names.emplace( cmf::ToStdString( animation.animationName ), "(markers)" );
		}
	}
	return names;
}

/** Returns the tag of a scalar curve name in the curve name combos: the types of the scalar curves with the name. */
const char* GetCurveTag( bool morphTarget, bool other )
{
	if( morphTarget && other )
	{
		return "(blend shape, other)";
	}
	return morphTarget ? "(blend shape)" : "(other)";
}

/** Gets the names of the scalar curves of the preview, each once and sorted, and their tags (see GetCurveTag). */
void GetCurveNames( const PreviewController& preview, std::vector<std::string>& names, std::map<std::string, std::string>& tags )
{
	const auto& curveNames = preview.GetScalarCurveNames();
	const auto& curveTypes = preview.GetScalarCurveTypes();
	std::map<std::string, std::pair<bool, bool>> found;
	for( size_t i = 0; i < curveNames.size(); ++i )
	{
		auto& [morphTarget, other] = found[curveNames[i]];
		( curveTypes[i] == cmf::AnimationChannelTargetType::MorphTarget ? morphTarget : other ) = true;
	}
	for( const auto& [name, kinds] : found )
	{
		names.push_back( name );
		tags[name] = GetCurveTag( kinds.first, kinds.second );
	}
}

/** Shows a hint in the hint color, wrapped at the edge of the window. */
void HintText( const char* text )
{
	ImGui::PushStyleColor( ImGuiCol_Text, HINT_TEXT );
	ImGui::TextWrapped( "%s", text );
	ImGui::PopStyleColor();
}

/** Shows the control for the constant of a Float input that fits its kind of value. Returns the new value when it
* changed. */
std::optional<float> InputConstantField( const char* label, cmf::AnimationValueKind kind, float value )
{
	switch( kind )
	{
	case cmf::AnimationValueKind::Boolean: {
		// Networks treat any value other than 0 as true
		bool checked = value != 0.f;
		if( ImGui::Checkbox( label, &checked ) )
		{
			return checked ? 1.f : 0.f;
		}
		return std::nullopt;
	}
	case cmf::AnimationValueKind::Integer: {
		// Networks truncate fractional values; out of range values are shown clamped
		const auto limit = static_cast<float>( MAX_INTEGER );
		int whole = std::isfinite( value ) ? static_cast<int>( std::clamp( std::trunc( value ), -limit, limit ) ) : 0;
		if( ImGui::DragInt( label, &whole, INTEGER_DRAG_SPEED, -MAX_INTEGER, MAX_INTEGER ) )
		{
			return static_cast<float>( whole );
		}
		return std::nullopt;
	}
	case cmf::AnimationValueKind::Number:
		break;
	}
	if( ImGui::DragFloat( label, &value, DRAG_SPEED ) )
	{
		return value;
	}
	return std::nullopt;
}

/** Shows a text field that applies its value when editing ends. Returns true and sets result when it does. */
bool CommitText( std::map<std::string, std::string>& texts, const std::string& key, const char* label, const std::string& current, std::string& result, bool multiline = false )
{
	auto& buffer = texts[key];
	if( ImGui::GetActiveID() != ImGui::GetID( label ) )
	{
		buffer = current;
	}
	if( multiline )
	{
		ImGui::InputTextMultiline( label, &buffer, { -1.f, ImGui::GetTextLineHeight() * MULTILINE_LINES } );
	}
	else
	{
		ImGui::InputText( label, &buffer );
	}
	if( ImGui::IsItemDeactivatedAfterEdit() && buffer != current )
	{
		result = buffer;
		return true;
	}
	return false;
}

std::string Join( const std::vector<std::string>& names )
{
	std::string result;
	for( const auto& name : names )
	{
		result += result.empty() ? name : ", " + name;
	}
	return result;
}

std::vector<std::string> SplitNames( const std::string& text )
{
	std::vector<std::string> names;
	std::stringstream stream( text );
	std::string name;
	while( std::getline( stream, name, ',' ) )
	{
		const auto first = name.find_first_not_of( " \t" );
		const auto last = name.find_last_not_of( " \t" );
		if( first != std::string::npos )
		{
			names.push_back( name.substr( first, last - first + 1 ) );
		}
	}
	return names;
}

/** Combo listing names, with an entry for an empty name; names in tags are shown with their tag. Returns true when
* the selection changed. */
bool NameCombo( const char* label, const std::string& current, const std::vector<std::string>& names, const char* emptyName, std::string& result, const std::map<std::string, std::string>& tags = {} )
{
	bool changed = false;
	const auto preview = current.empty() ? std::string( emptyName ) : current;
	if( ImGui::BeginCombo( label, preview.c_str() ) )
	{
		if( ImGui::Selectable( emptyName, current.empty() ) )
		{
			result.clear();
			changed = true;
		}
		for( const auto& name : names )
		{
			if( ImGui::Selectable( name.c_str(), name == current ) )
			{
				result = name;
				changed = true;
			}
			if( const auto tag = tags.find( name ); tag != tags.end() )
			{
				ImGui::SameLine();
				ImGui::TextDisabled( "%s", tag->second.c_str() );
			}
		}
		ImGui::EndCombo();
	}
	return changed && result != current;
}

std::vector<std::string> ToNames( const cmf::Span<cmf::String>& strings )
{
	std::vector<std::string> names;
	for( const auto& string : strings )
	{
		names.push_back( cmf::ToStdString( string ) );
	}
	return names;
}

void ReportResult( AppContext& context, const cmf::ValidationResult& result )
{
	if( !result )
	{
		context.SetStatus( result.error, true );
	}
}

/** Asks for a CMF file, or for animations also a CAM file, and returns its reference, using a prefix if the file is in a
* prefix directory. */
std::optional<std::string> BrowseReference( AppContext& context, const char* title, bool animation = false )
{
	const auto path = animation ? dialogs::OpenAnimation( title ) : dialogs::OpenCmf( title );
	if( !path )
	{
		return std::nullopt;
	}
	return context.resolver->MakeReference( std::filesystem::u8path( *path ) );
}

/** Returns the paths of the external networks referenced by the NetworkReference nodes of a network. */
std::vector<std::string> GetExternalNetworks( const cmf::can::NetworkData& data )
{
	std::vector<std::string> paths;
	for( const auto& graph : data.graphs )
	{
		for( const auto& reference : graph.networkReferenceNodes )
		{
			if( reference.assetIndex != cmf::can::NO_INDEX )
			{
				paths.push_back( cmf::ToStdString( data.assets[reference.assetIndex].path ) );
			}
		}
	}
	return paths;
}

/** Returns the network document (.cane) next to an exported network, if there is one. */
std::optional<std::filesystem::path> FindSourceDocument( AppContext& context, const std::string& reference )
{
	const auto path = context.resolver->Resolve( reference );
	if( !path )
	{
		return std::nullopt;
	}
	auto document = *path;
	document.replace_extension( Document::FILE_EXTENSION );
	std::error_code error;
	return std::filesystem::is_regular_file( document, error ) ? std::optional<std::filesystem::path>( document ) : std::nullopt;
}

void SectionHeader( const char* text )
{
	ImGui::Spacing();
	ImGui::SeparatorText( text );
}

}

// Palette

void PalettePanel::Draw( AppContext& context, GraphCanvas& canvas )
{
	auto& session = *context.session;
	const auto& graph = session.GetGraph();
	ImGui::SetNextItemWidth( -1.f );
	ImGui::InputTextWithHint( "##paletteFilter", "Search node types", &m_filter );
	std::string filter = m_filter;
	std::transform( filter.begin(), filter.end(), filter.begin(), []( char c ) { return static_cast<char>( std::tolower( static_cast<unsigned char>( c ) ) ); } );

	ImGui::BeginDisabled( !session.CanEdit() );
	ImGui::BeginChild( "##paletteList" );
	for( const auto& category : GetNodeCategories() )
	{
		bool header = false;
		for( const auto type : category.types )
		{
			const char* name = cmf::GetAnimationNodeTypeInfo( type ).name;
			std::string lower = name;
			std::transform( lower.begin(), lower.end(), lower.begin(), []( char c ) { return static_cast<char>( std::tolower( static_cast<unsigned char>( c ) ) ); } );
			if( !filter.empty() && lower.find( filter ) == std::string::npos )
			{
				continue;
			}
			if( !header )
			{
				ImGui::TextDisabled( "%s", category.name );
				header = true;
			}
			const bool allowed = CanAddNode( graph, type );
			ImGui::BeginDisabled( !allowed );
			ImGui::PushID( name );
			const auto color = ImGui::ColorConvertU32ToFloat4( category.color );
			ImGui::ColorButton( "##color", color, ImGuiColorEditFlags_NoTooltip, { ImGui::GetFontSize() * SWATCH_WIDTH, ImGui::GetFontSize() } );
			ImGui::SameLine();
			if( ImGui::Selectable( name ) )
			{
				session.AddNode( type, canvas.GetViewCenter() );
			}
			if( ImGui::BeginDragDropSource() )
			{
				const auto value = static_cast<uint32_t>( type );
				ImGui::SetDragDropPayload( NODE_TYPE_PAYLOAD, &value, sizeof( value ) );
				ImGui::Text( "%s", name );
				ImGui::EndDragDropSource();
			}
			if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled ) )
			{
				ImGui::SetTooltip( "%s%s", GetNodeDescription( type ), allowed ? "" : "\nNot available in this graph." );
			}
			ImGui::PopID();
			ImGui::EndDisabled();
		}
	}
	ImGui::EndChild();
	ImGui::EndDisabled();
}

// Blend space animations

void BlendSpaceEntriesPanel::Draw( AppContext& context )
{
	auto& session = *context.session;
	const auto node = session.GetBlendSpace();
	if( !node.IsSet() )
	{
		return;
	}
	auto& graph = session.GetGraph();
	ImGui::BeginDisabled( !session.CanEdit() );
	if( ImGui::Button( "Add Animations..." ) )
	{
		std::vector<std::string> references;
		for( const auto& path : dialogs::OpenCmfFiles( "Add Animations" ) )
		{
			references.push_back( context.resolver->MakeReference( std::filesystem::u8path( path ) ) );
		}
		session.AddBlendSpaceEntries( references );
	}
	VisitBlendSpace( graph, node, [this, &context, &graph, node]( const auto& settings ) {
		using Settings = std::decay_t<decltype( settings )>;
		ImGui::SameLine();
		if constexpr( IS_ADDITIVE_BLEND_SPACE<Settings> )
		{
			HintText( "The differences of the animations to their base poses are blended by their weights and added to the pose input." );
		}
		else if constexpr( IS_BLEND_2D_SPACE<Settings> )
		{
			HintText( "Each animation has full weight at its position and blends with the other corners of its triangles." );
		}
		else
		{
			HintText( "Each animation has full weight at its x and blends linearly with its neighbors." );
		}
		DrawTable( context, graph, node, settings );
	} );
	ImGui::EndDisabled();
}

template <typename Settings>
void BlendSpaceEntriesPanel::DrawTable( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, Settings edited )
{
	constexpr bool twoDimensional = IS_BLEND_2D_SPACE<Settings>;
	constexpr bool additive = IS_ADDITIVE_BLEND_SPACE<Settings>;
	constexpr int columns = 5 + ( twoDimensional ? 1 : 0 ) + ( additive ? 2 : 0 ); // NOLINT(cppcoreguidelines-avoid-magic-numbers,readability-magic-numbers): the columns set up below
	constexpr auto tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
	if( !ImGui::BeginTable( "blendSpaceAnimations", columns, tableFlags ) )
	{
		return;
	}
	const float positionWidth = ImGui::GetFontSize() * POSITION_COLUMN_WIDTH;
	ImGui::TableSetupScrollFreeze( 0, 1 );
	ImGui::TableSetupColumn( "##color", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight() );
	ImGui::TableSetupColumn( "File", ImGuiTableColumnFlags_WidthStretch, FILE_COLUMN_WEIGHT );
	ImGui::TableSetupColumn( "Animation", ImGuiTableColumnFlags_WidthStretch, 1.f );
	ImGui::TableSetupColumn( "x", ImGuiTableColumnFlags_WidthFixed, positionWidth );
	if constexpr( twoDimensional )
	{
		ImGui::TableSetupColumn( "y", ImGuiTableColumnFlags_WidthFixed, positionWidth );
	}
	if constexpr( additive )
	{
		ImGui::TableSetupColumn( "Base pose", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * BASE_POSE_COLUMN_WIDTH );
		ImGui::TableSetupColumn( "Base time", ImGuiTableColumnFlags_WidthFixed, positionWidth );
	}
	ImGui::TableSetupColumn( "##remove", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize( "Remove" ).x + ImGui::GetStyle().FramePadding.x * TWO_SIDES );
	ImGui::TableHeadersRow();
	std::optional<uint32_t> removed;
	for( uint32_t i = 0; i < edited.entries.size(); ++i )
	{
		if( DrawRow( context, graph, node, edited, i ) )
		{
			removed = i;
		}
	}
	ImGui::EndTable();
	if( removed )
	{
		context.session->RemoveBlendSpaceEntry( *removed );
	}
}

template <typename Settings>
bool BlendSpaceEntriesPanel::DrawRow( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, Settings& edited, uint32_t i )
{
	auto& session = *context.session;
	const auto apply = [&context, &graph, node, &edited]() { ReportResult( context, SetBlendSpaceSettings( graph, node, edited ) ); };
	auto& entry = edited.entries[i];
	ImGui::PushID( static_cast<int>( i ) );
	ImGui::TableNextRow();
	const auto selected = session.GetSelectedBlendSpaceEntry();
	if( selected && *selected == i )
	{
		ImGui::TableSetBgColor( ImGuiTableBgTarget_RowBg1, ImGui::ColorConvertFloat4ToU32( SELECTED_ROW ) );
	}
	const auto select = [&session, i]() {
		if( ImGui::IsItemActivated() )
		{
			session.SelectBlendSpaceEntry( i );
		}
	};

	ImGui::TableNextColumn();
	const auto color = ImGui::ColorConvertU32ToFloat4( GetBlendEntryColor( i ) );
	if( ImGui::ColorButton( "##color", color, ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop ) )
	{
		session.SelectBlendSpaceEntry( i );
	}

	ImGui::TableNextColumn();
	std::string reference;
	ImGui::SetNextItemWidth( -ImGui::CalcTextSize( "..." ).x - ImGui::GetStyle().FramePadding.x * TWO_SIDES - ImGui::GetStyle().ItemSpacing.x );
	if( CommitText( m_text, "file" + std::to_string( i ), "##file", entry.assetPath, reference ) )
	{
		const ScopedEdit edit( session );
		entry.assetPath = reference;
		apply();
	}
	select();
	ImGui::SameLine();
	if( ImGui::Button( "..." ) )
	{
		session.SelectBlendSpaceEntry( i );
		if( const auto browsed = BrowseReference( context, "Select Animation File", true ) )
		{
			const ScopedEdit edit( session );
			entry.assetPath = *browsed;
			entry.animationName.clear();
			apply();
		}
	}

	ImGui::TableNextColumn();
	std::string animation;
	ImGui::SetNextItemWidth( -1.f );
	if( NameCombo( "##animation", entry.animationName, GetAnimationNames( context, entry.assetPath ), "(first animation)", animation, GetMarkedAnimationNames( context, entry.assetPath ) ) )
	{
		const ScopedEdit edit( session );
		entry.animationName = animation;
		apply();
	}
	select();

	ImGui::TableNextColumn();
	ImGui::SetNextItemWidth( -1.f );
	if( ImGui::DragFloat( "##x", &entry.x, GetPositionDragSpeed( edited.minX, edited.maxX ) ) )
	{
		apply();
	}
	TrackEdit( session );
	select();
	if constexpr( IS_BLEND_2D_SPACE<Settings> )
	{
		ImGui::TableNextColumn();
		ImGui::SetNextItemWidth( -1.f );
		if( ImGui::DragFloat( "##y", &entry.y, GetPositionDragSpeed( edited.minY, edited.maxY ) ) )
		{
			apply();
		}
		TrackEdit( session );
		select();
	}
	if constexpr( IS_ADDITIVE_BLEND_SPACE<Settings> )
	{
		DrawBaseColumns( context, entry, apply );
		select();
	}

	ImGui::TableNextColumn();
	const bool remove = ImGui::Button( "Remove" );
	ImGui::PopID();
	return remove;
}

template <typename Entry, typename Apply>
void BlendSpaceEntriesPanel::DrawBaseColumns( AppContext& context, Entry& entry, const Apply& apply )
{
	auto& session = *context.session;
	ImGui::TableNextColumn();
	ImGui::SetNextItemWidth( -1.f );
	if( ImGui::BeginCombo( "##basePose", GetBasePoseLabel( entry.basePose ) ) )
	{
		for( const auto candidate : BASE_POSES )
		{
			if( ImGui::Selectable( GetBasePoseLabel( candidate ), candidate == entry.basePose ) && candidate != entry.basePose )
			{
				const ScopedEdit edit( session );
				entry.basePose = candidate;
				apply();
			}
		}
		ImGui::EndCombo();
	}
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "The pose the animation is relative to: the rest pose of the skeleton, or the frame of the animation at the base time." );
	}

	// The base time is only used by animation frame base poses; its range is the animation once it is loaded
	ImGui::TableNextColumn();
	ImGui::SetNextItemWidth( -1.f );
	ImGui::BeginDisabled( entry.basePose != cmf::AnimationAdditiveBasePose::AnimationFrame );
	const auto duration = GetAnimationDuration( context, entry.assetPath, entry.animationName );
	if( ImGui::DragFloat( "##baseTime", &entry.baseTime, SMOOTHING_TIME_DRAG_SPEED, 0.f, duration.value_or( std::numeric_limits<float>::max() ), "%.3f s" ) )
	{
		apply();
	}
	TrackEdit( session );
	ImGui::EndDisabled();
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled ) )
	{
		ImGui::SetTooltip( "Time in seconds of the frame of the animation used as its base pose." );
	}
}

// Properties

void PropertiesPanel::Draw( AppContext& context )
{
	auto& session = *context.session;
	if( const auto signal = session.GetSelectedSignal() )
	{
		DrawSignal( context, *signal );
		return;
	}
	auto& graph = session.GetGraph();
	const auto stateMachine = session.GetStateMachine();
	if( stateMachine.IsSet() )
	{
		DrawStateMachineView( context, graph, stateMachine );
		return;
	}
	const auto blend = session.GetBlendSpace();
	if( blend.IsSet() )
	{
		DrawNode( context, graph, blend );
		HintText( "Drag the markers below the graph to move the animations. Edit the files and animations in the table." );
		return;
	}
	const auto& selection = session.GetSelection();
	if( selection.size() == 1 && graph.IsValid( selection.front() ) )
	{
		DrawNode( context, graph, selection.front() );
	}
	else if( selection.size() > 1 )
	{
		ImGui::Text( "%zu nodes selected", selection.size() );
	}
	else
	{
		DrawNetwork( context );
	}
}

void PropertiesPanel::DrawNetwork( AppContext& context )
{
	auto& session = *context.session;
	auto& document = *context.document;
	auto& network = document.GetNetwork();

	SectionHeader( "Skeleton" );
	if( document.IsLocked() )
	{
		ImGui::TextColored( ERROR_TEXT, "%s", "The skeleton is missing. Fix the reference to edit the network." );
	}
	std::string reference;
	ImGui::SetNextItemWidth( -ImGui::GetFrameHeight() * BROWSE_BUTTON_SPACE );
	if( CommitText( m_text, "skeleton", "##skeleton", network.GetSkeletonPath(), reference ) )
	{
		const ScopedEdit edit( session );
		network.SetSkeleton( reference, network.GetSkeletonName() );
	}
	ImGui::SameLine();
	if( ImGui::Button( "Browse##skeleton" ) )
	{
		if( const auto browsed = BrowseReference( context, "Select Skeleton File" ) )
		{
			const ScopedEdit edit( session );
			network.SetSkeleton( *browsed, "" );
		}
	}
	std::vector<std::string> skeletons;
	if( const auto* data = network.GetAssetData( network.GetSkeletonPath() ) )
	{
		for( const auto& skeleton : data->skeletons )
		{
			skeletons.push_back( cmf::ToStdString( skeleton.name ) );
		}
	}
	std::string name;
	ImGui::SetNextItemWidth( -1.f );
	if( NameCombo( "##skeletonName", network.GetSkeletonName(), skeletons, "(first skeleton)", name ) )
	{
		const ScopedEdit edit( session );
		network.SetSkeleton( network.GetSkeletonPath(), name );
	}

	DrawPreviewMeshes( context );

	SectionHeader( "Network" );
	ImGui::Text( "%zu parameters", network.GetParameters().size() );
	ImGui::Text( "%zu nodes in this graph", session.GetGraph().GetNodes().size() );
	HintText( "Select a node to edit it." );
}

void PropertiesPanel::DrawPreviewMeshes( AppContext& context )
{
	auto& document = *context.document;
	SectionHeader( "Preview Meshes" );
	HintText( "Meshes shown together in the preview, stored in the document." );
	// Edits apply to a copy, so that the list isn't changed while it is drawn
	auto meshes = document.GetPreviewMeshes();
	bool meshesChanged = false;
	std::string reference;
	for( size_t i = 0; i < meshes.size(); ++i )
	{
		ImGui::PushID( static_cast<int>( i ) );
		ImGui::SetNextItemWidth( -ImGui::GetFrameHeight() * BROWSE_CLEAR_BUTTONS_SPACE );
		if( CommitText( m_text, "previewMesh" + std::to_string( i ), "##previewMesh", meshes[i], reference ) )
		{
			meshes[i] = reference;
			meshesChanged = true;
		}
		ImGui::SameLine();
		if( ImGui::Button( "Browse" ) )
		{
			if( const auto browsed = BrowseReference( context, "Select Preview Mesh" ) )
			{
				meshes[i] = *browsed;
				meshesChanged = true;
			}
		}
		ImGui::SameLine();
		if( ImGui::Button( "Remove" ) )
		{
			meshes[i].clear(); // Empty references are dropped from the list
			meshesChanged = true;
		}
		ImGui::PopID();
	}
	if( meshes.empty() )
	{
		HintText( "None: the preview shows the skeleton file." );
	}
	if( ImGui::Button( "Add Mesh..." ) )
	{
		if( const auto browsed = BrowseReference( context, "Add Preview Mesh" ) )
		{
			meshes.push_back( *browsed );
			meshesChanged = true;
		}
	}
	if( meshesChanged )
	{
		const ScopedEdit edit( *context.session );
		document.SetPreviewMeshes( std::move( meshes ) );
	}
}

void PropertiesPanel::DrawNode( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node )
{
	auto& session = *context.session;
	if( !( node == m_shownNode ) )
	{
		m_shownNode = node;
		m_expressionError.clear();
		m_rejectedExpression.reset();
		m_rejectedInputs.reset();
	}
	const auto* data = graph.GetNode( node );
	const auto info = cmf::GetAnimationNodeTypeInfo( data->type );
	ImGui::TextColored( ImGui::ColorConvertU32ToFloat4( GetNodeColor( data->type ) ), "%s", info.name );
	ImGui::TextWrapped( "%s", GetNodeDescription( data->type ) );

	ImGui::BeginDisabled( !session.CanEdit() );
	SectionHeader( "Node" );
	std::string name;
	ImGui::SetNextItemWidth( -ImGui::CalcTextSize( "Name" ).x - ImGui::GetStyle().ItemInnerSpacing.x );
	if( CommitText( m_text, "name", "Name", data->name, name ) )
	{
		const ScopedEdit edit( session );
		ReportResult( context, graph.SetNodeName( node, name ) );
	}
	ImGui::EndDisabled();
	const char* openLabel = "Open State Machine";
	if( graph.GetSubgraph( node ) != nullptr )
	{
		openLabel = "Open Subgraph";
	}
	else if( IsBlendSpace( graph, node ) )
	{
		openLabel = "Edit Animations";
	}
	if( session.CanEnter( node ) && ImGui::Button( openLabel ) )
	{
		session.EnterSubgraph( node );
		return;
	}
	ImGui::BeginDisabled( !session.CanEdit() );

	DrawSettings( context, graph, node );
	DrawInputConstants( context, graph, node );

	if( !context.document->IsNodeUsed( graph, node ) )
	{
		ImGui::Spacing();
		HintText( UNUSED_NODE_HINT );
		ImGui::EndDisabled();
		return;
	}
	const auto issues = DiagnoseNode( graph, node );
	if( !issues.errors.empty() || !issues.warnings.empty() )
	{
		SectionHeader( "Problems" );
		for( const auto& error : issues.errors )
		{
			ImGui::TextColored( ERROR_TEXT, "%s", error.c_str() );
		}
		for( const auto& warning : issues.warnings )
		{
			ImGui::TextColored( WARNING_TEXT, "%s", warning.c_str() );
		}
	}
	ImGui::EndDisabled();
}

void PropertiesPanel::DrawSettings( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node )
{
	const auto& settings = graph.GetNode( node )->settings;
	if( std::holds_alternative<std::monostate>( settings ) )
	{
		return;
	}
	SectionHeader( "Settings" );
	if( const auto* interfaceSettings = std::get_if<cmf::AnimationInterfaceSettings>( &settings ) )
	{
		DrawInterface( context, graph, node, *interfaceSettings );
	}
	else if( const auto* parameter = std::get_if<cmf::AnimationParameterSettings>( &settings ) )
	{
		DrawParameter( context, graph, node, *parameter );
	}
	else if( const auto* sample = std::get_if<cmf::AnimationSampleSettings>( &settings ) )
	{
		DrawSample( context, graph, node, *sample );
	}
	else if( const auto* switchSettings = std::get_if<cmf::AnimationSwitchSettings>( &settings ) )
	{
		DrawSwitch( context, graph, node, *switchSettings );
	}
	else if( const auto* random = std::get_if<cmf::AnimationRandomSwitchSettings>( &settings ) )
	{
		DrawRandomSwitch( context, graph, node, *random );
	}
	else if( const auto* additive = std::get_if<cmf::AnimationAdditiveBlendSettings>( &settings ) )
	{
		DrawAdditiveBlend( context, graph, node, *additive );
	}
	else if( const auto* mask = std::get_if<cmf::AnimationNamedBoneWeightsSettings>( &settings ) )
	{
		DrawBoneMask( context, graph, node, *mask );
	}
	else if( const auto* weights = std::get_if<cmf::AnimationBoneWeightsSettings>( &settings ) )
	{
		DrawBoneWeights( context, graph, node, *weights );
	}
	else if( const auto* expression = std::get_if<cmf::AnimationExpressionSettings>( &settings ) )
	{
		DrawExpression( context, graph, node, *expression );
	}
	else if( const auto* stateMachine = std::get_if<cmf::AnimationStateMachineSettings>( &settings ) )
	{
		DrawStateMachine( context, graph, node, *stateMachine );
	}
	else if( const auto* reference = std::get_if<cmf::AnimationNetworkReferenceSettings>( &settings ) )
	{
		DrawNetworkReference( context, graph, node, *reference );
	}
	else if( const auto* runtime = std::get_if<cmf::AnimationRuntimeAnimationSettings>( &settings ) )
	{
		DrawRuntimeAnimation( context, graph, node, *runtime );
	}
	else
	{
		VisitBlendSpace( graph, node, [this, &context, &graph, node]( const auto& blend ) {
			if constexpr( IS_BLEND_2D_SPACE<std::decay_t<decltype( blend )>> )
			{
				DrawBlend2D( context, graph, node, blend );
			}
			else
			{
				DrawBlend1D( context, graph, node, blend );
			}
		} );
	}
}

template <typename Settings>
void PropertiesPanel::DrawBlend1D( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const Settings& settings )
{
	auto& session = *context.session;
	auto edited = settings;
	const auto apply = [&context, &graph, node, &edited]() { ReportResult( context, SetBlendSpaceSettings( graph, node, edited ) ); };
	const auto count = settings.entries.size();
	ImGui::Text( "%zu %s", count, count == 1 ? "animation" : "animations" );

	std::string name;
	if( CommitText( m_text, "blend1DInput", "X input name", settings.inputName, name ) )
	{
		const ScopedEdit edit( session );
		edited.inputName = name;
		apply();
	}
	const float speed = GetPositionDragSpeed( settings.minX, settings.maxX );
	if( ImGui::DragFloat( "Min x", &edited.minX, speed ) )
	{
		apply();
	}
	TrackEdit( session );
	if( ImGui::DragFloat( "Max x", &edited.maxX, speed ) )
	{
		apply();
	}
	TrackEdit( session );
	auto grid = context.document->GetBlendGrid( graph, node );
	DrawGridField( session, "Grid x", grid.x, [&context, &graph, node, &grid]() { context.document->SetBlendGrid( graph, node, grid ); } );
	DrawBlendSpaceOptions( session, edited, apply, "Above the maximum x, play faster by x / max x; below the minimum x, by x / min x." );
	DrawSmoothing( session, edited.smoothing, edited.smoothingTime, apply );
	if constexpr( IS_ADDITIVE_BLEND_SPACE<Settings> )
	{
		DrawAdditiveSpace( session, edited.additiveSpace, apply );
	}
}

template <typename Settings>
void PropertiesPanel::DrawBlend2D( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const Settings& settings )
{
	auto& session = *context.session;
	auto edited = settings;
	const auto apply = [&context, &graph, node, &edited]() { ReportResult( context, SetBlendSpaceSettings( graph, node, edited ) ); };
	const auto count = settings.entries.size();
	ImGui::Text( "%zu %s", count, count == 1 ? "animation" : "animations" );

	DrawBlendSpaceOptions( session, edited, apply, "Each axis outside its range changes the speed like the x of a Blend1D node; the factors multiply." );
	if constexpr( IS_ADDITIVE_BLEND_SPACE<Settings> )
	{
		DrawAdditiveSpace( session, edited.additiveSpace, apply );
	}
	auto grid = context.document->GetBlendGrid( graph, node );
	const auto applyGrid = [&context, &graph, node, &grid]() { context.document->SetBlendGrid( graph, node, grid ); };
	DrawBlend2DAxis( session, false, settings, edited, grid, apply, applyGrid );
	DrawBlend2DAxis( session, true, settings, edited, grid, apply, applyGrid );
}

template <typename Settings>
void PropertiesPanel::DrawBlend2DAxis( EditorSession& session, bool yAxis, const Settings& settings, Settings& edited, BlendGrid& grid, const std::function<void()>& apply, const std::function<void()>& applyGrid )
{
	ImGui::PushID( yAxis ? "y" : "x" );
	ImGui::SeparatorText( yAxis ? "Y axis" : "X axis" );
	std::string name;
	if( CommitText( m_text, yAxis ? "blend2DInputY" : "blend2DInputX", "Input name", yAxis ? settings.inputNameY : settings.inputNameX, name ) )
	{
		const ScopedEdit edit( session );
		( yAxis ? edited.inputNameY : edited.inputNameX ) = name;
		apply();
	}
	const float speed = yAxis ? GetPositionDragSpeed( settings.minY, settings.maxY ) : GetPositionDragSpeed( settings.minX, settings.maxX );
	for( const auto& [label, value] : { std::pair{ "Min", yAxis ? &edited.minY : &edited.minX }, std::pair{ "Max", yAxis ? &edited.maxY : &edited.maxX } } )
	{
		if( ImGui::DragFloat( label, value, speed ) )
		{
			apply();
		}
		TrackEdit( session );
		if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
		{
			ImGui::SetTooltip( "The positions are scaled by the ranges before they are triangulated, so the ranges change the blend." );
		}
	}
	DrawGridField( session, "Grid", yAxis ? grid.y : grid.x, applyGrid );
	DrawSmoothing( session, yAxis ? edited.smoothingY : edited.smoothingX, yAxis ? edited.smoothingTimeY : edited.smoothingTimeX, apply );
	ImGui::PopID();
}

void PropertiesPanel::DrawNetworkReference( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationNetworkReferenceSettings& settings )
{
	auto& session = *context.session;
	// A new network gets inputs for its parameters; the inputs of a network that isn't loaded are kept
	const auto setNetwork = [&context, &graph, node]( const std::string& reference ) {
		ReportResult( context, graph.SetNetworkReference( node, reference ) );
		if( graph.GetNetwork().GetReferencedNetwork( reference ) != nullptr )
		{
			ReportResult( context, graph.RefreshReferenceInputs( node ) );
		}
	};
	ImGui::TextUnformatted( "Network file" );
	std::string reference;
	ImGui::SetNextItemWidth( -ImGui::GetFrameHeight() * BROWSE_BUTTON_SPACE );
	if( CommitText( m_text, "network", "##network", settings.networkPath, reference ) )
	{
		const ScopedEdit edit( session );
		setNetwork( reference );
	}
	ImGui::SameLine();
	if( ImGui::Button( "Browse" ) )
	{
		if( const auto path = dialogs::OpenCan( "Select Network File" ) )
		{
			const ScopedEdit edit( session );
			setNetwork( context.resolver->MakeReference( std::filesystem::u8path( *path ) ) );
		}
	}
	if( const auto* error = context.loader->GetError( settings.networkPath ) )
	{
		ImGui::TextColored( ERROR_TEXT, "%s", error->c_str() );
	}
	const auto* network = graph.GetNetwork().GetReferencedNetwork( settings.networkPath );
	ImGui::BeginDisabled( network == nullptr );
	if( ImGui::Button( "Refresh Inputs" ) )
	{
		const ScopedEdit edit( session );
		ReportResult( context, graph.RefreshReferenceInputs( node ) );
	}
	ImGui::EndDisabled();
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) )
	{
		ImGui::SetTooltip( "Matches the inputs to the parameters of the network. Edges, constants and overrides are kept by name." );
	}
	if( const auto source = FindSourceDocument( context, settings.networkPath ) )
	{
		ImGui::SameLine();
		// Opening a document doesn't edit this one, so it is available in read-only views too
		ImGui::EndDisabled();
		if( ImGui::Button( "Open Source Document" ) )
		{
			context.openRequest = source->u8string();
		}
		ImGui::BeginDisabled( !session.CanEdit() );
	}

	if( settings.inputs.empty() )
	{
		return;
	}
	ImGui::Spacing();
	HintText( "Inputs that are not connected or overridden use the default value of the parameter." );
	for( uint32_t socket = 0; socket < settings.inputs.size(); ++socket )
	{
		const auto& input = settings.inputs[socket];
		ImGui::PushID( static_cast<int>( socket ) );
		bool overridden = input.overridden;
		const auto label = "Override " + input.name;
		if( ImGui::Checkbox( label.c_str(), &overridden ) )
		{
			const ScopedEdit edit( session );
			ReportResult( context, graph.SetReferenceInputOverridden( { node, socket }, overridden ) );
		}
		if( !overridden && network != nullptr )
		{
			const auto& parameters = network->parameters;
			const auto* parameter = std::find_if( parameters.begin(), parameters.end(), [&input]( const cmf::can::Parameter& candidate ) { return cmf::ToStdString( candidate.name ) == input.name; } );
			if( parameter != parameters.end() )
			{
				ImGui::SameLine();
				ImGui::TextDisabled( "(default %g)", static_cast<double>( parameter->defaultValue ) );
			}
		}
		ImGui::PopID();
	}
}

void PropertiesPanel::DrawStateMachine( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationStateMachineSettings& settings )
{
	auto& session = *context.session;
	ImGui::Text( "%zu states, %zu transitions", settings.stateNames.size(), settings.transitions.size() );
	const auto start = GetStateTitle( settings, settings.startState );
	if( ImGui::BeginCombo( "Start state", settings.stateNames.empty() ? "<no states>" : start.c_str() ) )
	{
		for( uint32_t state = 0; state < settings.stateNames.size(); ++state )
		{
			ImGui::PushID( static_cast<int>( state ) );
			if( ImGui::Selectable( GetStateTitle( settings, state ).c_str(), state == settings.startState ) && state != settings.startState )
			{
				const ScopedEdit edit( session );
				ReportResult( context, graph.SetStartState( node, state ) );
			}
			ImGui::PopID();
		}
		ImGui::EndCombo();
	}
	bool resume = settings.resumeOnActivate;
	if( ImGui::Checkbox( "Resume on activate", &resume ) )
	{
		const ScopedEdit edit( session );
		ReportResult( context, graph.SetResumeOnActivate( node, resume ) );
	}
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "When the state machine contributes to the pose again after it didn't, continue in the state it was in instead of restarting from the start state." );
	}
}

void PropertiesPanel::DrawStateMachineView( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node )
{
	auto& session = *context.session;
	const auto& settings = *graph.GetSettings<cmf::AnimationStateMachineSettings>( node );
	const auto& selectedStates = session.GetSelectedStates();
	if( const auto& transition = session.GetSelectedTransition(); transition && *transition < settings.transitions.size() )
	{
		DrawTransition( context, graph, node, *transition );
	}
	else if( selectedStates.size() == 1 )
	{
		DrawState( context, graph, node, selectedStates.front() );
	}
	else if( selectedStates.size() > 1 )
	{
		ImGui::Text( "%zu states selected", selectedStates.size() );
	}
	else
	{
		DrawNode( context, graph, node );
		HintText( "Select a state or a transition to edit it. Drag from the edge of a state to another state to add a transition." );
	}
}

void PropertiesPanel::DrawState( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, uint32_t state )
{
	auto& session = *context.session;
	const auto& settings = *graph.GetSettings<cmf::AnimationStateMachineSettings>( node );
	ImGui::TextColored( ImGui::ColorConvertU32ToFloat4( GetNodeColor( cmf::AnimationNodeType::StateMachine ) ), "State" );
	ImGui::TextWrapped( "A state of the state machine. Its graph computes the pose while the state is active." );

	ImGui::BeginDisabled( !session.CanEdit() );
	SectionHeader( "State" );
	std::string name;
	ImGui::SetNextItemWidth( -ImGui::CalcTextSize( "Name" ).x - ImGui::GetStyle().ItemInnerSpacing.x );
	if( CommitText( m_text, "stateName" + std::to_string( state ), "Name", settings.stateNames[state], name ) )
	{
		const ScopedEdit edit( session );
		ReportResult( context, graph.SetStateName( node, state, name ) );
	}
	if( state == settings.startState )
	{
		ImGui::TextColored( OK_TEXT, "This is the start state." );
	}
	else if( ImGui::Button( "Set as Start State" ) )
	{
		session.SetStartState( state );
	}
	ImGui::EndDisabled();
	if( ImGui::Button( "Open State" ) )
	{
		session.EnterState( state );
		return;
	}

	SectionHeader( "Transitions" );
	bool any = false;
	for( uint32_t i = 0; i < settings.transitions.size(); ++i )
	{
		const auto& transition = settings.transitions[i];
		if( transition.fromState != state )
		{
			continue;
		}
		any = true;
		ImGui::PushID( static_cast<int>( i ) );
		const auto label = "to " + GetStateTitle( settings, transition.toState ) + ": " + GetTransitionSummary( graph.GetNetwork(), transition );
		if( ImGui::Selectable( label.c_str() ) )
		{
			session.SelectTransition( i );
		}
		ImGui::PopID();
	}
	if( !any )
	{
		HintText( "None. Drag from the edge of the state to another state to add one." );
	}

	// Problems of the states of an unused StateMachine node are not reported; the node panel explains why
	const auto errors = context.document->IsNodeUsed( graph, node ) ? DiagnoseState( graph, node, state ) : std::vector<std::string>{};
	if( !errors.empty() )
	{
		SectionHeader( "Problems" );
		for( const auto& error : errors )
		{
			ImGui::TextColored( ERROR_TEXT, "%s", error.c_str() );
		}
	}
}

void PropertiesPanel::DrawTransition( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, uint32_t index )
{
	auto& session = *context.session;
	const auto& settings = *graph.GetSettings<cmf::AnimationStateMachineSettings>( node );
	auto transition = settings.transitions[index];
	ImGui::TextColored( ImGui::ColorConvertU32ToFloat4( GetNodeColor( cmf::AnimationNodeType::StateMachine ) ), "Transition" );
	ImGui::TextWrapped( "%s to %s", GetStateTitle( settings, transition.fromState ).c_str(), GetStateTitle( settings, transition.toState ).c_str() );

	ImGui::BeginDisabled( !session.CanEdit() );
	SectionHeader( "Condition" );
	const auto apply = [&]( const cmf::AnimationTransition& changed ) { ReportResult( context, graph.SetTransition( node, index, changed ) ); };
	constexpr std::array<const char*, 4> conditionNames = { "Expression", "Animation finished", "Timeout", "Signal" };
	const auto conditionIndex = static_cast<size_t>( transition.condition );
	if( ImGui::BeginCombo( "Condition", conditionNames.at( conditionIndex ) ) )
	{
		for( size_t i = 0; i < conditionNames.size(); ++i )
		{
			if( ImGui::Selectable( conditionNames.at( i ), i == conditionIndex ) && i != conditionIndex )
			{
				const ScopedEdit edit( session );
				transition.condition = static_cast<cmf::AnimationTransitionCondition>( i );
				apply( transition );
			}
		}
		ImGui::EndCombo();
	}
	switch( transition.condition )
	{
	case cmf::AnimationTransitionCondition::Expression: {
		ImGui::TextUnformatted( "Expression" );
		std::string expression;
		if( CommitText( m_text, "transitionExpression" + std::to_string( index ), "##transitionExpression", transition.expression, expression, true ) )
		{
			const ScopedEdit edit( session );
			transition.expression = expression;
			apply( transition );
		}
		HintText( "Taken when the expression is not 0. Use parameter names, stateTime, the seconds spent in the state, and networkTime, the seconds since the network started." );
		break;
	}
	case cmf::AnimationTransitionCondition::AnimationFinished:
		HintText( "Taken when the animation of the state ends. Only states whose Output is connected directly to an AnimationSample that doesn't loop finish." );
		break;
	case cmf::AnimationTransitionCondition::Timeout:
		if( ImGui::DragFloat( "Timeout (s)", &transition.timeout, DRAG_SPEED, 0.f, std::numeric_limits<float>::max() ) )
		{
			apply( transition );
		}
		TrackEdit( session );
		break;
	case cmf::AnimationTransitionCondition::Signal:
		DrawSignalCondition( context, transition, index, apply );
		break;
	}

	SectionHeader( "Blend" );
	if( ImGui::DragFloat( "Duration (s)", &transition.duration, DRAG_SPEED, 0.f, std::numeric_limits<float>::max() ) )
	{
		apply( transition );
	}
	TrackEdit( session );
	HintText( "Time over which the previous state fades out; 0 switches immediately." );

	ImGui::Spacing();
	if( ImGui::Button( "Delete Transition" ) )
	{
		session.DeleteSelection();
	}
	ImGui::EndDisabled();

	if( !context.document->IsNodeUsed( graph, node ) )
	{
		return;
	}
	if( const auto error = DiagnoseTransition( graph, node, settings.transitions[index] ) )
	{
		SectionHeader( "Problems" );
		ImGui::TextColored( ERROR_TEXT, "%s", error->c_str() );
	}
}

void PropertiesPanel::DrawSignal( AppContext& context, uint32_t index )
{
	auto& session = *context.session;
	auto& network = context.document->GetNetwork();
	// Copy: editing the signal may reallocate the list
	const auto signal = network.GetSignals()[index];
	const auto apply = [&context, &network, index]( const cmf::AnimationSignal& changed ) { ReportResult( context, network.SetSignal( index, changed ) ); };

	ImGui::BeginDisabled( !session.CanEdit() );
	SectionHeader( "Signal" );
	std::string text;
	if( CommitText( m_text, "signalName", "Name", signal.name, text ) )
	{
		const ScopedEdit edit( session );
		auto changed = signal;
		changed.name = text;
		apply( changed );
	}
	if( CommitText( m_text, "signalArguments", "Arguments", Join( signal.argumentNames ), text ) )
	{
		const ScopedEdit edit( session );
		auto changed = signal;
		changed.argumentNames = SplitNames( text );
		apply( changed );
	}
	HintText( "Up to 3 comma separated names of float arguments. The code that triggers the signal passes their values; the actions and the guards of transitions use them by name." );
	for( const auto& argument : signal.argumentNames )
	{
		if( network.FindParameter( argument ) != cmf::AnimationNetworkBuilder::INVALID_PARAMETER )
		{
			ImGui::TextColored( WARNING_TEXT, "Argument '%s' hides the parameter with the same name.", argument.c_str() );
		}
		else if( argument == "networkTime" || argument == "stateTime" )
		{
			ImGui::TextColored( WARNING_TEXT, "Argument '%s' hides the built-in variable.", argument.c_str() );
		}
	}

	SectionHeader( "Actions" );
	DrawSignalActions( context, signal, apply );

	ImGui::Spacing();
	if( ImGui::Button( "Delete Signal" ) )
	{
		session.RemoveSignal( index );
	}
	ImGui::EndDisabled();
}

namespace
{

// Draws the up, down and remove buttons of action i of count actions, and sets the action to move up or remove
void DrawActionButtons( size_t i, size_t count, std::optional<size_t>& movedUp, std::optional<size_t>& removed )
{
	ImGui::SameLine();
	ImGui::BeginDisabled( i == 0 );
	if( ImGui::ArrowButton( "##up", ImGuiDir_Up ) )
	{
		movedUp = i;
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled( i + 1 == count );
	if( ImGui::ArrowButton( "##down", ImGuiDir_Down ) )
	{
		movedUp = i + 1;
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	if( ImGui::SmallButton( "Remove" ) )
	{
		removed = i;
	}
}

// Draws the problems of an action of a signal
void DrawActionProblems( const cmf::AnimationNetworkBuilder& network, const cmf::AnimationSignal& signal, const cmf::AnimationSignalAction& action )
{
	if( action.parameterIndex >= network.GetParameters().size() )
	{
		ImGui::TextColored( ERROR_TEXT, "No parameter is set" );
	}
	if( action.expression.empty() )
	{
		ImGui::TextColored( ERROR_TEXT, "No value is set" );
	}
	else if( const auto result = network.ValidateSignalExpression( signal.argumentNames, action.expression ); !result )
	{
		ImGui::TextColored( ERROR_TEXT, "%s", result.error.c_str() );
	}
}

}

void PropertiesPanel::DrawSignalActions( AppContext& context, const cmf::AnimationSignal& signal, const std::function<void( const cmf::AnimationSignal& )>& apply )
{
	auto& session = *context.session;
	const auto& network = context.document->GetNetwork();
	const auto& parameters = network.GetParameters();
	std::string text;
	std::vector<std::string> parameterNames;
	parameterNames.reserve( parameters.size() );
	for( const auto& parameter : parameters )
	{
		parameterNames.push_back( parameter.name );
	}
	std::optional<size_t> removed;
	std::optional<size_t> movedUp;
	for( size_t i = 0; i < signal.actions.size(); ++i )
	{
		const auto& action = signal.actions[i];
		ImGui::PushID( static_cast<int>( i ) );
		ImGui::Text( "%zu. Set parameter", i + 1 );
		DrawActionButtons( i, signal.actions.size(), movedUp, removed );
		const auto current = action.parameterIndex < parameters.size() ? parameters[action.parameterIndex].name : std::string();
		std::string selected;
		if( NameCombo( "Parameter", current, parameterNames, "<none>", selected ) )
		{
			const ScopedEdit edit( session );
			auto changed = signal;
			changed.actions[i].parameterIndex = selected.empty() ? cmf::can::NO_INDEX : network.FindParameter( selected );
			apply( changed );
		}
		if( CommitText( m_text, "actionValue" + std::to_string( i ), "Value", action.expression, text ) )
		{
			const ScopedEdit edit( session );
			auto changed = signal;
			changed.actions[i].expression = text;
			apply( changed );
		}
		DrawActionProblems( network, signal, action );
		ImGui::Spacing();
		ImGui::PopID();
	}
	if( removed || movedUp )
	{
		const ScopedEdit edit( session );
		auto changed = signal;
		if( removed )
		{
			changed.actions.erase( changed.actions.begin() + static_cast<std::ptrdiff_t>( *removed ) );
		}
		else
		{
			std::swap( changed.actions[*movedUp - 1], changed.actions[*movedUp] );
		}
		apply( changed );
	}
	if( ImGui::Button( "Add Action" ) )
	{
		const ScopedEdit edit( session );
		auto changed = signal;
		cmf::AnimationSignalAction action;
		action.parameterIndex = parameters.empty() ? cmf::can::NO_INDEX : 0;
		action.expression = "0";
		changed.actions.push_back( action );
		apply( changed );
	}
	HintText( "When the signal is triggered, its actions run in order. Set parameter sets a parameter to the value of an expression over the parameters, networkTime and the arguments, clamped to the range of the parameter. Use a number for a constant value." );
}

void PropertiesPanel::DrawSignalCondition( AppContext& context, cmf::AnimationTransition transition, uint32_t index, const std::function<void( const cmf::AnimationTransition& )>& apply )
{
	auto& session = *context.session;
	const auto& signals = context.document->GetNetwork().GetSignals();
	std::vector<std::string> names;
	names.reserve( signals.size() );
	for( const auto& signal : signals )
	{
		names.push_back( signal.name );
	}
	const auto* current = transition.signal < signals.size() ? &signals[transition.signal] : nullptr;
	std::string selected;
	if( NameCombo( "Signal", current ? current->name : std::string(), names, "<none>", selected ) )
	{
		const ScopedEdit edit( session );
		transition.signal = selected.empty() ? cmf::can::NO_INDEX : static_cast<uint32_t>( std::find( names.begin(), names.end(), selected ) - names.begin() );
		apply( transition );
	}
	ImGui::TextUnformatted( "Guard (optional)" );
	std::string guard;
	if( CommitText( m_text, "transitionGuard" + std::to_string( index ), "##transitionGuard", transition.expression, guard, true ) )
	{
		const ScopedEdit edit( session );
		transition.expression = guard;
		apply( transition );
	}
	std::string hint = "Taken in the update after the signal is triggered, if the guard is empty or not 0. The guard can use parameter names, stateTime, networkTime";
	hint += current && !current->argumentNames.empty() ? " and the arguments of the signal: " + Join( current->argumentNames ) + "." : ".";
	HintText( hint.c_str() );
	if( signals.empty() )
	{
		HintText( "Add signals in the Signals panel." );
	}
}

void PropertiesPanel::DrawInterface( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationInterfaceSettings& settings )
{
	auto& session = *context.session;
	std::string socketName;
	if( CommitText( m_text, "socketName", "Socket name", settings.name, socketName ) )
	{
		const ScopedEdit edit( session );
		ReportResult( context, graph.SetInterfaceSocket( node, socketName, settings.type ) );
	}
	const bool rootOutput = !graph.HasInterface();
	ImGui::BeginDisabled( rootOutput );
	if( ImGui::BeginCombo( "Socket type", GetSocketTypeName( settings.type ) ) )
	{
		for( const auto type : { cmf::AnimationSocketType::Pose, cmf::AnimationSocketType::Float, cmf::AnimationSocketType::BoneWeights } )
		{
			if( ImGui::Selectable( GetSocketTypeName( type ), type == settings.type ) && type != settings.type )
			{
				const ScopedEdit edit( session );
				ReportResult( context, graph.SetInterfaceSocket( node, settings.name, type ) );
			}
		}
		ImGui::EndCombo();
	}
	ImGui::EndDisabled();
}

void PropertiesPanel::DrawParameter( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationParameterSettings& settings )
{
	auto& session = *context.session;
	const auto& parameters = context.document->GetNetwork().GetParameters();
	const auto* current = settings.parameterIndex < parameters.size() ? parameters[settings.parameterIndex].name.c_str() : "<none>";
	if( ImGui::BeginCombo( "Parameter", current ) )
	{
		for( uint32_t i = 0; i < parameters.size(); ++i )
		{
			if( ImGui::Selectable( parameters[i].name.c_str(), i == settings.parameterIndex ) )
			{
				const ScopedEdit edit( session );
				ReportResult( context, graph.SetParameter( node, i ) );
			}
		}
		ImGui::EndCombo();
	}
	if( parameters.empty() )
	{
		HintText( "Add parameters in the Parameters panel." );
	}
}

void PropertiesPanel::DrawSwitch( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationSwitchSettings& settings )
{
	auto& session = *context.session;
	ImGui::Text( "Pose inputs: %u", settings.poseInputCount );
	ImGui::SameLine();
	if( ImGui::Button( " - " ) && settings.poseInputCount > 1 )
	{
		const ScopedEdit edit( session );
		ReportResult( context, graph.SetPoseInputCount( node, settings.poseInputCount - 1 ) );
	}
	ImGui::SameLine();
	if( ImGui::Button( " + " ) )
	{
		const ScopedEdit edit( session );
		ReportResult( context, graph.SetPoseInputCount( node, settings.poseInputCount + 1 ) );
	}
}

void PropertiesPanel::DrawBoneMask( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationNamedBoneWeightsSettings& settings )
{
	auto& session = *context.session;
	std::vector<std::string> masks;
	if( const auto* skeleton = context.document->GetNetwork().GetSkeleton() )
	{
		for( const auto& boneMask : skeleton->boneMasks )
		{
			masks.push_back( cmf::ToStdString( boneMask.name ) );
		}
	}
	std::string maskName;
	if( NameCombo( "Bone mask", settings.maskName, masks, "<none>", maskName ) )
	{
		const ScopedEdit edit( session );
		ReportResult( context, graph.SetBoneMask( node, maskName ) );
	}
	float curveWeight = settings.curveWeight;
	if( ImGui::DragFloat( "Curve weight", &curveWeight, DRAG_SPEED, 0.f, 1.f ) )
	{
		ReportResult( context, graph.SetMaskCurveWeight( node, curveWeight ) );
	}
	TrackEdit( session );
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "Weight of all scalar curves: blend shapes and other curves. Bone masks only weight bones." );
	}
}

void PropertiesPanel::DrawSample( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationSampleSettings& settings )
{
	auto& session = *context.session;
	ImGui::TextUnformatted( "Animation file" );
	std::string reference;
	ImGui::SetNextItemWidth( -ImGui::GetFrameHeight() * BROWSE_BUTTON_SPACE );
	if( CommitText( m_text, "asset", "##asset", settings.assetPath, reference ) )
	{
		const ScopedEdit edit( session );
		ReportResult( context, graph.SetAnimation( node, reference, settings.animationName ) );
	}
	ImGui::SameLine();
	if( ImGui::Button( "Browse" ) )
	{
		if( const auto browsed = BrowseReference( context, "Select Animation File", true ) )
		{
			const ScopedEdit edit( session );
			ReportResult( context, graph.SetAnimation( node, *browsed, "" ) );
		}
	}
	if( const auto* error = context.loader->GetError( settings.assetPath ) )
	{
		ImGui::TextColored( ERROR_TEXT, "%s", error->c_str() );
	}
	std::string animation;
	if( NameCombo( "Animation", settings.animationName, GetAnimationNames( context, settings.assetPath ), "(first animation)", animation, GetMarkedAnimationNames( context, settings.assetPath ) ) )
	{
		const ScopedEdit edit( session );
		ReportResult( context, graph.SetAnimation( node, settings.assetPath, animation ) );
	}
	DrawSyncGroup( context, graph, node, settings );
	DrawMarkers( context, graph, node, settings );
}

void PropertiesPanel::DrawMarkers( AppContext& context, const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationSampleSettings& settings )
{
	const auto& network = context.document->GetNetwork();
	const auto* file = network.GetAssetMarkers( settings.assetPath );
	const auto* animation = network.GetAnimation( settings.assetPath, settings.animationName );
	if( file == nullptr || animation == nullptr )
	{
		return;
	}
	// The animation name of the node may be empty, which selects the first animation
	const auto* markers = cmf::cam::FindAnimationMarkers( *file, cmf::ToStdStringView( animation->name ) );
	if( markers == nullptr )
	{
		ImGui::SeparatorText( "Markers" );
		HintText( "The CAM file has no markers for this animation." );
		return;
	}
	ImGui::SeparatorText( "Markers" );
	std::optional<cmf::AnimationNetworkDebugView::SampleState> state;
	const auto location = context.preview != nullptr ? context.preview->Locate( *context.document, graph, node ) : std::nullopt;
	cmf::AnimationNetworkDebugView::SampleState sampleState;
	if( location && context.preview->GetSampleState( network, *location, sampleState ) )
	{
		state = sampleState;
	}
	DrawMarkerTimeline( *markers, animation->duration, state );
}

void PropertiesPanel::DrawSyncGroup( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationSampleSettings& settings )
{
	auto& session = *context.session;
	ImGui::Separator();
	ImGui::TextUnformatted( "Sync group" );
	const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
	ImGui::SetNextItemWidth( -ImGui::GetFrameHeight() - spacing );
	std::string group;
	if( CommitText( m_text, "syncGroup", "##syncGroup", settings.syncGroup, group ) )
	{
		const ScopedEdit edit( session );
		ReportResult( context, graph.SetSyncGroup( node, group ) );
	}
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal ) )
	{
		ImGui::SetTooltip( "Animations with the same sync group play in the same phase. Leave empty to play freely." );
	}
	// Picking an existing group avoids typos that would create a new group
	ImGui::SameLine( 0.f, spacing );
	if( ImGui::BeginCombo( "##syncGroups", nullptr, ImGuiComboFlags_NoPreview | ImGuiComboFlags_PopupAlignLeft ) )
	{
		std::string picked;
		bool changed = false;
		if( ImGui::Selectable( "<none>", settings.syncGroup.empty() ) )
		{
			changed = true;
		}
		for( const auto& name : CollectSyncGroups( context.document->GetNetwork() ) )
		{
			if( ImGui::Selectable( name.c_str(), name == settings.syncGroup ) )
			{
				picked = name;
				changed = true;
			}
		}
		ImGui::EndCombo();
		if( changed && picked != settings.syncGroup )
		{
			const ScopedEdit edit( session );
			ReportResult( context, graph.SetSyncGroup( node, picked ) );
		}
	}

	ImGui::BeginDisabled( settings.syncGroup.empty() );
	if( ImGui::BeginCombo( "Sync role", GetSyncRoleName( settings.syncRole ) ) )
	{
		for( const auto role : SYNC_ROLES )
		{
			if( ImGui::Selectable( GetSyncRoleName( role ), role == settings.syncRole ) && role != settings.syncRole )
			{
				const ScopedEdit edit( session );
				ReportResult( context, graph.SetSyncRole( node, role ) );
			}
		}
		ImGui::EndCombo();
	}
	ImGui::EndDisabled();
	if( ImGui::IsItemHovered( ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled ) )
	{
		ImGui::SetTooltip( "Which animation of the group sets the phase of the others:\n"
						   "WeightedLeader: leads when it has the largest weight in the pose.\n"
						   "Leader: leads whenever it contributes to the pose.\n"
						   "Follower: leads only when no other animation of the group contributes." );
	}
}

void PropertiesPanel::DrawAdditiveBlend( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationAdditiveBlendSettings& settings )
{
	auto edited = settings;
	DrawAdditiveSpace( *context.session, edited.additiveSpace, [&context, &graph, node, &edited]() { ReportResult( context, graph.SetAdditiveBlend( node, edited ) ); } );
}

void PropertiesPanel::DrawRandomSwitch( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationRandomSwitchSettings& settings )
{
	auto& session = *context.session;
	ImGui::Text( "Pose inputs: %u", settings.poseInputCount );
	ImGui::SameLine();
	if( ImGui::Button( " - " ) && settings.poseInputCount > 1 )
	{
		const ScopedEdit edit( session );
		auto weights = settings.weights;
		if( !weights.empty() )
		{
			weights.resize( settings.poseInputCount - 1 );
		}
		ReportResult( context, graph.SetPoseInputCount( node, settings.poseInputCount - 1 ) );
		ReportResult( context, graph.SetRandomWeights( node, weights ) );
	}
	ImGui::SameLine();
	if( ImGui::Button( " + " ) )
	{
		const ScopedEdit edit( session );
		auto weights = settings.weights;
		if( !weights.empty() )
		{
			weights.push_back( 1.f );
		}
		ReportResult( context, graph.SetPoseInputCount( node, settings.poseInputCount + 1 ) );
		ReportResult( context, graph.SetRandomWeights( node, weights ) );
	}
	bool custom = !settings.weights.empty();
	if( ImGui::Checkbox( "Custom weights", &custom ) )
	{
		const ScopedEdit edit( session );
		ReportResult( context, graph.SetRandomWeights( node, custom ? std::vector<float>( settings.poseInputCount, 1.f ) : std::vector<float>() ) );
	}
	if( custom )
	{
		auto weights = settings.weights;
		for( size_t i = 0; i < weights.size(); ++i )
		{
			ImGui::PushID( static_cast<int>( i ) );
			const auto label = "pose" + std::to_string( i );
			if( ImGui::DragFloat( label.c_str(), &weights[i], DRAG_SPEED, 0.f, std::numeric_limits<float>::max() ) )
			{
				ReportResult( context, graph.SetRandomWeights( node, weights ) );
			}
			TrackEdit( session );
			ImGui::PopID();
		}
	}
	bool reroll = settings.rerollOnActivate;
	if( ImGui::Checkbox( "Reroll on activate", &reroll ) )
	{
		const ScopedEdit edit( session );
		ReportResult( context, graph.SetRerollOnActivate( node, reroll ) );
	}
}

void PropertiesPanel::DrawBoneWeights( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationBoneWeightsSettings& settings )
{
	std::vector<std::string> bones;
	if( const auto* skeleton = context.document->GetNetwork().GetSkeleton() )
	{
		bones = ToNames( skeleton->bones );
	}
	ImGui::PushID( "bones" );
	DrawNamedWeights( context, settings.weights, settings.defaultWeight, bones, { "Default weight", "<bone>", "Add Bone" }, [&graph, node]( std::vector<cmf::AnimationNamedBoneWeight> weights, float defaultWeight ) {
		return graph.SetBoneWeights( node, std::move( weights ), defaultWeight );
	} );
	ImGui::PopID();

	// The scalar curves are known once the preview network has been built; names can be picked from them. A weight
	// applies to the blend shape and the other curve with its name.
	SectionHeader( "Curves" );
	ImGui::PushID( "curves" );
	std::vector<std::string> curveNames;
	std::map<std::string, std::string> curveTags;
	GetCurveNames( *context.preview, curveNames, curveTags );
	DrawNamedWeights( context, settings.curveWeights, settings.curveDefaultWeight, curveNames, { "Default weight", "<curve>", "Add Curve" }, [&graph, node]( std::vector<cmf::AnimationNamedBoneWeight> weights, float defaultWeight ) { return graph.SetCurveWeights( node, std::move( weights ), defaultWeight ); }, curveTags );
	ImGui::PopID();
}

void PropertiesPanel::DrawNamedWeights( AppContext& context, std::vector<cmf::AnimationNamedBoneWeight> weights, float defaultWeight, const std::vector<std::string>& names, const NamedWeightLabels& labels, const std::function<cmf::ValidationResult( std::vector<cmf::AnimationNamedBoneWeight>, float )>& set, const std::map<std::string, std::string>& tags )
{
	auto& session = *context.session;
	if( ImGui::DragFloat( labels.defaultWeight, &defaultWeight, DRAG_SPEED, 0.f, 1.f ) )
	{
		ReportResult( context, set( weights, defaultWeight ) );
	}
	TrackEdit( session );

	std::optional<size_t> removed;
	for( size_t i = 0; i < weights.size(); ++i )
	{
		ImGui::PushID( static_cast<int>( i ) );
		ImGui::SetNextItemWidth( ImGui::GetContentRegionAvail().x * HALF );
		std::string name;
		if( NameCombo( "##name", weights[i].bone, names, labels.emptyName, name, tags ) )
		{
			const ScopedEdit edit( session );
			weights[i].bone = name;
			ReportResult( context, set( weights, defaultWeight ) );
		}
		ImGui::SameLine();
		ImGui::SetNextItemWidth( ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() * REMOVE_BUTTON_SPACE );
		if( ImGui::DragFloat( "##weight", &weights[i].weight, DRAG_SPEED, 0.f, 1.f ) )
		{
			ReportResult( context, set( weights, defaultWeight ) );
		}
		TrackEdit( session );
		ImGui::SameLine();
		if( ImGui::Button( "x" ) )
		{
			removed = i;
		}
		ImGui::PopID();
	}
	if( removed )
	{
		const ScopedEdit edit( session );
		weights.erase( weights.begin() + static_cast<std::ptrdiff_t>( *removed ) );
		ReportResult( context, set( weights, defaultWeight ) );
	}
	if( ImGui::Button( labels.add ) )
	{
		const ScopedEdit edit( session );
		weights.push_back( { names.empty() ? std::string() : names.front(), 1.f } );
		ReportResult( context, set( weights, defaultWeight ) );
	}
}

void PropertiesPanel::DrawRuntimeAnimation( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationRuntimeAnimationSettings& settings )
{
	auto& session = *context.session;
	std::string name;
	if( CommitText( m_text, "runtimeName", "Runtime name", settings.name, name ) )
	{
		const ScopedEdit edit( session );
		ReportResult( context, graph.SetRuntimeAnimationName( node, name ) );
	}
	HintText( "The game plays animations on the node by this name; it must be unique in the network." );
}

void PropertiesPanel::DrawExpression( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationExpressionSettings& settings )
{
	auto& session = *context.session;
	// Rejected text stays in the fields, and is applied together with the other field, so that an expression can be
	// typed before the inputs it uses and the other way around
	const std::string currentExpression = m_rejectedExpression.value_or( settings.expression );
	const std::string currentInputs = m_rejectedInputs.value_or( Join( settings.inputNames ) );
	ImGui::TextUnformatted( "Expression" );
	std::string expression = currentExpression;
	const bool expressionChanged = CommitText( m_text, "expression", "##expression", currentExpression, expression, true );
	ImGui::TextUnformatted( "Inputs (comma separated)" );
	std::string inputs = currentInputs;
	ImGui::SetNextItemWidth( -1.f );
	const bool inputsChanged = CommitText( m_text, "inputs", "##inputs", currentInputs, inputs );
	if( expressionChanged || inputsChanged )
	{
		const ScopedEdit edit( session );
		const auto result = graph.SetExpression( node, expression, SplitNames( inputs ) );
		if( result )
		{
			m_expressionError.clear();
			m_rejectedExpression.reset();
			m_rejectedInputs.reset();
		}
		else
		{
			m_expressionError = result.error;
			m_rejectedExpression = expression;
			m_rejectedInputs = inputs;
		}
	}
	if( !m_expressionError.empty() )
	{
		ImGui::TextColored( ERROR_TEXT, "%s", m_expressionError.c_str() );
		if( m_rejectedExpression )
		{
			ImGui::SameLine();
			if( ImGui::SmallButton( "Revert" ) )
			{
				m_expressionError.clear();
				m_rejectedExpression.reset();
				m_rejectedInputs.reset();
			}
			ImGui::SetItemTooltip( "Discard the text above and show the expression and inputs of the node" );
		}
	}
	HintText( "Operators: + - * / < > == && || ?:  Functions: min max abs sqrt sin cos" );
	HintText( "networkTime is the seconds since the network started; the preview restarts it after each edit." );
}

void PropertiesPanel::DrawInputConstants( AppContext& context, cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node )
{
	auto& session = *context.session;
	bool header = false;
	for( uint32_t socket = 0; socket < graph.GetInputCount( node ); ++socket )
	{
		const cmf::AnimationSocketRef input = { node, socket };
		if( graph.GetInputType( input ) != cmf::AnimationSocketType::Float )
		{
			continue;
		}
		if( !header )
		{
			SectionHeader( "Inputs" );
			header = true;
		}
		ImGui::PushID( static_cast<int>( socket ) );
		const auto name = graph.GetInputName( input );
		const auto* reference = graph.GetSettings<cmf::AnimationNetworkReferenceSettings>( node );
		if( graph.GetConnection( input ) )
		{
			ImGui::TextDisabled( "%s: connected", name.c_str() );
		}
		else if( reference != nullptr && !reference->inputs[socket].overridden )
		{
			ImGui::TextDisabled( "%s: default of the network", name.c_str() );
		}
		else
		{
			if( const auto value = InputConstantField( name.c_str(), graph.GetInputValueKind( input ), graph.GetNode( node )->inputConstants[socket] ) )
			{
				ReportResult( context, graph.SetInputConstant( input, *value ) );
			}
			TrackEdit( session );
		}
		ImGui::PopID();
	}
}

// Parameters

void ParametersPanel::Draw( AppContext& context )
{
	auto& session = *context.session;
	auto& network = context.document->GetNetwork();
	const auto& parameters = network.GetParameters();

	std::optional<uint32_t> removed;
	if( ImGui::BeginTable( "parameters", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp ) )
	{
		ImGui::TableSetupColumn( "Name", ImGuiTableColumnFlags_WidthStretch, 1.f );
		ImGui::TableSetupColumn( "Value", ImGuiTableColumnFlags_WidthStretch, VALUE_COLUMN_WEIGHT );
		ImGui::TableSetupColumn( "", ImGuiTableColumnFlags_WidthFixed );
		for( uint32_t i = 0; i < parameters.size(); ++i )
		{
			DrawParameterRow( context, i, removed );
		}
		ImGui::EndTable();
	}
	if( removed )
	{
		const ScopedEdit edit( session );
		ReportResult( context, network.RemoveParameter( *removed ) );
	}
	DrawAddParameter( context );
}

void ParametersPanel::DrawParameterRow( AppContext& context, uint32_t index, std::optional<uint32_t>& removed )
{
	auto& session = *context.session;
	auto& network = context.document->GetNetwork();
	auto& preview = *context.preview;
	const bool canEdit = session.CanEdit();
	// Copy: editing the parameter may reallocate the list
	const auto parameter = network.GetParameters()[index];
	ImGui::PushID( static_cast<int>( index ) );
	ImGui::TableNextRow();
	ImGui::TableNextColumn();
	ImGui::BeginDisabled( !canEdit );
	ImGui::SetNextItemWidth( -1.f );
	std::string name;
	if( CommitText( m_text, "name" + std::to_string( index ), "##name", parameter.name, name ) )
	{
		const ScopedEdit edit( session );
		auto changed = parameter;
		changed.name = name;
		ReportResult( context, network.SetParameter( index, changed ) );
	}
	ImGui::EndDisabled();
	if( ImGui::BeginDragDropSource() )
	{
		ImGui::SetDragDropPayload( PARAMETER_PAYLOAD, &index, sizeof( index ) );
		ImGui::Text( "Parameter '%s'", parameter.name.c_str() );
		ImGui::EndDragDropSource();
	}

	ImGui::TableNextColumn();
	ImGui::SetNextItemWidth( -1.f );
	float value = preview.GetParameterValue( parameter );
	const bool bounded = std::isfinite( parameter.minValue ) && std::isfinite( parameter.maxValue );
	const bool changed = bounded ? ImGui::SliderFloat( "##value", &value, parameter.minValue, parameter.maxValue ) : ImGui::DragFloat( "##value", &value, DRAG_SPEED, parameter.minValue, parameter.maxValue );
	if( changed )
	{
		preview.SetParameterValue( parameter.name, value );
	}
	if( ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked( ImGuiMouseButton_Right ) )
	{
		preview.ResetParameterValue( parameter.name );
	}

	ImGui::TableNextColumn();
	if( ImGui::Button( "..." ) )
	{
		ImGui::OpenPopup( "definition" );
	}
	if( ImGui::BeginPopup( "definition" ) )
	{
		ImGui::BeginDisabled( !canEdit );
		DrawParameterDefinition( context, index, parameter, removed );
		ImGui::EndDisabled();
		ImGui::EndPopup();
	}
	ImGui::PopID();
}

void ParametersPanel::DrawParameterDefinition( AppContext& context, uint32_t index, const cmf::AnimationParameter& parameter, std::optional<uint32_t>& removed )
{
	auto& session = *context.session;
	auto& network = context.document->GetNetwork();
	const bool bounded = std::isfinite( parameter.minValue ) && std::isfinite( parameter.maxValue );
	auto edited = parameter;
	bool range = bounded;
	if( ImGui::DragFloat( "Default", &edited.defaultValue, DRAG_SPEED ) )
	{
		ReportResult( context, network.SetParameter( index, edited ) );
	}
	TrackEdit( session );
	if( ImGui::Checkbox( "Limited range", &range ) )
	{
		const ScopedEdit edit( session );
		edited.minValue = range ? std::min( 0.f, edited.defaultValue ) : -std::numeric_limits<float>::infinity();
		edited.maxValue = range ? std::max( DEFAULT_RANGE_MAX, edited.defaultValue ) : std::numeric_limits<float>::infinity();
		ReportResult( context, network.SetParameter( index, edited ) );
	}
	if( range && bounded )
	{
		if( ImGui::DragFloat( "Min", &edited.minValue, DRAG_SPEED, -std::numeric_limits<float>::max(), edited.maxValue ) )
		{
			ReportResult( context, network.SetParameter( index, edited ) );
		}
		TrackEdit( session );
		if( ImGui::DragFloat( "Max", &edited.maxValue, DRAG_SPEED, edited.minValue, std::numeric_limits<float>::max() ) )
		{
			ReportResult( context, network.SetParameter( index, edited ) );
		}
		TrackEdit( session );
	}
	if( ImGui::Button( "Reset preview value" ) )
	{
		context.preview->ResetParameterValue( parameter.name );
	}
	ImGui::SameLine();
	if( ImGui::Button( "Remove" ) )
	{
		removed = index;
		ImGui::CloseCurrentPopup();
	}
}

void ParametersPanel::DrawAddParameter( AppContext& context )
{
	auto& session = *context.session;
	auto& network = context.document->GetNetwork();
	ImGui::BeginDisabled( !session.CanEdit() );
	ImGui::SetNextItemWidth( -ImGui::CalcTextSize( "Add" ).x - ImGui::GetStyle().FramePadding.x * TWO_SIDES - ImGui::GetStyle().ItemSpacing.x );
	const bool enter = ImGui::InputTextWithHint( "##newParameter", "New parameter name", &m_newName, ImGuiInputTextFlags_EnterReturnsTrue );
	ImGui::SameLine();
	if( ( ImGui::Button( "Add" ) || enter ) && !m_newName.empty() )
	{
		const ScopedEdit edit( session );
		cmf::AnimationParameter parameter;
		parameter.name = m_newName;
		if( network.AddParameter( parameter ) == cmf::AnimationNetworkBuilder::INVALID_PARAMETER )
		{
			context.SetStatus( "A parameter named '" + m_newName + "' already exists", true );
		}
		else
		{
			m_newName.clear();
		}
	}
	ImGui::EndDisabled();
	HintText( "Drag a parameter onto the graph to use it." );
}

// Signals

void SignalsPanel::Draw( AppContext& context )
{
	auto& session = *context.session;
	const auto& signals = context.document->GetNetwork().GetSignals();
	const auto& selected = session.GetSelectedSignal();
	if( ImGui::BeginTable( "signals", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp ) )
	{
		ImGui::TableSetupColumn( "Name", ImGuiTableColumnFlags_WidthStretch, 1.f );
		ImGui::TableSetupColumn( "Arguments", ImGuiTableColumnFlags_WidthStretch, VALUE_COLUMN_WEIGHT );
		ImGui::TableSetupColumn( "", ImGuiTableColumnFlags_WidthFixed );
		std::set<std::string> declared;
		for( uint32_t i = 0; i < signals.size(); ++i )
		{
			// Copy: selecting may change the document through the properties panel later in the frame
			const auto signal = signals[i];
			declared.insert( signal.name );
			ImGui::PushID( static_cast<int>( i ) );
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			if( ImGui::Selectable( signal.name.c_str(), selected && *selected == i ) )
			{
				session.SelectSignal( i );
			}
			DrawFireColumns( context, signal.name, signal.argumentNames );
			ImGui::PopID();
		}
		// Signals that only referenced networks react to
		for( const auto& signal : context.preview->GetSignals() )
		{
			if( declared.count( signal.name ) != 0 )
			{
				continue;
			}
			ImGui::PushID( signal.name.c_str() );
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextDisabled( "%s", signal.name.c_str() );
			if( ImGui::IsItemHovered() )
			{
				ImGui::SetTooltip( "Declared by a referenced network" );
			}
			DrawFireColumns( context, signal.name, signal.argumentNames );
			ImGui::PopID();
		}
		ImGui::EndTable();
	}
	DrawAddSignal( context );
	const bool focused = ImGui::IsWindowFocused( ImGuiFocusedFlags_RootAndChildWindows ) && !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive();
	if( focused && selected && session.CanEdit() && ImGui::IsKeyPressed( ImGuiKey_Delete ) )
	{
		session.DeleteSelection();
	}
}

void SignalsPanel::DrawFireColumns( AppContext& context, const std::string& name, const std::vector<std::string>& argumentNames )
{
	auto& values = m_arguments[name];
	ImGui::TableNextColumn();
	const auto count = std::min( argumentNames.size(), values.size() );
	if( count > 0 )
	{
		const auto spacing = ImGui::GetStyle().ItemInnerSpacing.x;
		const auto width = ( ImGui::GetContentRegionAvail().x - spacing * static_cast<float>( count - 1 ) ) / static_cast<float>( count );
		for( size_t a = 0; a < count; ++a )
		{
			if( a > 0 )
			{
				ImGui::SameLine( 0.f, spacing );
			}
			ImGui::PushID( static_cast<int>( a ) );
			ImGui::SetNextItemWidth( width );
			ImGui::DragFloat( "##argument", &values.at( a ), DRAG_SPEED, 0.f, 0.f, ( argumentNames[a] + " %.3f" ).c_str() );
			ImGui::PopID();
		}
	}
	ImGui::TableNextColumn();
	ImGui::BeginDisabled( !context.preview->IsNetworkReady() );
	if( ImGui::Button( "Fire" ) )
	{
		context.preview->TriggerSignal( name, values );
	}
	ImGui::EndDisabled();
}

void SignalsPanel::DrawAddSignal( AppContext& context )
{
	auto& session = *context.session;
	ImGui::BeginDisabled( !session.CanEdit() );
	ImGui::SetNextItemWidth( -ImGui::CalcTextSize( "Add" ).x - ImGui::GetStyle().FramePadding.x * TWO_SIDES - ImGui::GetStyle().ItemSpacing.x );
	const bool enter = ImGui::InputTextWithHint( "##newSignal", "New signal name", &m_newName, ImGuiInputTextFlags_EnterReturnsTrue );
	ImGui::SameLine();
	if( ( ImGui::Button( "Add" ) || enter ) && !m_newName.empty() )
	{
		if( session.AddSignal( m_newName ) == cmf::AnimationNetworkBuilder::INVALID_SIGNAL )
		{
			context.SetStatus( "A signal named '" + m_newName + "' already exists", true );
		}
		else
		{
			m_newName.clear();
		}
	}
	ImGui::EndDisabled();
	HintText( "Select a signal to edit its arguments and actions. Fire triggers it in the preview." );
}

// Assets and problems

void AssetsPanel::Draw( AppContext& context )
{
	auto& session = *context.session;
	const auto& network = context.document->GetNetwork();

	const auto errors = network.GetErrors();
	const auto warnings = network.GetWarnings();
	const auto loadErrors = context.loader->GetErrors();
	const auto& modelErrors = context.preview->GetModelErrors();
	if( errors.empty() && warnings.empty() && loadErrors.empty() && modelErrors.empty() )
	{
		ImGui::TextColored( OK_TEXT, "No problems" );
	}
	for( const auto& [path, error] : loadErrors )
	{
		ImGui::TextColored( ERROR_TEXT, "%s", error.c_str() );
	}
	for( const auto& error : modelErrors )
	{
		ImGui::TextColored( ERROR_TEXT, "%s", error.c_str() );
	}
	for( const auto& error : errors )
	{
		ImGui::TextColored( ERROR_TEXT, "%s", error.c_str() );
	}
	for( const auto& warning : warnings )
	{
		ImGui::TextColored( WARNING_TEXT, "%s", warning.c_str() );
	}

	SectionHeader( "Embedded Assets" );
	HintText( "Embedded files are packed into the exported network and replace the referenced files. They are read when the document is opened and when it is exported." );
	// Embedding stays available without a skeleton: embedding the skeleton file is a way to fix a missing one
	auto& document = *context.document;
	std::optional<std::string> removed;
	for( const auto& reference : document.GetEmbeddedAssets() )
	{
		ImGui::PushID( reference.c_str() );
		if( ImGui::SmallButton( "Remove" ) )
		{
			removed = reference;
		}
		ImGui::SameLine();
		ImGui::TextUnformatted( reference.c_str() );
		if( const auto* error = document.GetEmbeddedAssetError( reference ) )
		{
			ImGui::TextColored( ERROR_TEXT, "  %s", error->c_str() );
		}
		ImGui::PopID();
	}
	if( removed )
	{
		const ScopedEdit edit( session );
		document.RemoveEmbeddedAsset( *removed );
	}
	if( ImGui::Button( "Embed File..." ) )
	{
		if( const auto path = dialogs::OpenEmbeddable( "Embed File" ) )
		{
			const ScopedEdit edit( session );
			ReportResult( context, document.EmbedAsset( context.resolver->MakeReference( std::filesystem::u8path( *path ) ) ) );
		}
	}
	DrawNestedNetworks( context );
}

void AssetsPanel::DrawNestedNetworks( AppContext& context )
{
	// External networks referenced by embedded networks can be embedded too; each one is listed once
	auto& document = *context.document;
	const auto& network = document.GetNetwork();
	std::set<std::string> nested;
	for( const auto& reference : document.GetEmbeddedAssets() )
	{
		const auto* data = network.GetReferencedNetwork( reference );
		if( data == nullptr )
		{
			continue;
		}
		for( const auto& path : GetExternalNetworks( *data ) )
		{
			if( document.GetEmbeddedAssets().count( path ) == 0 )
			{
				nested.insert( path );
			}
		}
	}
	if( nested.empty() )
	{
		return;
	}
	ImGui::Spacing();
	HintText( "Embedded networks reference these networks, which are loaded at runtime:" );
	for( const auto& path : nested )
	{
		ImGui::PushID( path.c_str() );
		if( ImGui::SmallButton( "Embed" ) )
		{
			const ScopedEdit edit( *context.session );
			ReportResult( context, document.EmbedAsset( path ) );
		}
		ImGui::SameLine();
		ImGui::TextUnformatted( path.c_str() );
		ImGui::PopID();
	}
}
}

// NOLINTEND(cppcoreguidelines-pro-type-vararg)
