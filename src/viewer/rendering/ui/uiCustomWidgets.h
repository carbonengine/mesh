// Copyright © 2026 CCP ehf.

#pragma once

#include <faLookup.h>
#include <algorithm>
#include <vector>
#include <string>

#include "uiConsts.h"

namespace ImGui
{
enum class CheckBoxTriStateValue
{
	UNCHECKED = 0,
	CHECKED = 1,
	MIXED = -1
};

CheckBoxTriStateValue GetCheckedStatus( int64_t checked, int64_t count );

bool CheckBoxTristate( const char* label, CheckBoxTriStateValue* v_tristate );
bool FontAwesomeButton( const FaIcon& icon, int id = 0, float width = UiConsts::ButtonWidth(), float height = UiConsts::ButtonHeight() );
bool FontAwesomeSlashedButton( const FaIcon& icon, int id = 0, float width = UiConsts::ButtonWidth(), float height = UiConsts::ButtonHeight() );
void FontAwesomeText( const FaIcon& icon, float width );
const char* OpenCmfFileDialog();

/**
 * @brief Reads a step for the last item (a closed combo): mouse wheel while hovered, Left/Right arrows while focused.
 * Claims the wheel and arrow keys for the item so the window doesn't scroll and ImGui navigation doesn't move.
 * Call right after the item. One wheel event per frame gives one step, whatever its size.
 * @return -1 for wheel up or Left, 1 for wheel down or Right, 0 otherwise.
 */
int32_t GetComboStep();

template <typename Callable>
void ComboBox( const char* name, const std::vector<std::string>& items, int32_t selectedIndex, Callable onChange )
{
	if( items.empty() )
	{
		if( ImGui::BeginCombo( name, "N/A" ) )
		{
			ImGui::EndCombo();
		}
		return;
	}

	if( selectedIndex < 0 || selectedIndex >= static_cast<int32_t>( items.size() ) )
	{
		selectedIndex = 0;
	}

	if( !ImGui::BeginCombo( name, items[selectedIndex].c_str() ) )
	{
		// Closed combo: mouse wheel (hovered) or Left/Right (focused) step to the previous/next item
		const int32_t step = GetComboStep();
		const int32_t newIndex = std::clamp( selectedIndex + step, 0, static_cast<int32_t>( items.size() ) - 1 );
		if( newIndex != selectedIndex )
		{
			onChange( newIndex );
		}
	}
	else
	{
		for( int32_t itemIndex = 0; itemIndex < static_cast<int32_t>( items.size() ); ++itemIndex )
		{
			const bool isSelected = ( itemIndex == selectedIndex );
			if( ImGui::Selectable( items[itemIndex].c_str(), isSelected ) )
			{
				onChange( itemIndex );
			}

			if( isSelected )
			{
				ImGui::SetItemDefaultFocus();
			}
		}
		ImGui::EndCombo();
	}
}
}