// Copyright © 2026 CCP ehf.

#include "assetLoader.h"

#include <cmf/animationmarkers.h>
#include <cmf/utils.h>

#include <fstream>
#include <iterator>

namespace editorcommon
{
namespace
{

bool ReadFile( const std::filesystem::path& path, std::vector<uint8_t>& bytes, std::string& error )
{
	std::ifstream stream( path, std::ios::binary );
	if( !stream )
	{
		error = "Cannot open '" + path.u8string() + "'";
		return false;
	}
	bytes.assign( std::istreambuf_iterator<char>( stream ), std::istreambuf_iterator<char>() );
	return true;
}

}

std::shared_ptr<const CmfFile> CmfFile::Load( const std::filesystem::path& path, std::string& error )
{
	std::vector<uint8_t> bytes;
	if( !ReadFile( path, bytes, error ) )
	{
		return nullptr;
	}
	auto file = FromBytes( std::move( bytes ), error );
	if( !file )
	{
		error = "'" + path.u8string() + "': " + error;
	}
	return file;
}

std::shared_ptr<const CmfFile> CmfFile::FromBytes( std::vector<uint8_t> bytes, std::string& error )
{
	cmf::ValidationOptions options;
	options.validateCrc = true;
	options.validateHeader = true;
	options.validateMainData = true;
	const auto result = cmf::ValidateFile( bytes.data(), bytes.size(), options );
	if( !result )
	{
		error = "invalid CMF file: " + result.error;
		return nullptr;
	}
	auto file = std::make_shared<CmfFile>();
	file->m_loaded = bytes;
	file->m_bytes = std::move( bytes );
	const auto& header = *reinterpret_cast<const cmf::Header*>( file->m_loaded.data() ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): the file was validated above
	auto& data = *reinterpret_cast<cmf::Data*>( file->m_loaded.data() + header.sections[0].offset ); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): section 0 holds the validated main data
	cmf::OffsetsToPointers( data );
	file->m_data = &data;
	return file;
}

const cmf::Data& CmfFile::GetData() const
{
	return *m_data;
}

const std::vector<uint8_t>& CmfFile::GetBytes() const
{
	return m_bytes;
}

FileAssetLoader::FileAssetLoader( const PathResolver& resolver ) :
	m_resolver( &resolver )
{
}

void FileAssetLoader::RequestLoadCmf( std::string_view path, CmfCallback onLoaded )
{
	auto it = m_entries.find( path );
	if( it == m_entries.end() )
	{
		it = m_entries.emplace( std::string( path ), Entry{} ).first;
	}
	auto& entry = it->second;
	if( !entry.file && entry.references == 0 )
	{
		std::string error;
		const auto physical = m_resolver->Resolve( path, &error );
		if( physical )
		{
			entry.file = CmfFile::Load( *physical, error );
		}
		entry.error = entry.file ? std::string() : error;
	}
	++entry.references;
	onLoaded( entry.file ? &entry.file->GetData() : nullptr );
}

void FileAssetLoader::ReleaseCmf( std::string_view path )
{
	auto it = m_entries.find( path );
	if( it == m_entries.end() || it->second.references == 0 )
	{
		return;
	}
	if( --it->second.references == 0 && !it->second.file )
	{
		// Failed loads are retried when the asset is requested again
		m_entries.erase( it );
	}
}

FileAssetLoader::FileEntry& FileAssetLoader::RequestFile( FileEntries& entries, std::string_view path, Validate validate, const char* kind ) const
{
	auto it = entries.find( path );
	if( it == entries.end() )
	{
		it = entries.emplace( std::string( path ), FileEntry{} ).first;
	}
	auto& entry = it->second;
	if( !entry.loaded && entry.references == 0 )
	{
		std::string error;
		const auto physical = m_resolver->Resolve( path, &error );
		entry.loaded = physical && ReadFile( *physical, entry.bytes, error );
		if( entry.loaded )
		{
			const auto result = validate( entry.bytes.data(), entry.bytes.size() );
			entry.loaded = result.valid;
			error = "'" + physical->u8string() + "': invalid " + kind + " file: " + result.error;
		}
		entry.error = entry.loaded ? std::string() : error;
	}
	++entry.references;
	return entry;
}

void FileAssetLoader::ReleaseFile( FileEntries& entries, std::string_view path )
{
	auto it = entries.find( path );
	if( it == entries.end() || it->second.references == 0 )
	{
		return;
	}
	if( --it->second.references == 0 && !it->second.loaded )
	{
		// Failed loads are retried when the file is requested again
		entries.erase( it );
	}
}

void FileAssetLoader::RequestLoadNetwork( std::string_view path, NetworkCallback onLoaded )
{
	const auto& entry = RequestFile( m_networkEntries, path, &cmf::can::ValidateFile, "CAN" );
	onLoaded( entry.loaded ? &cmf::can::GetNetworks( entry.bytes.data() ) : nullptr );
}

void FileAssetLoader::ReleaseNetwork( std::string_view path )
{
	ReleaseFile( m_networkEntries, path );
}

void FileAssetLoader::RequestLoadCam( std::string_view path, CamCallback onLoaded )
{
	const auto& entry = RequestFile( m_camEntries, path, &cmf::cam::ValidateFile, "CAM" );
	onLoaded( entry.loaded ? &cmf::cam::GetMarkerFile( entry.bytes.data() ) : nullptr );
}

void FileAssetLoader::ReleaseCam( std::string_view path )
{
	ReleaseFile( m_camEntries, path );
}

const std::string* FileAssetLoader::GetError( std::string_view path ) const
{
	const auto it = m_entries.find( path );
	if( it != m_entries.end() && it->second.references > 0 && !it->second.file )
	{
		return &it->second.error;
	}
	for( const auto* files : { &m_networkEntries, &m_camEntries } )
	{
		const auto file = files->find( path );
		if( file != files->end() && file->second.references > 0 && !file->second.loaded )
		{
			return &file->second.error;
		}
	}
	return nullptr;
}

std::vector<std::pair<std::string, std::string>> FileAssetLoader::GetErrors() const
{
	std::vector<std::pair<std::string, std::string>> errors;
	for( const auto& [path, entry] : m_entries )
	{
		if( entry.references > 0 && !entry.file )
		{
			errors.emplace_back( path, entry.error );
		}
	}
	for( const auto* files : { &m_networkEntries, &m_camEntries } )
	{
		for( const auto& [path, entry] : *files )
		{
			if( entry.references > 0 && !entry.loaded )
			{
				errors.emplace_back( path, entry.error );
			}
		}
	}
	return errors;
}

bool FileAssetLoader::IsLoaded( std::string_view path ) const
{
	const auto it = m_entries.find( path );
	const auto network = m_networkEntries.find( path );
	const auto cam = m_camEntries.find( path );
	return ( it != m_entries.end() && it->second.file != nullptr ) || ( network != m_networkEntries.end() && network->second.loaded ) || ( cam != m_camEntries.end() && cam->second.loaded );
}

std::shared_ptr<const CmfFile> FileAssetLoader::LoadUnmanaged( std::string_view path, std::string& error ) const
{
	const auto physical = m_resolver->Resolve( path, &error );
	if( !physical )
	{
		return nullptr;
	}
	return CmfFile::Load( *physical, error );
}

void FileAssetLoader::Flush()
{
	for( auto it = m_entries.begin(); it != m_entries.end(); )
	{
		it = it->second.references == 0 ? m_entries.erase( it ) : std::next( it );
	}
	for( auto* files : { &m_networkEntries, &m_camEntries } )
	{
		for( auto it = files->begin(); it != files->end(); )
		{
			it = it->second.references == 0 ? files->erase( it ) : std::next( it );
		}
	}
}

uint32_t FileAssetLoader::GetReferenceCount( std::string_view path ) const
{
	const auto it = m_entries.find( path );
	const auto network = m_networkEntries.find( path );
	const auto cam = m_camEntries.find( path );
	return ( it == m_entries.end() ? 0 : it->second.references ) + ( network == m_networkEntries.end() ? 0 : network->second.references ) + ( cam == m_camEntries.end() ? 0 : cam->second.references );
}

}
