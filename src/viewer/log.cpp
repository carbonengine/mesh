// Copyright © 2026 CCP ehf.

#include "log.h"

#include <stdarg.h>
#include <stdio.h>

namespace Log
{
namespace detail
{

void Write( Level level, const char* message, ... ) // NOLINT(modernize-avoid-variadic-functions) printf-style sink behind the typed Log templates
{
	const char* prefix = nullptr;
	switch( level )
	{
	case Level::Error:
		prefix = "[Error] ";
		break;
	case Level::Warning:
		prefix = "[Warning] ";
		break;
	case Level::Info:
		prefix = "[Info] ";
		break;
	case Level::Debug:
#ifdef DEBUG_MODE
		prefix = "[Debug] ";
		break;
#else
		return;
#endif
	}

	fputs( prefix, stdout );
	va_list args;
	va_start( args, message );
	vprintf( message, args );
	va_end( args );
	fputs( "\n", stdout );
}

}
}
