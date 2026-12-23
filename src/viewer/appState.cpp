// Copyright © 2026 CCP ehf.

#include "appState.h"

#include <filesystem>

bool MouseState::operator==( const MouseState& other ) const
{
	return position == other.position &&
		previousPosition == other.previousPosition &&
		wheelDelta == other.wheelDelta &&
		leftButton == other.leftButton &&
		middleButton == other.middleButton &&
		rightButton == other.rightButton;
}

void AppState::CallStateCallbacks()
{
	windowSize.CallCallbacks( *this );
	resetLayout.CallCallbacks( *this );
	mouseState.CallCallbacks( *this );
	cameraTrigger.CallCallbacks( *this );
	cameraFocus.CallCallbacks( *this );

	cmfContent.CallCallbacks( *this );
	cmfPath.CallCallbacks( *this );
	cmfLoadRequest.CallCallbacks( *this );
	openContentRequest.CallCallbacks( *this );
	exitRequested.CallCallbacks( *this );
	showUi.CallCallbacks( *this );
	uiScale.CallCallbacks( *this );

	viewState.CallCallbacks( *this );
	modelState.CallCallbacks( *this );
}

void AppState::InitializeState( std::shared_ptr<CmfContent> data )
{
	modelState = {};

	cmfPath.SetValue( data != nullptr ? data->m_filePath : "" );
	// always fire the callbacks, reloading the same content must still update everything that depends on it
	cmfContent.ForceSetValue( std::move( data ) );
}

std::shared_ptr<CmfContent> AppState::LoadContent( const std::string& filePath )
{
	LoadError error{};
	auto content = CmfContentLoader::LoadContentFromFile( filePath, error );
	if( content == nullptr )
	{
		Log::Error( "Failed to load %s (error code %d) %s", filePath.c_str(), static_cast<int>( error.code ), error.detail.c_str() ); // NOLINT(cppcoreguidelines-pro-type-vararg) the log API is variadic
		failedLoads.push_back( std::move( error ) );
	}
	return content;
}

bool AppState::CanAddAnimationSources() const
{
	const auto content = cmfContent.GetValue();
	return content != nullptr && !content->m_cmfData->skeletons.empty();
}

namespace
{
/// Whether two paths name the same file, whatever their spelling
bool IsSameFile( const std::string& a, const std::string& b )
{
	std::error_code error;
	return std::filesystem::equivalent( a, b, error ) && !error;
}
}

bool AppState::AddAnimationSource( const std::shared_ptr<CmfContent>& data )
{
	auto reject = [this, &data]( LoadErrorCode code ) {
		Log::Error( "Can't add %s as an animation source (error code %d)", data->m_filePath.c_str(), static_cast<int>( code ) ); // NOLINT(cppcoreguidelines-pro-type-vararg) the log API is variadic
		failedLoads.push_back( LoadError{ code, data->m_filePath, "" } );
		return false;
	};
	if( !CanAddAnimationSources() )
	{
		return reject( LoadErrorCode::ModelHasNoSkeleton );
	}
	if( !data->m_cmfData->meshes.empty() )
	{
		return reject( LoadErrorCode::HasMeshes );
	}
	if( data->m_cmfData->animations.empty() )
	{
		return reject( LoadErrorCode::NoAnimations );
	}

	// a file that is already listed is selected again, the model counts as listed
	auto content = cmfContent.GetValue();
	if( IsSameFile( content->m_filePath, data->m_filePath ) )
	{
		modelState.activeAnimationSource.SetValue( content );
		return true;
	}
	for( auto& source : modelState.animationSources )
	{
		auto sourceContent = source.GetValue();
		if( IsSameFile( sourceContent->m_filePath, data->m_filePath ) )
		{
			modelState.activeAnimationSource.SetValue( sourceContent );
			return true;
		}
	}

	modelState.animationSources.AddState( data );
	modelState.activeAnimationSource.SetValue( data );
	return true;
}

void AppState::LoadAnimationSource( const std::string& filePath )
{
	const auto data = LoadContent( filePath );
	if( data != nullptr )
	{
		AddAnimationSource( data );
	}
}
