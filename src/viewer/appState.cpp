// Copyright © 2026 CCP ehf.

#include "appState.h"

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
	mouseState.CallCallbacks( *this );
	cameraTrigger.CallCallbacks( *this );
	cameraFocus.CallCallbacks( *this );

	cmfContent.CallCallbacks( *this );
	cmfPath.CallCallbacks( *this );
	cmfLoadRequest.CallCallbacks( *this );
	exitRequested.CallCallbacks( *this );
	showUi.CallCallbacks( *this );
	uiScale.CallCallbacks( *this );

	modelState.CallCallbacks( *this );
}

void AppState::ResetModelState()
{
	modelState = {};
}

LoadResult AppState::LoadContent( const std::string& filePath, std::shared_ptr<CmfContent>& content )
{
	LoadResult result = CmfContentLoader::LoadContentFromFile( filePath, content );
	if( !result.Succeeded() )
	{
		Log::Error( "Failed to load %s (error code %d) %s", filePath.c_str(), static_cast<int>( result.code ), result.detail.c_str() ); // NOLINT(cppcoreguidelines-pro-type-vararg) the log API is variadic
		failedLoads.push_back( result );
	}
	return result;
}
