// Copyright © 2026 CCP ehf.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace canedit::dialogs
{

/** Asks for an animation network document (.cane). */
std::optional<std::string> OpenNetwork();
/** Asks where to save an animation network document (.cane). */
std::optional<std::string> SaveNetwork( const std::string& defaultPath );
/** Asks where to export an animation network in the CAN format. */
std::optional<std::string> ExportNetwork( const std::string& defaultPath );
/** Asks for a CMF file, for example a skeleton, animation or preview mesh. */
std::optional<std::string> OpenCmf( const char* title );
/** Asks for an animation: a CMF file, or a CAM file with the markers of an animation. */
std::optional<std::string> OpenAnimation( const char* title );
/** Asks for one or more CMF files. Returns an empty list if the dialog was canceled. */
std::vector<std::string> OpenCmfFiles( const char* title );
/** Asks for an exported animation network (.can), for example for a NetworkReference node. */
std::optional<std::string> OpenCan( const char* title );
/** Asks for a CMF or CAN file to embed. */
std::optional<std::string> OpenEmbeddable( const char* title );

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
