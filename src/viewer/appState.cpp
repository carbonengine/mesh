// Copyright © 2026 CCP ehf.

#include "appState.h"

#include <map>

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
	exitRequested.CallCallbacks( *this );
	showUi.CallCallbacks( *this );
	uiScale.CallCallbacks( *this );

	viewState.CallCallbacks( *this );
	modelState.CallCallbacks( *this );
}

namespace
{
/**
 * @brief Remembers an axis usage index as visible when every mesh that has it shows it, and forgets it when any of them hides it.
 * Usage indices the model doesn't have keep what was remembered before.
 * @param visibleIndices The view state usage indices of the axis, kept between models.
 */
template <typename GetAxisStates>
void StoreVisibleAxes( StateCollection<MeshState>& meshStates, std::set<uint32_t>& visibleIndices, GetAxisStates getAxisStates )
{
	std::map<uint32_t, bool> visibleInAllMeshes;
	// non-const on purpose: State::GetValue() const returns a copy, and the axis states would then reference a destroyed temporary
	for( auto& state : meshStates )
	{
		const auto& axisStates = getAxisStates( state.GetValue() );
		for( const auto& axisState : axisStates )
		{
			const auto [index, visible] = axisState.GetValue();
			auto& visibleSoFar = visibleInAllMeshes.emplace( index, true ).first->second;
			visibleSoFar = visibleSoFar && visible;
		}
	}
	for( const auto& [index, visible] : visibleInAllMeshes )
	{
		if( visible )
		{
			visibleIndices.insert( index );
		}
		else
		{
			visibleIndices.erase( index );
		}
	}
}
}

uint32_t AppState::CountAudioOcclusionMeshes( bool visibleOnly ) const
{
	uint32_t count = 0;
	const auto& content = cmfContent.GetValue();
	if( content == nullptr )
	{
		return count;
	}
	const auto& cmfMeshes = content->m_cmfData->meshes;
	for( size_t i = 0; i < std::min( modelState.meshes.size(), static_cast<size_t>( cmfMeshes.size() ) ); ++i )
	{
		if( !cmfMeshes[i].audioOcclusionMesh.vertices.empty() && ( !visibleOnly || modelState.meshes[i].GetValue().audioOcclusionMesh.GetValue() ) )
		{
			++count;
		}
	}
	return count;
}

void AppState::StoreViewSettings()
{
	auto& meshStates = modelState.meshes;
	if( meshStates.empty() )
	{
		return;
	}

	// a setting is remembered as on when every mesh it applies to has it on, which is when its model checkbox shows checked
	viewState.wireframeOverlay = std::all_of( meshStates.begin(), meshStates.end(), []( State<MeshState>& meshState ) {
		return meshState.GetValue().wireframeOverlay.GetValue();
	} );

	// a model without any audio occlusion meshes keeps what was remembered before
	const uint32_t audioOcclusionMeshCount = CountAudioOcclusionMeshes( false );
	if( audioOcclusionMeshCount > 0 )
	{
		viewState.audioOcclusionMesh = CountAudioOcclusionMeshes( true ) == audioOcclusionMeshCount;
	}

	StoreVisibleAxes( meshStates, viewState.visibleNormals, []( const MeshState& meshState ) -> const auto& {
		return meshState.showVertexNormals;
	} );
	StoreVisibleAxes( meshStates, viewState.visibleTangents, []( const MeshState& meshState ) -> const auto& {
		return meshState.showVertexTangents;
	} );
	StoreVisibleAxes( meshStates, viewState.visibleBinormals, []( const MeshState& meshState ) -> const auto& {
		return meshState.showVertexBinormals;
	} );
}

void AppState::InitializeState( std::shared_ptr<CmfContent> data )
{
	// remember the display settings of the current model before its state is reset
	StoreViewSettings();
	modelState = {};

	cmfPath.SetValue( data != nullptr ? data->m_filePath : "" );
	// always fire the callbacks, reloading the same content must still update everything that depends on it
	cmfContent.ForceSetValue( std::move( data ) );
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
