// Copyright © 2026 CCP ehf.

#pragma once

#include "appContext.h"

#include <map>
#include <string>

namespace animmarkup
{

/** The File panel: the CMF file, the animations with markers, the blend settings of the current animation and the
* preview meshes. */
class FilePanel
{
public:
	void Draw( AppContext& context );

private:
	/** Draws the list of animations with markers, which selects the animation being edited, and adds, changes and
	* removes animations. */
	static void DrawAnimations( AppContext& context );
	/** Draws the blend settings of the current animation. */
	static void DrawBlending( AppContext& context );
	void DrawPreviewMeshes( AppContext& context );

	/** Text of the fields being edited, by field. */
	std::map<std::string, std::string> m_text;
};

/** The Properties panel: the selected marker, range, key, curve or track. */
class PropertiesPanel
{
public:
	void Draw( AppContext& context );

private:
	void DrawMarker( AppContext& context, const ItemRef& item );
	void DrawRange( AppContext& context, const ItemRef& item );
	static void DrawKey( AppContext& context, const ItemRef& item );
	void DrawCurve( AppContext& context, uint32_t track, uint32_t curve );
	void DrawTrack( AppContext& context, uint32_t track );

	std::map<std::string, std::string> m_text;
};

}
