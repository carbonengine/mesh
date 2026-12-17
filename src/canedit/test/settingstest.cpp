// Copyright © 2026 CCP ehf.

#include "settings.h"
#include "testutils.h"
#include "userSettings.h"

namespace canedittest
{
namespace
{

constexpr float SCALE = 1.5f;
constexpr float WIDTH = 123.f;

TEST( Settings, RoundTripThroughJson )
{
	canedit::EditorSettings settings;
	settings.recentFiles = { "a.cane", "b.cane" };
	settings.uiScale = SCALE;
	settings.leftPanelWidth = WIDTH;
	settings.markerEventsHeight = WIDTH;
	settings.highlightActivePaths = false;

	canedit::EditorSettings loaded;
	std::string error;
	ASSERT_TRUE( canedit::SettingsFromJson( canedit::SettingsToJson( settings ), loaded, error ) ) << error;
	EXPECT_TRUE( loaded.legacyPrefixes.empty() ) << "prefixes are shared by the editors, not stored in the settings";
	EXPECT_EQ( loaded.recentFiles, settings.recentFiles );
	EXPECT_EQ( loaded.uiScale, SCALE );
	EXPECT_EQ( loaded.leftPanelWidth, WIDTH );
	EXPECT_EQ( loaded.markerEventsHeight, WIDTH );
	EXPECT_FALSE( loaded.highlightActivePaths );
	EXPECT_EQ( loaded.rightPanelWidth, canedit::EditorSettings::DEFAULT_RIGHT_PANEL_WIDTH );
}

TEST( Settings, PrefixesOfOlderVersionsAreRead )
{
	canedit::EditorSettings settings;
	std::string error;
	ASSERT_TRUE( canedit::SettingsFromJson( R"({ "prefixes": [ { "name": "res", "directory": "c:/content" } ] })", settings, error ) ) << error;
	EXPECT_EQ( settings.legacyPrefixes, ( std::vector<editorcommon::PathPrefix>{ { "res", "c:/content" } } ) );
	EXPECT_TRUE( settings.highlightActivePaths ) << "settings of older versions highlight active paths";
}

TEST( Settings, MissingFilesGiveDefaults )
{
	const TemporaryDirectory directory;
	canedit::EditorSettings settings;
	settings.uiScale = SCALE;
	std::string error;
	ASSERT_TRUE( canedit::LoadSettings( directory.GetPath() / "missing.json", settings, error ) );
	EXPECT_EQ( settings.uiScale, 0.f );

	const auto path = directory.GetPath() / "sub" / "settings.json";
	settings.uiScale = SCALE;
	ASSERT_TRUE( canedit::SaveSettings( path, settings, error ) ) << error;
	canedit::EditorSettings loaded;
	ASSERT_TRUE( canedit::LoadSettings( path, loaded, error ) ) << error;
	EXPECT_EQ( loaded.uiScale, SCALE );
}

TEST( Settings, InvalidJsonIsAnError )
{
	canedit::EditorSettings settings;
	std::string error;
	EXPECT_FALSE( canedit::SettingsFromJson( "{ nope", settings, error ) );
	EXPECT_FALSE( error.empty() );
}

TEST( Settings, RecentFilesAreMostRecentFirstAndLimited )
{
	canedit::EditorSettings settings;
	for( size_t i = 0; i < canedit::EditorSettings::MAX_RECENT_FILES + 2; ++i )
	{
		settings.AddRecentFile( std::to_string( i ) );
	}
	EXPECT_EQ( settings.recentFiles.size(), canedit::EditorSettings::MAX_RECENT_FILES );
	settings.AddRecentFile( "5" );
	EXPECT_EQ( settings.recentFiles.front(), "5" );
	EXPECT_EQ( std::count( settings.recentFiles.begin(), settings.recentFiles.end(), "5" ), 1 );
}

}
}

namespace canedittest
{
namespace
{

TEST( SharedPrefixes, RoundTripThroughJson )
{
	const std::vector<editorcommon::PathPrefix> prefixes = { { "res", "c:/content" }, { "art", "/art" } };
	std::vector<editorcommon::PathPrefix> loaded;
	std::string error;
	ASSERT_TRUE( editorcommon::PrefixesFromJson( editorcommon::PrefixesToJson( prefixes ), loaded, error ) ) << error;
	EXPECT_EQ( loaded, prefixes );
	EXPECT_FALSE( editorcommon::PrefixesFromJson( "[ nope", loaded, error ) );
}

TEST( SharedPrefixes, MissingFileIsCreatedFromTheFallback )
{
	const TemporaryDirectory directory;
	const auto path = directory.GetPath() / "tools" / "pathPrefixes.json";
	const std::vector<editorcommon::PathPrefix> legacy = { { "res", "c:/content" } };
	std::vector<std::string> errors;
	EXPECT_EQ( editorcommon::LoadSharedPrefixes( path, legacy, errors ), legacy );
	EXPECT_TRUE( errors.empty() );
	ASSERT_TRUE( std::filesystem::exists( path ) );

	// Once the file exists, it wins over the fallback
	const std::vector<editorcommon::PathPrefix> edited = { { "art", "/art" } };
	std::string error;
	ASSERT_TRUE( editorcommon::SavePrefixes( path, edited, error ) ) << error;
	EXPECT_EQ( editorcommon::LoadSharedPrefixes( path, legacy, errors ), edited );
	EXPECT_TRUE( errors.empty() );
}

TEST( SharedPrefixes, NoFileAndNoFallbackCreatesNothing )
{
	const TemporaryDirectory directory;
	const auto path = directory.GetPath() / "pathPrefixes.json";
	std::vector<std::string> errors;
	EXPECT_TRUE( editorcommon::LoadSharedPrefixes( path, {}, errors ).empty() );
	EXPECT_FALSE( std::filesystem::exists( path ) );
}

TEST( SharedPrefixes, InvalidFilesAreReported )
{
	const TemporaryDirectory directory;
	const auto path = directory.GetPath() / "pathPrefixes.json";
	std::string error;
	ASSERT_TRUE( editorcommon::WriteTextFile( path, "{ nope", error ) ) << error;
	std::vector<std::string> errors;
	EXPECT_TRUE( editorcommon::LoadSharedPrefixes( path, { { "res", "c:/content" } }, errors ).empty() );
	EXPECT_EQ( errors.size(), 1u );
}

}
}
