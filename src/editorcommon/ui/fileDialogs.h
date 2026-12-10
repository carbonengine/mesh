// Copyright © 2026 CCP ehf.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace editorcommon::dialogs
{

/** Sets the title of message boxes, normally the name of the application. */
void SetApplicationName( std::string name );

/** Asks for a file to open. patterns are filters such as "*.cmf"; description names them in the dialog. */
std::optional<std::string> OpenFile( const char* title, const std::vector<const char*>& patterns, const char* description );
/** Asks for a file to write with a single extension: pattern is "*.extension", which is added to a chosen name that
* has no extension. */
std::optional<std::string> SaveFile( const char* title, const std::string& defaultPath, const char* pattern, const char* description );

/** Asks for a CMF file, for example a skeleton, animation or preview mesh. */
std::optional<std::string> OpenCmf( const char* title );
/** Asks for an animation: a CMF file, or a CAM file with the markers of an animation. */
std::optional<std::string> OpenAnimation( const char* title );
/** Asks for one or more CMF files. Returns an empty list if the dialog was canceled. */
std::vector<std::string> OpenCmfFiles( const char* title );

/** Asks for a directory. */
std::optional<std::string> SelectDirectory( const char* title, const std::string& defaultPath );

enum class Answer : uint8_t
{
	Yes,
	No,
	Cancel
};

/** Asks whether unsaved changes should be saved. */
Answer AskSaveChanges( const std::string& documentName );
/** Asks a yes/no question; returns true for yes. */
bool AskYesNo( const std::string& message );
/** Shows an error message box. */
void ShowError( const std::string& message );
/** Shows a warning message box. */
void ShowWarning( const std::string& message );

}
