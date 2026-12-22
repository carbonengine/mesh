// Copyright © 2026 CCP ehf.

#pragma once

#include "animationSource.h"
#include "assetLoader.h"
#include "pathResolver.h"
#include "session.h"
#include "settings.h"

#include <imgui.h>

#include <map>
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

/** Values shown by the lane of a curve, from bottom to top. */
struct CurveValueRange
{
	float min = 0.f;
	float max = 1.f;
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
	/** Value ranges set for the lanes of curves, by curve name. The lanes of other curves fit their keys (see
	* GetCurveValueBounds). They are not saved. */
	std::map<std::string, CurveValueRange> curveValueRanges;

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

/** Returns the values the lane of a curve shows: the range set for it, or the bounds of its keys. */
inline CurveValueRange GetCurveValueRange( const AppContext& context, const Curve& curve )
{
	const auto set = context.curveValueRanges.find( curve.name );
	if( set != context.curveValueRanges.end() )
	{
		return set->second;
	}
	const auto [min, max] = GetCurveValueBounds( curve );
	return { min, max };
}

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
