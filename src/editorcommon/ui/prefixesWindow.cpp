// Copyright © 2026 CCP ehf.

#include "prefixesWindow.h"

#include "fileDialogs.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>

namespace editorcommon
{
namespace
{

constexpr float WINDOW_WIDTH = 640.f;
constexpr float WINDOW_HEIGHT = 320.f;
/** Width of the directory column of the prefix table relative to the prefix column. */
constexpr float DIRECTORY_COLUMN_WEIGHT = 4.f;
/** Frame padding is applied on both sides of a widget. */
constexpr float TWO_SIDES = 2.f;
constexpr ImVec4 ERROR_TEXT_COLOR = { 1.f, 0.45f, 0.4f, 1.f };

}

void PrefixesWindow::Open( std::vector<PathPrefix> prefixes )
{
	m_edited = std::move( prefixes );
	m_open = true;
}

bool PrefixesWindow::IsOpen() const
{
	return m_open;
}

bool PrefixesWindow::Draw( float uiScale, std::vector<PathPrefix>& prefixes )
{
	if( !m_open )
	{
		return false;
	}
	ImGui::SetNextWindowSize( { WINDOW_WIDTH * uiScale, WINDOW_HEIGHT * uiScale }, ImGuiCond_FirstUseEver );
	if( !ImGui::Begin( "Path Prefixes", &m_open, ImGuiWindowFlags_NoCollapse ) )
	{
		ImGui::End();
		return false;
	}
	ImGui::TextWrapped( "Asset references of the form 'name:/path/file.cmf' resolve to files in the directory of the prefix. Other references are file paths. The prefixes are shared by CanEdit and AnimMarkup." ); // NOLINT(cppcoreguidelines-pro-type-vararg): ImGui formats text
	std::optional<size_t> removed;
	std::string error;
	if( ImGui::BeginTable( "prefixes", 3, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg ) )
	{
		ImGui::TableSetupColumn( "Prefix", ImGuiTableColumnFlags_WidthStretch, 1.f );
		ImGui::TableSetupColumn( "Directory", ImGuiTableColumnFlags_WidthStretch, DIRECTORY_COLUMN_WEIGHT );
		ImGui::TableSetupColumn( "", ImGuiTableColumnFlags_WidthFixed );
		ImGui::TableHeadersRow();
		for( size_t i = 0; i < m_edited.size(); ++i )
		{
			DrawRow( i, removed, error );
		}
		ImGui::EndTable();
	}
	if( removed )
	{
		m_edited.erase( m_edited.begin() + static_cast<std::ptrdiff_t>( *removed ) );
	}
	if( ImGui::Button( "Add Prefix" ) )
	{
		m_edited.push_back( { "res", "" } );
	}
	if( !error.empty() )
	{
		ImGui::TextColored( ERROR_TEXT_COLOR, "%s", error.c_str() ); // NOLINT(cppcoreguidelines-pro-type-vararg): ImGui formats text
	}
	ImGui::Separator();
	bool applied = false;
	ImGui::BeginDisabled( !error.empty() );
	if( ImGui::Button( "Apply" ) )
	{
		prefixes = m_edited;
		applied = true;
		m_open = false;
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	if( ImGui::Button( "Cancel" ) )
	{
		m_open = false;
	}
	ImGui::End();
	return applied;
}

void PrefixesWindow::DrawRow( size_t index, std::optional<size_t>& removed, std::string& error )
{
	auto& prefix = m_edited[index];
	ImGui::PushID( static_cast<int>( index ) );
	ImGui::TableNextRow();
	ImGui::TableNextColumn();
	ImGui::SetNextItemWidth( -1.f );
	ImGui::InputText( "##name", &prefix.name );
	ImGui::TableNextColumn();
	ImGui::SetNextItemWidth( -ImGui::CalcTextSize( "Browse" ).x - ImGui::GetStyle().FramePadding.x * TWO_SIDES - ImGui::GetStyle().ItemSpacing.x );
	ImGui::InputText( "##directory", &prefix.directory );
	ImGui::SameLine();
	if( ImGui::Button( "Browse" ) )
	{
		if( const auto directory = dialogs::SelectDirectory( "Prefix Directory", prefix.directory ) )
		{
			prefix.directory = *directory;
		}
	}
	ImGui::TableNextColumn();
	if( ImGui::Button( "Remove" ) )
	{
		removed = index;
	}
	const auto nameError = PathResolver::ValidatePrefixName( prefix.name );
	const auto duplicates = std::count_if( m_edited.begin(), m_edited.end(), [&prefix]( const PathPrefix& other ) { return other.name == prefix.name; } );
	if( error.empty() && !nameError.empty() )
	{
		error = "'" + prefix.name + "': " + nameError;
	}
	else if( error.empty() && duplicates > 1 )
	{
		error = "Prefix '" + prefix.name + "' is defined more than once";
	}
	ImGui::PopID();
}

}
