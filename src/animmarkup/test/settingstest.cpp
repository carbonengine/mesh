// Copyright © 2026 CCP ehf.

#include "settings.h"
#include "testutils.h"

namespace animmarkuptest
{
namespace
{

constexpr float SCALE = 1.5f;
constexpr float HEIGHT = 123.f;

TEST( Settings, RoundTripThroughJson )
{
	animmarkup::EditorSettings settings;
	settings.recentFiles = { "a.cam", "b.cam" };
	settings.uiScale = SCALE;
	settings.timelineHeight = HEIGHT;

	animmarkup::EditorSettings loaded;
	std::string error;
	ASSERT_TRUE( animmarkup::SettingsFromJson( animmarkup::SettingsToJson( settings ), loaded, error ) ) << error;
	EXPECT_EQ( loaded.recentFiles, settings.recentFiles );
	EXPECT_EQ( loaded.uiScale, SCALE );
	EXPECT_EQ( loaded.timelineHeight, HEIGHT );
	EXPECT_EQ( loaded.leftPanelWidth, animmarkup::EditorSettings::DEFAULT_LEFT_PANEL_WIDTH );
}

TEST( Settings, MissingFilesGiveDefaults )
{
	const TemporaryDirectory directory;
	animmarkup::EditorSettings settings;
	settings.uiScale = SCALE;
	std::string error;
	ASSERT_TRUE( animmarkup::LoadSettings( directory.GetPath() / "missing.json", settings, error ) );
	EXPECT_EQ( settings.uiScale, 0.f );

	const auto path = directory.GetPath() / "sub" / "settings.json";
	settings.uiScale = SCALE;
	ASSERT_TRUE( animmarkup::SaveSettings( path, settings, error ) ) << error;
	animmarkup::EditorSettings loaded;
	ASSERT_TRUE( animmarkup::LoadSettings( path, loaded, error ) ) << error;
	EXPECT_EQ( loaded.uiScale, SCALE );
}

TEST( Settings, RecentFilesAreMostRecentFirstAndLimited )
{
	animmarkup::EditorSettings settings;
	for( size_t i = 0; i < animmarkup::EditorSettings::MAX_RECENT_FILES + 2; ++i )
	{
		settings.AddRecentFile( std::to_string( i ) );
	}
	EXPECT_EQ( settings.recentFiles.size(), animmarkup::EditorSettings::MAX_RECENT_FILES );
	settings.AddRecentFile( "5" );
	EXPECT_EQ( settings.recentFiles.front(), "5" );
}

}
}
