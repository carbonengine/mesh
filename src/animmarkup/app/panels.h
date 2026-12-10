// Copyright © 2026 CCP ehf.

#pragma once

#include "appContext.h"

#include <map>
#include <string>

namespace animmarkup
{

/** The File panel: the animation the markers belong to and the preview meshes. */
class FilePanel
{
public:
	void Draw( AppContext& context );

private:
	void DrawPreviewMeshes( AppContext& context );

	/** Text of the fields being edited, by field. */
	std::map<std::string, std::string> m_text;
};

/** The Properties panel: the selected marker, range or track. */
class PropertiesPanel
{
public:
	void Draw( AppContext& context );

private:
	void DrawMarker( AppContext& context, const ItemRef& item );
	void DrawRange( AppContext& context, const ItemRef& item );
	void DrawTrack( AppContext& context, uint32_t track );

	std::map<std::string, std::string> m_text;
};

}
