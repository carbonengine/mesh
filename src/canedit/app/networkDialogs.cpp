// Copyright © 2026 CCP ehf.

#include "networkDialogs.h"

namespace canedit::dialogs
{

std::optional<std::string> OpenNetwork()
{
	return OpenFile( "Open Animation Network", { "*.cane" }, "Animation Network Documents (*.cane)" );
}

std::optional<std::string> SaveNetwork( const std::string& defaultPath )
{
	return SaveFile( "Save Animation Network", defaultPath, "*.cane", "Animation Network Documents (*.cane)" );
}

std::optional<std::string> ExportNetwork( const std::string& defaultPath )
{
	return SaveFile( "Export Animation Network", defaultPath, "*.can", "Animation Networks (*.can)" );
}

std::optional<std::string> OpenCan( const char* title )
{
	return OpenFile( title, { "*.can" }, "Animation Networks (*.can)" );
}

std::optional<std::string> OpenEmbeddable( const char* title )
{
	return OpenFile( title, { "*.cmf", "*.can" }, "CMF Files and Animation Networks (*.cmf, *.can)" );
}

}
