// Copyright © 2026 CCP ehf.

#pragma once

#include <cmf/animationnetworkbuilder.h>

#include <map>
#include <string>

namespace canedit
{

/** Name given to the first RuntimeAnimation node of a network; later nodes get it with a number appended. */
constexpr const char* DEFAULT_RUNTIME_ANIMATION_NAME = "RuntimeAnimation";

/** Returns the number of RuntimeAnimation nodes with each name in all graphs of a network: the root graph, subgraphs and
* state graphs. Nodes without a name are not counted. */
[[nodiscard]] std::map<std::string, uint32_t> CountRuntimeAnimationNames( const cmf::AnimationNetworkBuilder& network );

/** Returns a name no RuntimeAnimation node of a network has: DEFAULT_RUNTIME_ANIMATION_NAME, or the first free one of
* "RuntimeAnimation2", "RuntimeAnimation3" and so on. */
[[nodiscard]] std::string MakeUniqueRuntimeAnimationName( const cmf::AnimationNetworkBuilder& network );

}
