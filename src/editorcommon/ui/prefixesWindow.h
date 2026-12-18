// Copyright © 2026 CCP ehf.

#pragma once

#include "pathResolver.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace editorcommon
{

/** The window that edits the path prefixes shared by the editors. */
class PrefixesWindow
{
public:
	/** Opens the window to edit a copy of prefixes. */
	void Open( std::vector<PathPrefix> prefixes );
	[[nodiscard]] bool IsOpen() const;

	/** Draws the window while it is open. Returns true when the edited prefixes are applied; prefixes then receives
	* them and the window closes. */
	bool Draw( float uiScale, std::vector<PathPrefix>& prefixes );

private:
	/** Draws the table row of an edited prefix, recording a removal request and the first validation error. */
	void DrawRow( size_t index, std::optional<size_t>& removed, std::string& error );

	std::vector<PathPrefix> m_edited;
	bool m_open = false;
};

}
