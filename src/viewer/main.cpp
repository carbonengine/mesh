// Copyright © 2025 CCP ehf.

#include <iostream>

#ifdef __APPLE__
#include <climits>
#include <cstdlib>
#include <string>
#include <vector>

#include <mach-o/dyld.h>
#include <sys/stat.h>
#endif

#include "application.h"

#ifdef __APPLE__
namespace
{
// Returns the absolute directory containing the running executable, or an empty string on failure
std::string GetExecutableDirectory()
{
	uint32_t size = 0;
	_NSGetExecutablePath( nullptr, &size );
	std::vector<char> path( size + 1, '\0' );
	if( _NSGetExecutablePath( path.data(), &size ) != 0 )
	{
		return {};
	}

	char resolved[PATH_MAX];
	if( realpath( path.data(), resolved ) == nullptr )
	{
		return {};
	}

	std::string fullPath( resolved );
	const auto slash = fullPath.find_last_of( '/' );
	return slash == std::string::npos ? std::string( "." ) : fullPath.substr( 0, slash );
}

bool PathExists( const std::string& path )
{
	struct stat info;
	return stat( path.c_str(), &info ) == 0;
}
}
#endif

void SetVulkanEnvironmentVariables()
{
#ifdef __APPLE__
	// There is no system Vulkan driver on macOS. MoltenVK and its ICD manifest are deployed next to the executable,
	// so point the Vulkan loader at them using an absolute path (a relative one would depend on the working directory).
	// Anything the user has set explicitly takes precedence.
	const std::string exeDir = GetExecutableDirectory();

	if( getenv( "VK_DRIVER_FILES" ) == nullptr && getenv( "VK_ICD_FILENAMES" ) == nullptr )
	{
		const std::string icdPath = exeDir + "/MoltenVK_icd.json";
		if( !exeDir.empty() && PathExists( icdPath ) )
		{
			setenv( "VK_DRIVER_FILES", icdPath.c_str(), 1 );
		}
		else
		{
			Log::Warning( "MoltenVK_icd.json was not found next to the executable (%s), relying on a system-wide Vulkan driver", exeDir.c_str() );
		}
	}

	if( getenv( "VK_LAYER_PATH" ) == nullptr )
	{
		const std::string layerPath = exeDir + "/explicit_layer.d";
		if( !exeDir.empty() && PathExists( layerPath ) )
		{
			setenv( "VK_LAYER_PATH", layerPath.c_str(), 1 );
		}
	}

	const char* driverFiles = getenv( "VK_DRIVER_FILES" );
	const char* layerPath = getenv( "VK_LAYER_PATH" );
	Log::Info( "VK_DRIVER_FILES is %s", driverFiles ? driverFiles : "(not set)" );
	Log::Info( "VK_LAYER_PATH is %s", layerPath ? layerPath : "(not set)" );
#endif
}

int main( int argc, char** argv )
{
	SetVulkanEnvironmentVariables();
	Application app;

	app.Initialize();
	if( argc > 1 )
	{
		for( int i = 1; i < argc; ++i )
		{
			Log::Info( "Loading file: %s", argv[i] );
			app.LoadCmfFile( argv[i] );
		}
	}
	app.Run();

	return EXIT_SUCCESS;
}
