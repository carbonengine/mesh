// Copyright © 2026 CCP ehf.

#include "fileDialogs.h"

#include <tinyfiledialogs/tinyfiledialogs.h>

#include <algorithm>
#include <array>
#include <filesystem>

namespace editorcommon::dialogs
{
namespace
{

std::optional<std::string> ToOptional( const char* path )
{
	if( path == nullptr || *path == '\0' )
	{
		return std::nullopt;
	}
	return std::string( path );
}

// tinyfiledialogs rejects some characters in titles and messages
std::string Sanitize( std::string text )
{
	for( auto& c : text )
	{
		if( c == '"' || c == '\'' || c == '`' )
		{
			c = ' ';
		}
	}
	return text;
}

// Title of message boxes
std::string& GetApplicationName()
{
	static std::string name = "Editor";
	return name;
}

}

void SetApplicationName( std::string name )
{
	GetApplicationName() = std::move( name );
}

std::optional<std::string> OpenFile( const char* title, const std::vector<const char*>& patterns, const char* description )
{
	return ToOptional( tinyfd_openFileDialog( title, nullptr, static_cast<int>( patterns.size() ), patterns.data(), description, 0 ) );
}

std::optional<std::string> SaveFile( const char* title, const std::string& defaultPath, const char* pattern, const char* description )
{
	const std::array<const char*, 1> filter = { pattern };
	auto path = ToOptional( tinyfd_saveFileDialog( title, defaultPath.empty() ? nullptr : defaultPath.c_str(), static_cast<int>( filter.size() ), filter.data(), description ) );
	if( path && !std::filesystem::u8path( *path ).has_extension() )
	{
		// The pattern is "*.extension"
		*path += std::string( pattern ).substr( 1 );
	}
	return path;
}

std::optional<std::string> OpenCmf( const char* title )
{
	return OpenFile( title, { "*.cmf" }, "CMF Files (*.cmf)" );
}

std::optional<std::string> OpenAnimation( const char* title )
{
	return OpenFile( title, { "*.cmf", "*.cam" }, "Animations (*.cmf, *.cam)" );
}

std::vector<std::string> OpenCmfFiles( const char* title )
{
	const std::array<const char*, 1> filter = { "*.cmf" };
	const auto selection = ToOptional( tinyfd_openFileDialog( title, nullptr, static_cast<int>( filter.size() ), filter.data(), "CMF Files (*.cmf)", 1 ) );
	std::vector<std::string> paths;
	if( !selection )
	{
		return paths;
	}
	// Multiple selected files are separated by '|'
	size_t start = 0;
	while( start <= selection->size() )
	{
		const auto end = std::min( selection->find( '|', start ), selection->size() );
		if( end > start )
		{
			paths.push_back( selection->substr( start, end - start ) );
		}
		start = end + 1;
	}
	return paths;
}

std::optional<std::string> SelectDirectory( const char* title, const std::string& defaultPath )
{
	return ToOptional( tinyfd_selectFolderDialog( title, defaultPath.empty() ? nullptr : defaultPath.c_str() ) );
}

Answer AskSaveChanges( const std::string& documentName )
{
	const auto message = Sanitize( "Save changes to " + documentName + "?" );
	switch( tinyfd_messageBox( GetApplicationName().c_str(), message.c_str(), "yesnocancel", "question", 1 ) )
	{
	case 1:
		return Answer::Yes;
	case 2:
		return Answer::No;
	default:
		return Answer::Cancel;
	}
}

bool AskYesNo( const std::string& message )
{
	const auto text = Sanitize( message );
	return tinyfd_messageBox( GetApplicationName().c_str(), text.c_str(), "yesno", "question", 1 ) == 1;
}

void ShowError( const std::string& message )
{
	const auto text = Sanitize( message );
	tinyfd_messageBox( GetApplicationName().c_str(), text.c_str(), "ok", "error", 1 );
}

void ShowWarning( const std::string& message )
{
	const auto text = Sanitize( message );
	tinyfd_messageBox( GetApplicationName().c_str(), text.c_str(), "ok", "warning", 1 );
}

}
