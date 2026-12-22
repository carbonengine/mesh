// Copyright © 2026 CCP ehf.

#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace animmarkup
{

/** User settings of AnimMarkup, stored as JSON in the user configuration directory. The path prefixes are shared by
* the editors and stored separately (see editorcommon::GetSharedPrefixesPath). */
struct EditorSettings
{
	static constexpr size_t MAX_RECENT_FILES = 10;
	static constexpr float DEFAULT_LEFT_PANEL_WIDTH = 340.f;
	static constexpr float DEFAULT_RIGHT_PANEL_WIDTH = 340.f;
	static constexpr float DEFAULT_TIMELINE_HEIGHT = 300.f;
	static constexpr float DEFAULT_TRACK_HEADER_WIDTH = 180.f;

	std::vector<std::string> recentFiles;
	/** UI scale; 0 uses the scale of the monitor. */
	float uiScale = 0.f;
	/** Panel sizes in unscaled pixels. */
	float leftPanelWidth = DEFAULT_LEFT_PANEL_WIDTH;
	float rightPanelWidth = DEFAULT_RIGHT_PANEL_WIDTH;
	float timelineHeight = DEFAULT_TIMELINE_HEIGHT;
	float trackHeaderWidth = DEFAULT_TRACK_HEADER_WIDTH;

	/** Moves a file to the front of the recent files. */
	void AddRecentFile( const std::string& path );
};

/** Returns the settings file location: AnimMarkup/settings.json in the user configuration directory. */
[[nodiscard]] std::filesystem::path GetDefaultSettingsPath();

/** Reads settings. A missing file gives default settings; returns false with an error for unreadable files. */
bool LoadSettings( const std::filesystem::path& path, EditorSettings& settings, std::string& error );
/** Writes settings, creating the directory if needed. */
bool SaveSettings( const std::filesystem::path& path, const EditorSettings& settings, std::string& error );

/** Converts settings to and from JSON text. */
[[nodiscard]] std::string SettingsToJson( const EditorSettings& settings );
bool SettingsFromJson( const std::string& text, EditorSettings& settings, std::string& error );

}
