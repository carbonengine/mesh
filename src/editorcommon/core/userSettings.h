// Copyright © 2026 CCP ehf.

#pragma once

#include "pathResolver.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace editorcommon
{

/** Returns the directory of user configuration files: %APPDATA% on Windows, ~/Library/Application Support on macOS
* and $XDG_CONFIG_HOME or ~/.config elsewhere. Falls back to the current directory. */
[[nodiscard]] std::filesystem::path GetUserConfigDirectory();

/** Returns the location of the path prefixes shared by the editors: CarbonMeshTools/pathPrefixes.json in the user
* configuration directory. */
[[nodiscard]] std::filesystem::path GetSharedPrefixesPath();

/** Reads path prefixes from a JSON file. A missing file leaves prefixes unchanged and sets found to false; returns
* false with an error for unreadable or invalid files. */
bool LoadPrefixes( const std::filesystem::path& path, std::vector<PathPrefix>& prefixes, bool& found, std::string& error );
/** Writes path prefixes to a JSON file, creating the directory if needed. */
bool SavePrefixes( const std::filesystem::path& path, const std::vector<PathPrefix>& prefixes, std::string& error );

/** Reads the shared path prefixes from path. When the file doesn't exist yet, it is created with fallback, for
* example the prefixes an editor stored in its own settings before they were shared, and fallback is returned. Errors
* are added to errors, and give the prefixes that could be read. */
[[nodiscard]] std::vector<PathPrefix> LoadSharedPrefixes( const std::filesystem::path& path, const std::vector<PathPrefix>& fallback, std::vector<std::string>& errors );

/** Converts path prefixes to and from JSON text. */
[[nodiscard]] std::string PrefixesToJson( const std::vector<PathPrefix>& prefixes );
bool PrefixesFromJson( const std::string& text, std::vector<PathPrefix>& prefixes, std::string& error );

/** Reads a whole text file. Returns false with an error if it can't be read. */
bool ReadTextFile( const std::filesystem::path& path, std::string& text, std::string& error );
/** Writes a whole text file, creating the directory if needed. */
bool WriteTextFile( const std::filesystem::path& path, const std::string& text, std::string& error );

/** Moves a file to the front of a list of recent files, keeping at most maxCount of them. */
void AddRecentFile( std::vector<std::string>& recentFiles, const std::string& path, size_t maxCount );

}
