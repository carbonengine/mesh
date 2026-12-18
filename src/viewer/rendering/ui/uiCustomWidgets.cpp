// Copyright © 2026 CCP ehf.
#include "uiCustomWidgets.h"

#include <faLookup.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <tinyfiledialogs/tinyfiledialogs.h>

#include "uiConsts.h"

// ImGui is using a lot of variadic functions for text formatting, so we disable the cppcoreguidelines-pro-type-vararg lint for this file
// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)
namespace ImGui
{

// threeway checkbox taken from https://github.com/ocornut/imgui/issues/2644
bool CheckBoxTristate( const char* label, CheckBoxTriStateValue* v_tristate )
{
	bool ret;
	if( *v_tristate == CheckBoxTriStateValue::MIXED )
	{
		ImGui::PushItemFlag( ImGuiItemFlags_MixedValue, true );
		bool b = false;
		ret = ImGui::Checkbox( label, &b );
		if( ret )
		{
			*v_tristate = CheckBoxTriStateValue::CHECKED;
		}
		ImGui::PopItemFlag();
	}
	else
	{
		bool b = ( *v_tristate != CheckBoxTriStateValue::UNCHECKED );
		ret = ImGui::Checkbox( label, &b );
		if( ret )
		{
			*v_tristate = (CheckBoxTriStateValue)(int)b;
		}
	}
	return ret;
}

CheckBoxTriStateValue GetCheckedStatus( int64_t checked, int64_t count )
{
	if( checked == 0 )
	{
		return CheckBoxTriStateValue::UNCHECKED;
	}
	else if( checked == count )
	{
		return CheckBoxTriStateValue::CHECKED;
	}
	else
	{
		return CheckBoxTriStateValue::MIXED;
	}
}


bool FontAwesomeButton( const FaIcon& icon, int id, float width, float height )
{
	const float faButtonPadding = UiConsts::Scaled( 4.0f );
	const float glyphWidth = UiConsts::FontAwesomeSize() * icon.xyRatio;
	const float paddingX = std::max( 0.0f, ( width - glyphWidth ) * 0.5f );
	ImGui::PushStyleVar( ImGuiStyleVar_FramePadding, ImVec2( paddingX, faButtonPadding ) );
	ImGui::PushID( id );
	bool ret = ImGui::Button( icon.text, ImVec2( width, height ) );
	ImGui::PopID();
	ImGui::PopStyleVar();

	return ret;
}

void FontAwesomeText( const FaIcon& icon, float width )
{
	const float faButtonPadding = UiConsts::Scaled( -4.0f );
	const float glyphWidth = UiConsts::FontAwesomeSize() * icon.xyRatio;
	const float paddingX = std::max( 0.0f, ( width - glyphWidth ) * 0.5f );
	ImGui::PushStyleVar( ImGuiStyleVar_FramePadding, ImVec2( paddingX, faButtonPadding ) );
	ImGui::TextUnformatted( icon.text );
	ImGui::PopStyleVar();
}

bool FontAwesomeSlashedButton( const FaIcon& icon, int id, float width, float height )
{
	bool ret = ImGui::FontAwesomeButton( icon, id, width, height );
	ImVec2 min = ImGui::GetItemRectMin();
	ImVec2 max = ImGui::GetItemRectMax();
	const float slashPadding = UiConsts::Scaled( 1.5f );
	ImGui::GetWindowDrawList()->AddLine(
		ImVec2( min.x + slashPadding, max.y - slashPadding ),
		ImVec2( max.x - slashPadding, min.y + slashPadding ),
		ImGui::GetColorU32( ImGuiCol_Text ),
		UiConsts::Scaled( 2.0f ) );

	return ret;
}

const char* OpenCmfFileDialog()
{
	char const* filter[1] = { "*.cmf" };
	return tinyfd_openFileDialog(
		"Open CMF File",
		NULL,
		1,
		filter,
		"CMF Files",
		0 );
}

int32_t GetComboStep()
{
	const ImGuiID id = ImGui::GetItemID();

	// Hovered: the wheel steps the value. Owning the wheel stops the window under it from scrolling
	if( ImGui::IsItemHovered() )
	{
		ImGui::SetKeyOwner( ImGuiKey_MouseWheelY, id );
		const float wheel = ImGui::GetIO().MouseWheel;
		if( wheel != 0.0f )
		{
			return wheel > 0.0f ? -1 : 1;
		}
	}

	if( !ImGui::IsItemFocused() )
	{
		return 0;
	}

	// Own the keys every frame while focused; keyboard navigation only reads arrows that have no owner
	ImGui::SetKeyOwner( ImGuiKey_LeftArrow, id );
	ImGui::SetKeyOwner( ImGuiKey_RightArrow, id );

	if( ImGui::IsKeyPressed( ImGuiKey_LeftArrow, ImGuiInputFlags_Repeat, id ) )
	{
		return -1;
	}
	if( ImGui::IsKeyPressed( ImGuiKey_RightArrow, ImGuiInputFlags_Repeat, id ) )
	{
		return 1;
	}
	return 0;
}
}
// NOLINTEND(cppcoreguidelines-pro-type-vararg)