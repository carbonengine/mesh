// Copyright © 2026 CCP ehf.

#include "commands.h"
#include "cmffile.h"
#include "fbximport/options.h"
#include "fbximport/mesh.h"

#include <algorithm>
#include <string_view>

namespace
{

struct GenerateAudioOcclusionArguments
{
	std::string path;
	std::string configPath;
	bool force = false;
};

void GenerateAudioOcclusion( CLI::App& app, GenerateAudioOcclusionArguments& arguments )
{
	app.add_option( "--config", arguments.configPath, "Path to a JSON config file that specifies audio occlusion options" )->check( CLI::ExistingFile );
	app.add_flag( "--force", arguments.force, "Force regeneration of audio occlusion data" );
	app.add_option( "file", arguments.path, "Path to CMF file" )->required()->check( CLI::ExistingFile );
	app.final_callback( [&arguments]() {
		CmfFile file( arguments.path );

		AudioOcclusionMeshOptions options;
		options.generate = true;
		if( !arguments.configPath.empty() )
		{
			const auto configFile = ReadFile( arguments.configPath.c_str() );
			try
			{
				options = nlohmann::json::parse( configFile.begin(), configFile.end() );
			}
			catch( const std::exception& e )
			{
				throw std::runtime_error( "Failed to parse config file " + arguments.configPath + ": " + std::string( e.what() ) );
			}
			if( !options.generate )
			{
				return;
			}
		}

		bool modified = false;

		auto& allocator = file.GetAllocator();
		auto& bufferManager = file.GetBufferManager();

		for( auto& mesh : file.GetData().meshes )
		{
			if( mesh.topology != cmf::MeshTopology::TriangleList )
			{
				continue;
			}
			// Bounds without triangles mark a mesh found not to occlude, which counts as generated.
			if( !mesh.audioOcclusionMesh.indices.empty() || mesh.audioOcclusionMesh.bounds.IsInitialized() )
			{
				if( !arguments.force )
				{
					continue;
				}
				modified = true;
			}
			mesh.audioOcclusionMesh = {};

			GenerateAudioOcclusionMesh( mesh, options, allocator, bufferManager );
			modified |= !mesh.audioOcclusionMesh.indices.empty() || mesh.audioOcclusionMesh.bounds.IsInitialized();
		}
		if( modified )
		{
			// A regenerated mesh replaces the options it was generated with before: a second entry with the same key makes the file invalid.
			constexpr std::string_view key = "generateaudioocclusion_options";
			const auto value = allocator.AllocateString( nlohmann::json( options ).dump() );
			auto& entries = file.GetMetadata().entries;
			auto found = std::find_if( entries.begin(), entries.end(), [&]( const cmf::MetadataEntry& entry ) { return cmf::ToStdString( entry.key ) == key; } );
			if( found != entries.end() )
			{
				found->value = value;
			}
			else
			{
				cmf::Modify( entries, allocator ).emplace_back( cmf::MetadataEntry{ allocator.AllocateString( std::string( key ) ), value } );
			}
			file.Save( arguments.path );
		}
	} );
}
}

REGISTER_COMMAND( "generateaudioocclusion", "Generates audio occlusion data for a CMF file", &GenerateAudioOcclusion );