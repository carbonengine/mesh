// Copyright © 2026 CCP ehf.

#include "preview.h"

namespace animmarkup
{
namespace
{

constexpr ImU32 WARNING_COLOR = IM_COL32( 255, 190, 90, 255 );
constexpr ImU32 HINT_COLOR = IM_COL32( 200, 200, 200, 255 );

}

PreviewController::PreviewController( std::shared_ptr<Renderer> renderer, editorcommon::FileAssetLoader& loader ) :
	m_loader( &loader ),
	m_scene( std::move( renderer ) )
{
}

void PreviewController::BeginFrame()
{
	m_scene.BeginFrame();
}

void PreviewController::Reload()
{
	m_scene.Clear();
}

const std::vector<std::string>& PreviewController::GetModelErrors() const
{
	return m_scene.GetErrors();
}

void PreviewController::UpdateModels( const MarkerData& data )
{
	const bool isMesh = !data.previewMeshes.empty();
	auto references = data.previewMeshes;
	if( !isMesh && !data.cmfPath.empty() )
	{
		references.push_back( data.cmfPath );
	}
	if( references == m_scene.GetReferences() && isMesh == m_modelIsMesh && ( m_scene.GetModelCount() > 0 || !m_scene.GetErrors().empty() || references.empty() ) )
	{
		return;
	}
	m_modelIsMesh = isMesh;
	m_scene.LoadModels( std::move( references ), isMesh ? "Preview mesh: " : "Animation file: ", [this]( const std::string& reference, std::string& error ) -> std::shared_ptr<CmfContent> {
		const auto file = m_loader->LoadUnmanaged( reference, error );
		if( !file )
		{
			return nullptr;
		}
		auto content = editorcommon::PreviewScene::MakeContent( file->GetBytes(), reference );
		if( !content )
		{
			error = "'" + reference + "' is not a valid CMF file";
		}
		return content;
	} );
}

void PreviewController::Update( float deltaTime, const MarkerData& data, const AnimationSource& animation, float time )
{
	UpdateModels( data );
	// The skeleton of the animation file is bound to the models by bone names; without one, the models are posed with
	// their own skeleton
	const auto* skeleton = animation.GetSkeleton();
	if( skeleton == nullptr )
	{
		skeleton = m_scene.GetFirstSkeleton();
	}
	if( skeleton != nullptr )
	{
		animation.Sample( time, *skeleton, m_pose, m_blendShapeNames, m_blendShapeWeights );
	}
	else
	{
		m_pose = {};
		m_blendShapeNames.clear();
		m_blendShapeWeights.clear();
	}
	m_scene.ApplyPose( m_pose, m_blendShapeNames, m_blendShapeWeights.empty() ? nullptr : m_blendShapeWeights.data() );
	m_scene.Update( deltaTime );
}

void PreviewController::PrePass()
{
	m_scene.PrePass();
}

void PreviewController::Render()
{
	m_scene.Render();
}

void PreviewController::DrawViewport( const AnimationSource& animation )
{
	std::vector<editorcommon::OverlayMessage> messages;
	if( !animation.GetError().empty() )
	{
		messages.push_back( { WARNING_COLOR, animation.GetError() } );
	}
	if( m_scene.GetReferences().empty() )
	{
		messages.push_back( { HINT_COLOR, "Set the CMF file of the animation or a preview mesh" } );
	}
	m_scene.DrawViewport( messages );
}

}
