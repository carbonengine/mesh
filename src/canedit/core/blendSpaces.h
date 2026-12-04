// Copyright © 2026 CCP ehf.

#pragma once

#include "cmf/animationnetworkbuilder.h"

#include <optional>
#include <type_traits>
#include <variant>

// Helpers for the blend space nodes: Blend1D, Blend2D, AdditiveBlend1D and AdditiveBlend2D. The additive nodes have the
// settings of the plain ones plus a base pose for each animation, so most of the editor handles all four alike.

namespace canedit
{

/** True for the settings of AdditiveBlend1D and AdditiveBlend2D nodes. */
template <typename Settings>
constexpr bool IS_ADDITIVE_BLEND_SPACE = std::is_same_v<Settings, cmf::AnimationAdditiveBlend1DSettings> || std::is_same_v<Settings, cmf::AnimationAdditiveBlend2DSettings>;

/** True for the settings of Blend2D and AdditiveBlend2D nodes. */
template <typename Settings>
constexpr bool IS_BLEND_2D_SPACE = std::is_same_v<Settings, cmf::AnimationBlend2DSettings> || std::is_same_v<Settings, cmf::AnimationAdditiveBlend2DSettings>;

/** True for the settings of blend space nodes. */
template <typename Settings>
constexpr bool IS_BLEND_SPACE = IS_ADDITIVE_BLEND_SPACE<Settings> || IS_BLEND_2D_SPACE<Settings> || std::is_same_v<Settings, cmf::AnimationBlend1DSettings>;

/** Calls visitor with the settings of a blend space node and returns true; returns false for other nodes. */
template <typename Visitor>
bool VisitBlendSpace( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const Visitor& visitor )
{
	const auto* data = graph.GetNode( node );
	if( data == nullptr )
	{
		return false;
	}
	return std::visit(
		[&visitor]( const auto& settings ) {
			if constexpr( IS_BLEND_SPACE<std::decay_t<decltype( settings )>> )
			{
				visitor( settings );
				return true;
			}
			else
			{
				return false;
			}
		},
		data->settings );
}

/** Sets all settings of a blend space node with the setter of its type. */
cmf::ValidationResult SetBlendSpaceSettings( cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationBlend1DSettings& settings );
cmf::ValidationResult SetBlendSpaceSettings( cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationBlend2DSettings& settings );
cmf::ValidationResult SetBlendSpaceSettings( cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationAdditiveBlend1DSettings& settings );
cmf::ValidationResult SetBlendSpaceSettings( cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node, const cmf::AnimationAdditiveBlend2DSettings& settings );

/** Returns 1 for Blend1D and AdditiveBlend1D nodes, 2 for Blend2D and AdditiveBlend2D nodes and 0 for other nodes. */
[[nodiscard]] uint32_t GetBlendSpaceDimensions( cmf::AnimationNodeType type );

/** Returns the settings of a Blend1D or AdditiveBlend1D node as Blend1D settings, without the base poses of the
* additive animations, for example to draw the animations; nullopt for other nodes. */
[[nodiscard]] std::optional<cmf::AnimationBlend1DSettings> GetBlend1DView( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node );

/** Returns the settings of a Blend2D or AdditiveBlend2D node as Blend2D settings, like GetBlend1DView. */
[[nodiscard]] std::optional<cmf::AnimationBlend2DSettings> GetBlend2DView( const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node );

}
