// Copyright © 2026 CCP ehf.

#pragma once

#include "animationSource.h"
#include "assetLoader.h"
#include "pathResolver.h"
#include "session.h"
#include "settings.h"

#include <imgui.h>

#include <string>

namespace animmarkup
{

/** Playback state of the animation in the preview. */
struct Playback
{
	static constexpr float MIN_SPEED = 0.1f;
	static constexpr float MAX_SPEED = 2.f;

	/** Seconds from the start of the animation. */
	float time = 0.f;
	bool playing = false;
	bool loop = true;
	float speed = 1.f;
};

/** Objects shared by the parts of the editor UI. */
struct AppContext
{
	editorcommon::PathResolver* resolver = nullptr;
	editorcommon::FileAssetLoader* loader = nullptr;
	EditorSession* session = nullptr;
	EditorSettings* settings = nullptr;
	AnimationSource* animation = nullptr;
	Playback* playback = nullptr;
	/** Scale of the UI; sizes in the settings are unscaled. */
	float uiScale = 1.f;

	/** Shows a message in the status bar. */
	void SetStatus( std::string message, bool error = false )
	{
		status = std::move( message );
		statusIsError = error;
		statusTime = ImGui::GetTime();
	}

	std::string status;
	bool statusIsError = false;
	double statusTime = 0.0;
};

/** Turns activation of the last ImGui item into an edit of the session, so that changing a value by dragging or
* typing is a single undo step. */
inline void TrackEdit( EditorSession& session )
{
	if( ImGui::IsItemActivated() )
	{
		session.BeginEdit();
	}
	if( ImGui::IsItemDeactivated() )
	{
		session.EndEdit();
	}
}

}
