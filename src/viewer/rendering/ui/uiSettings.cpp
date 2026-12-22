// Copyright © 2026 CCP ehf.

#include "uiSettings.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <imgui.h>
#include <imgui_internal.h> // ImGuiSettingsHandler
#include "log.h"
#include "uiConsts.h"

// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)

namespace
{
const char* const SETTINGS_TYPE_NAME = "CarbonMeshViewer"; // ini section is [CarbonMeshViewer][Settings]
const char* const SETTINGS_ENTRY_NAME = "Settings";

AppState& GetAppState( ImGuiSettingsHandler* handler )
{
	return *static_cast<AppState*>( handler->UserData );
}

void* ReadOpen( ImGuiContext*, ImGuiSettingsHandler* handler, const char* name )
{
	return std::strcmp( name, SETTINGS_ENTRY_NAME ) == 0 ? handler->UserData : nullptr;
}

/// Returns the text after key when line starts with it, otherwise nullptr
const char* ValueOf( const char* line, const char* key )
{
	const size_t keyLength = std::strlen( key );
	return std::strncmp( line, key, keyLength ) == 0 ? line + keyLength : nullptr;
}

/// Parses a non-negative int at text and moves text past it. Returns false when there is none
bool ParseInt( const char*& text, int& value )
{
	const auto [end, error] = std::from_chars( text, text + std::strlen( text ), value );
	if( error != std::errc() || value < 0 )
	{
		return false;
	}
	text = end;
	return true;
}

void ReadLine( ImGuiContext* /*context*/, ImGuiSettingsHandler* handler, void* /*entry*/, const char* line )
{
	AppState& appState = GetAppState( handler );
	if( const char* value = ValueOf( line, "UiScale=" ) )
	{
		char* end = nullptr;
		const float uiScale = std::strtof( value, &end );
		if( end != value && std::isfinite( uiScale ) )
		{
			appState.uiScale.SetValueNoCallback( std::clamp( uiScale, UiConsts::MIN_UI_SCALE, UiConsts::MAX_UI_SCALE ) );
		}
	}
	else if( const char* value = ValueOf( line, "WindowSize=" ) )
	{
		int width = 0;
		int height = 0;
		if( ParseInt( value, width ) && *value == ',' )
		{
			++value;
			if( ParseInt( value, height ) )
			{
				appState.restoredWindowSize = { width, height };
			}
		}
	}
	else if( const char* value = ValueOf( line, "WindowMaximized=" ) )
	{
		appState.windowMaximized = *value == '1';
	}
}

void WriteAll( ImGuiContext*, ImGuiSettingsHandler* handler, ImGuiTextBuffer* outBuffer )
{
	const AppState& appState = GetAppState( handler );
	outBuffer->appendf( "[%s][%s]\n", handler->TypeName, SETTINGS_ENTRY_NAME );
	outBuffer->appendf( "UiScale=%.3f\n", appState.uiScale.GetValue() );
	if( appState.restoredWindowSize.first > 0 && appState.restoredWindowSize.second > 0 )
	{
		outBuffer->appendf( "WindowSize=%d,%d\n", appState.restoredWindowSize.first, appState.restoredWindowSize.second );
	}
	outBuffer->appendf( "WindowMaximized=%d\n", appState.windowMaximized ? 1 : 0 );
	outBuffer->append( "\n" );
}
}

namespace UiSettings
{
void Initialize( AppState& appState )
{
	ImGuiSettingsHandler handler{};
	handler.TypeName = SETTINGS_TYPE_NAME;
	handler.TypeHash = ImHashStr( SETTINGS_TYPE_NAME );
	handler.ReadOpenFn = ReadOpen;
	handler.ReadLineFn = ReadLine;
	handler.WriteAllFn = WriteAll;
	handler.UserData = &appState;
	ImGui::AddSettingsHandler( &handler );

	// load now rather than lazily on the first frame
	const char* iniFile = ImGui::GetIO().IniFilename;
	Log::Info( "Using settings file %s", iniFile );
	ImGui::LoadIniSettingsFromDisk( iniFile );
}

void MarkDirty()
{
	ImGui::MarkIniSettingsDirty();
}

void Save()
{
	ImGui::SaveIniSettingsToDisk( ImGui::GetIO().IniFilename );
}
}

// NOLINTEND(cppcoreguidelines-pro-type-vararg)
