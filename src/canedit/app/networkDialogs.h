// Copyright © 2026 CCP ehf.

#pragma once

#include "fileDialogs.h"

#include <optional>
#include <string>

/** File dialogs of CanEdit. The dialogs shared with other editors are in editorcommon::dialogs. */
namespace canedit::dialogs
{

using editorcommon::dialogs::Answer;
using editorcommon::dialogs::AskSaveChanges;
using editorcommon::dialogs::AskYesNo;
using editorcommon::dialogs::OpenAnimation;
using editorcommon::dialogs::OpenCmf;
using editorcommon::dialogs::OpenCmfFiles;
using editorcommon::dialogs::OpenFile;
using editorcommon::dialogs::SaveFile;
using editorcommon::dialogs::SelectDirectory;
using editorcommon::dialogs::SetApplicationName;
using editorcommon::dialogs::ShowError;
using editorcommon::dialogs::ShowWarning;

/** Asks for an animation network document (.cane). */
std::optional<std::string> OpenNetwork();
/** Asks where to save an animation network document (.cane). */
std::optional<std::string> SaveNetwork( const std::string& defaultPath );
/** Asks where to export an animation network in the CAN format. */
std::optional<std::string> ExportNetwork( const std::string& defaultPath );
/** Asks for an exported animation network (.can), for example for a NetworkReference node. */
std::optional<std::string> OpenCan( const char* title );
/** Asks for a CMF or CAN file to embed. */
std::optional<std::string> OpenEmbeddable( const char* title );

}
