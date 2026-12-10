// Copyright © 2026 CCP ehf.

#include "userSettings.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace editorcommon
{
namespace
{

std::filesystem::path GetEnvironmentPath( const char* name )
{
#ifdef _WIN32
	char* value = nullptr;
	size_t size = 0;
	if( _dupenv_s( &value, &size, name ) != 0 || value == nullptr )
	{
		return {};
	}
	std::filesystem::path result = std::filesystem::u8path( value );
	free( value ); // NOLINT(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory): _dupenv_s allocates with malloc
	return result;
#else
	const char* value = std::getenv( name );
	return value != nullptr ? std::filesystem::path( value ) : std::filesystem::path();
#endif
}

}

std::filesystem::path GetUserConfigDirectory()
{
#ifdef _WIN32
	auto base = GetEnvironmentPath( "APPDATA" );
#elif defined( __APPLE__ )
	auto base = GetEnvironmentPath( "HOME" ) / "Library" / "Application Support";
#else
	auto base = GetEnvironmentPath( "XDG_CONFIG_HOME" );
	if( base.empty() )
	{
		base = GetEnvironmentPath( "HOME" ) / ".config";
	}
#endif
	if( base.empty() )
	{
		base = std::filesystem::current_path();
	}
	return base;
}

std::filesystem::path GetSharedPrefixesPath()
{
	return GetUserConfigDirectory() / "CarbonMeshTools" / "pathPrefixes.json";
}

std::string PrefixesToJson( const std::vector<PathPrefix>& prefixes )
{
	nlohmann::json json;
	auto& list = json["prefixes"];
	list = nlohmann::json::array();
	for( const auto& prefix : prefixes )
	{
		list.push_back( { { "name", prefix.name }, { "directory", prefix.directory } } );
	}
	return json.dump( 1, '\t' );
}

bool PrefixesFromJson( const std::string& text, std::vector<PathPrefix>& prefixes, std::string& error )
{
	const auto json = nlohmann::json::parse( text, nullptr, false );
	if( json.is_discarded() || !json.is_object() )
	{
		error = "Path prefixes are not valid JSON";
		return false;
	}
	std::vector<PathPrefix> result;
	const auto list = json.find( "prefixes" );
	if( list != json.end() && list->is_array() )
	{
		for( const auto& prefix : *list )
		{
			if( prefix.is_object() )
			{
				result.push_back( { prefix.value( "name", "" ), prefix.value( "directory", "" ) } );
			}
		}
	}
	prefixes = std::move( result );
	return true;
}

bool LoadPrefixes( const std::filesystem::path& path, std::vector<PathPrefix>& prefixes, bool& found, std::string& error )
{
	std::error_code ec;
	found = std::filesystem::exists( path, ec );
	if( !found )
	{
		return true;
	}
	std::string text;
	if( !ReadTextFile( path, text, error ) )
	{
		return false;
	}
	if( !PrefixesFromJson( text, prefixes, error ) )
	{
		error = "'" + path.u8string() + "': " + error;
		return false;
	}
	return true;
}

bool SavePrefixes( const std::filesystem::path& path, const std::vector<PathPrefix>& prefixes, std::string& error )
{
	return WriteTextFile( path, PrefixesToJson( prefixes ), error );
}

std::vector<PathPrefix> LoadSharedPrefixes( const std::filesystem::path& path, const std::vector<PathPrefix>& fallback, std::vector<std::string>& errors )
{
	std::vector<PathPrefix> prefixes;
	bool found = false;
	std::string error;
	if( !LoadPrefixes( path, prefixes, found, error ) )
	{
		errors.push_back( error );
		return prefixes;
	}
	if( found )
	{
		return prefixes;
	}
	if( !fallback.empty() && !SavePrefixes( path, fallback, error ) )
	{
		errors.push_back( error );
	}
	return fallback;
}

bool ReadTextFile( const std::filesystem::path& path, std::string& text, std::string& error )
{
	const std::ifstream stream( path );
	if( !stream )
	{
		error = "Cannot read '" + path.u8string() + "'";
		return false;
	}
	std::stringstream contents;
	contents << stream.rdbuf();
	text = contents.str();
	return true;
}

bool WriteTextFile( const std::filesystem::path& path, const std::string& text, std::string& error )
{
	std::error_code ec;
	std::filesystem::create_directories( path.parent_path(), ec );
	std::ofstream stream( path, std::ios::trunc );
	if( !stream )
	{
		error = "Cannot write '" + path.u8string() + "'";
		return false;
	}
	stream << text;
	if( !stream )
	{
		error = "Cannot write '" + path.u8string() + "'";
		return false;
	}
	return true;
}

void AddRecentFile( std::vector<std::string>& recentFiles, const std::string& path, size_t maxCount )
{
	recentFiles.erase( std::remove( recentFiles.begin(), recentFiles.end(), path ), recentFiles.end() );
	recentFiles.insert( recentFiles.begin(), path );
	if( recentFiles.size() > maxCount )
	{
		recentFiles.resize( maxCount );
	}
}

}
