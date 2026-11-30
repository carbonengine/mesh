// Copyright © 2026 CCP ehf.

#include "commands.h"
#include "cmffile.h"
#include "fbximport/occluder.h"

#include <nlohmann/json.hpp>

#include <iostream>

namespace
{

struct AudioOcclusionInfoArguments
{
	std::string path;
};

void AudioOcclusionInfo( CLI::App& app, AudioOcclusionInfoArguments& arguments )
{
	app.add_option( "file", arguments.path, "Path to CMF file" )->required()->check( CLI::ExistingFile );
	app.final_callback( [&arguments]() {
		CmfFile file( arguments.path );

		nlohmann::json meshes = nlohmann::json::array();
		for( const auto& mesh : file.GetData().meshes )
		{
			const auto& occlusion = mesh.audioOcclusionMesh;
			nlohmann::json entry{
				{ "name", cmf::ToStdString( mesh.name ) },
				{ "occlusionTriangles", occlusion.indices.size() / 3 },
				{ "notOccluder", occlusion.indices.empty() && occlusion.bounds.IsInitialized() }
			};
			const OccluderShape shape = MeasureOccluderShape( mesh, file.GetBufferManager() );
			entry["coverage"] = shape.coverage;
			entry["width"] = shape.width;
			entry["length"] = shape.length;
			meshes.push_back( entry );
		}
		std::cout << meshes.dump() << std::endl;
	} );
}
}

REGISTER_COMMAND( "audioocclusioninfo", "Prints how much each mesh in a CMF file can block sound, as JSON, without changing the file", &AudioOcclusionInfo );
