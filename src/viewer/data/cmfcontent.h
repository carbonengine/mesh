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

/// Why a cmf file couldn't be used
enum class LoadErrorCode : uint8_t
{
	OpenFailed,
	ReadFailed,
	InvalidFile,
	// the file loaded, but can't be added as an animation source
	HasMeshes,
	NoAnimations,
	ModelHasNoSkeleton,
};

/// A cmf file that couldn't be used, and why
struct LoadError
{
	LoadErrorCode code;
	std::string filePath;
	/// untranslated message from the OS or the cmf validation, may be empty
	std::string detail;
};

namespace CmfContentLoader
{
/**
 * @brief Loads and validates a cmf file.
 * @param filePath The file to load.
 * @param error Receives the reason loading failed. Only written on failure.
 * @return The loaded content, or nullptr on failure.
 */
std::shared_ptr<CmfContent> LoadContentFromFile( const std::string& filePath, LoadError& error );
};
