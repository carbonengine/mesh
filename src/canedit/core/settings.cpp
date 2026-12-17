// Copyright © 2026 CCP ehf.

#include "settings.h"

#include "userSettings.h"

#include <nlohmann/json.hpp>

namespace canedit
{
namespace
{

void ReadFloat( const nlohmann::json& json, const char* key, float& value )
{
	const auto it = json.find( key );
	if( it != json.end() && it->is_number() )
	{
		value = it->get<float>();
	}
}

void ReadBool( const nlohmann::json& json, const char* key, bool& value )
{
	const auto it = json.find( key );
	if( it != json.end() && it->is_boolean() )
	{
		value = it->get<bool>();
	}
}
}

void EditorSettings::AddRecentFile( const std::string& path )
{
	editorcommon::AddRecentFile( recentFiles, path, MAX_RECENT_FILES );
}

std::filesystem::path GetDefaultSettingsPath()
{
	return editorcommon::GetUserConfigDirectory() / "CanEdit" / "settings.json";
}

std::string SettingsToJson( const EditorSettings& settings )
{
	nlohmann::json json;
	json["recentFiles"] = settings.recentFiles;
	json["uiScale"] = settings.uiScale;
	json["leftPanelWidth"] = settings.leftPanelWidth;
	json["rightPanelWidth"] = settings.rightPanelWidth;
	json["previewHeight"] = settings.previewHeight;
	json["parametersHeight"] = settings.parametersHeight;
	json["paletteHeight"] = settings.paletteHeight;
	json["markerEventsHeight"] = settings.markerEventsHeight;
	json["signalsHeight"] = settings.signalsHeight;
	json["highlightActivePaths"] = settings.highlightActivePaths;
	return json.dump( 1, '\t' );
}

bool SettingsFromJson( const std::string& text, EditorSettings& settings, std::string& error )
{
	const auto json = nlohmann::json::parse( text, nullptr, false );
	if( json.is_discarded() || !json.is_object() )
	{
		error = "Settings are not valid JSON";
		return false;
	}
	EditorSettings result;
	const auto prefixes = json.find( "prefixes" );
	if( prefixes != json.end() && prefixes->is_array() )
	{
		for( const auto& prefix : *prefixes )
		{
			if( prefix.is_object() )
			{
				result.legacyPrefixes.push_back( { prefix.value( "name", "" ), prefix.value( "directory", "" ) } );
			}
		}
	}
	const auto recent = json.find( "recentFiles" );
	if( recent != json.end() && recent->is_array() )
	{
		for( const auto& file : *recent )
		{
			if( file.is_string() )
			{
				result.recentFiles.push_back( file.get<std::string>() );
			}
		}
	}
	ReadFloat( json, "uiScale", result.uiScale );
	ReadFloat( json, "leftPanelWidth", result.leftPanelWidth );
	ReadFloat( json, "rightPanelWidth", result.rightPanelWidth );
	ReadFloat( json, "previewHeight", result.previewHeight );
	ReadFloat( json, "parametersHeight", result.parametersHeight );
	ReadFloat( json, "paletteHeight", result.paletteHeight );
	ReadFloat( json, "markerEventsHeight", result.markerEventsHeight );
	ReadFloat( json, "signalsHeight", result.signalsHeight );
	ReadBool( json, "highlightActivePaths", result.highlightActivePaths );
	settings = std::move( result );
	return true;
}

bool LoadSettings( const std::filesystem::path& path, EditorSettings& settings, std::string& error )
{
	std::error_code ec;
	if( !std::filesystem::exists( path, ec ) )
	{
		settings = EditorSettings{};
		return true;
	}
	std::string text;
	return editorcommon::ReadTextFile( path, text, error ) && SettingsFromJson( text, settings, error );
}

bool SaveSettings( const std::filesystem::path& path, const EditorSettings& settings, std::string& error )
{
	return editorcommon::WriteTextFile( path, SettingsToJson( settings ), error );
}

}
