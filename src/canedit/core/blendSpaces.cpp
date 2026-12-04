// Copyright © 2026 CCP ehf.

#include "blendSpaces.h"

namespace canedit
{
namespace
{

// Copies the settings of a blend space to the settings of the plain blend space with the same axes; the animations
// lose their base poses
template <typename View, typename Settings>
View MakeView( const Settings& settings )
{
	View view;
	view.entries.assign( settings.entries.begin(), settings.entries.end() );
	view.synchronized = settings.synchronized;
	view.extrapolateSpeed = settings.extrapolateSpeed;
	view.minX = settings.minX;
	view.maxX = settings.maxX;
	if constexpr( IS_BLEND_2D_SPACE<Settings> )
	{
		view.inputNameX = settings.inputNameX;
		view.inputNameY = settings.inputNameY;
		view.minY = settings.minY;
		view.maxY = settings.maxY;
		view.smoothingX = settings.smoothingX;
		view.smoothingY = settings.smoothingY;
		view.smoothingTimeX = settings.smoothingTimeX;
		view.smoothingTimeY = settings.smoothingTimeY;
		view.mode = settings.mode;
	}
	else
	{
		view.inputName = settings.inputName;
		view.smoothing = settings.smoothing;
		view.smoothingTime = settings.smoothingTime;
	}
	return view;
}

}

cmf::ValidationResult SetBlendSpaceSettings( cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationBlend1DSettings& settings )
{
	return graph.SetBlend1D( node, settings );
}

cmf::ValidationResult SetBlendSpaceSettings( cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationBlend2DSettings& settings )
{
	return graph.SetBlend2D( node, settings );
}

cmf::ValidationResult SetBlendSpaceSettings( cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationAdditiveBlend1DSettings& settings )
{
	return graph.SetAdditiveBlend1D( node, settings );
}

cmf::ValidationResult SetBlendSpaceSettings( cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationAdditiveBlend2DSettings& settings )
{
	return graph.SetAdditiveBlend2D( node, settings );
}

uint32_t GetBlendSpaceDimensions( cmf::AnimationNodeType type )
{
	switch( type )
	{
	case cmf::AnimationNodeType::Blend1D:
	case cmf::AnimationNodeType::AdditiveBlend1D:
		return 1;
	case cmf::AnimationNodeType::Blend2D:
	case cmf::AnimationNodeType::AdditiveBlend2D:
		return 2;
	default:
		return 0;
	}
}

std::optional<cmf::AnimationBlend1DSettings> GetBlend1DView( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node )
{
	std::optional<cmf::AnimationBlend1DSettings> view;
	VisitBlendSpace( graph, node, [&view]( const auto& settings ) {
		if constexpr( !IS_BLEND_2D_SPACE<std::decay_t<decltype( settings )>> )
		{
			view = MakeView<cmf::AnimationBlend1DSettings>( settings );
		}
	} );
	return view;
}

std::optional<cmf::AnimationBlend2DSettings> GetBlend2DView( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node )
{
	std::optional<cmf::AnimationBlend2DSettings> view;
	VisitBlendSpace( graph, node, [&view]( const auto& settings ) {
		if constexpr( IS_BLEND_2D_SPACE<std::decay_t<decltype( settings )>> )
		{
			view = MakeView<cmf::AnimationBlend2DSettings>( settings );
		}
	} );
	return view;
}

}
