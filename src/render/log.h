// Copyright © 2026 CCP ehf.

#pragma once

#include <cstdint>

namespace Log
{

enum class Level : uint8_t
{
	Error,
	Warning,
	Info,
	Debug
};

/// Writes a printf style formatted message with a level prefix. Debug messages are only written in debug builds.
void Write( Level level, const char* format, ... );

// The functions below are templates rather than C-style vararg functions so that calls to them are type checked
// by the compiler like any other call; Write is the single vararg sink.

template <typename... Args>
void Error( const char* format, Args... args )
{
	Write( Level::Error, format, args... );
}

template <typename... Args>
void Warning( const char* format, Args... args )
{
	Write( Level::Warning, format, args... );
}

template <typename... Args>
void Info( const char* format, Args... args )
{
	Write( Level::Info, format, args... );
}

template <typename... Args>
void Debug( const char* format, Args... args )
{
	Write( Level::Debug, format, args... );
}

}
