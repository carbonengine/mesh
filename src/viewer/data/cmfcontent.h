// Copyright © 2025 CCP ehf.

#pragma once

#include <cmf/cmf.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>


// Simple owner class for the cmf data
// only holds on to the content and provides access to the header and data and some utility functions
class CmfContent
{
public:
	CmfContent();
	CmfContent( std::vector<uint8_t> fileContent, std::string filePath );

	const uint8_t* Index( size_t sectionIndex, size_t offset ) const;

	CcpMath::Sphere GetBoundingSphere() const;

	cmf::Header* m_cmfHeader{ nullptr };
	cmf::Data* m_cmfData{ nullptr };

	std::vector<uint8_t> m_fileContent;

	std::string m_filePath{ "" };

private:
	mutable std::vector<std::unique_ptr<uint8_t[]>> m_decompressedSections;
};

/// Outcome of loading a cmf file
enum class LoadResultCode : uint8_t
{
	Success,
	OpenFailed,
	ReadFailed,
	InvalidFile,
};

/// The outcome of loading a cmf file
struct LoadResult
{
	LoadResultCode code{ LoadResultCode::Success };
	std::string filePath;
	/// untranslated message from the OS or the cmf validation, may be empty
	std::string detail;

	[[nodiscard]] bool Succeeded() const;
};

namespace CmfContentLoader
{
/**
 * @brief Loads and validates a cmf file.
 * @param filePath The file to load.
 * @param content Receives the loaded content, or nullptr on failure.
 * @return Success, or the reason loading failed.
 */
LoadResult LoadContentFromFile( const std::string& filePath, std::shared_ptr<CmfContent>& content );
};
