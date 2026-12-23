// Copyright © 2026 CCP ehf.

#pragma once

namespace Log
{

namespace detail
{

enum class Level
{
	Error,
	Warning,
	Info,
	Debug,
};

/**
 * @brief Writes a printf-style formatted message with the prefix for @p level, followed by a newline.
 * Debug messages are only written when DEBUG_MODE is defined.
 */
void Write( Level level, const char* message, ... );

}

template <typename... Args>
void Error( const char* message, Args... args )
{
	detail::Write( detail::Level::Error, message, args... ); // NOLINT(cppcoreguidelines-pro-type-vararg) single printf-style sink behind the typed log API
}

template <typename... Args>
void Warning( const char* message, Args... args )
{
	detail::Write( detail::Level::Warning, message, args... ); // NOLINT(cppcoreguidelines-pro-type-vararg) single printf-style sink behind the typed log API
}

template <typename... Args>
void Info( const char* message, Args... args )
{
	detail::Write( detail::Level::Info, message, args... ); // NOLINT(cppcoreguidelines-pro-type-vararg) single printf-style sink behind the typed log API
}

template <typename... Args>
void Debug( const char* message, Args... args )
{
	detail::Write( detail::Level::Debug, message, args... ); // NOLINT(cppcoreguidelines-pro-type-vararg) single printf-style sink behind the typed log API
}
}
