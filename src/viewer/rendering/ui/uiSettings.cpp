// Copyright © 2026 CCP ehf.

#include "uiSettings.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <imgui.h>
#include <imgui_internal.h> // ImGuiSettingsHandler
#include "log.h"
#include "uiConsts.h"

// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)

namespace
{
const char* const SETTINGS_TYPE_NAME = "CarbonMeshViewer"; // ini section is [CarbonMeshViewer][Settings]
const char* const SETTINGS_ENTRY_NAME = "Settings";

/// The per-user folder for application settings, empty when it can't be found
std::filesystem::path GetUserConfigRoot()
{
#ifdef _WIN32
	// MSVC deprecates getenv. _wdupenv_s returns a malloc'd copy, or nullptr when the variable isn't set
	wchar_t* appData = nullptr;
	_wdupenv_s( &appData, nullptr, L"APPDATA" );
	const std::unique_ptr<wchar_t, decltype( &free )> owner( appData, &free );
	return appData != nullptr ? std::filesystem::path( appData ) : std::filesystem::path();
#else
	const char* home = std::getenv( "HOME" ); // NOLINT(concurrency-mt-unsafe) read once at startup
	return home != nullptr ? std::filesystem::path( home ) / "Library" / "Application Support" : std::filesystem::path();
#endif
}

/// Points ImGui at imgui.ini in the per-user config folder. When that fails, settings are not saved at all rather than written to the working directory.
void UseUserConfigIniFile()
{
	ImGui::GetIO().IniFilename = nullptr;
	const std::filesystem::path root = GetUserConfigRoot();
	if( root.empty() )
	{
		return;
	}
	const std::filesystem::path folder = root / "CarbonMeshViewer";
	std::error_code error;
	std::filesystem::create_directories( folder, error );
	if( error )
	{
		return;
	}
	// io.IniFilename points into this, so it must outlive the ImGui context
	static std::string iniFilePath;
	iniFilePath = ( folder / "imgui.ini" ).u8string();
	ImGui::GetIO().IniFilename = iniFilePath.c_str();
}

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

	UseUserConfigIniFile();

	// load now rather than lazily on the first frame
	const char* iniFile = ImGui::GetIO().IniFilename;
	if( iniFile == nullptr )
	{
		Log::Warning( "Could not find or create the user settings folder, settings are not saved" );
		return;
	}
	Log::Info( "Using settings file %s", iniFile );
	ImGui::LoadIniSettingsFromDisk( iniFile );
}

void MarkDirty()
{
	ImGui::MarkIniSettingsDirty();
}

void Save()
{
	const char* iniFile = ImGui::GetIO().IniFilename;
	if( iniFile != nullptr )
	{
		ImGui::SaveIniSettingsToDisk( iniFile );
	}
}
}

// NOLINTEND(cppcoreguidelines-pro-type-vararg)
