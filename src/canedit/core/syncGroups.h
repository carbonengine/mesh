// Copyright © 2026 CCP ehf.

#pragma once

#include <cmf/animationnetworkbuilder.h>

#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace canedit
{

/** All sync roles, in the order the editor lists them. */
constexpr std::array<cmf::AnimationSyncRole, 3> SYNC_ROLES = { cmf::AnimationSyncRole::WeightedLeader, cmf::AnimationSyncRole::Leader, cmf::AnimationSyncRole::Follower };

/** Returns the name of a sync role, as stored in documents and shown in the editor. */
[[nodiscard]] const char* GetSyncRoleName( cmf::AnimationSyncRole role );

/** Returns the sync role with a name, or nothing for unknown names. */
[[nodiscard]] std::optional<cmf::AnimationSyncRole> FindSyncRole( std::string_view name );

/** Returns the names of the sync groups used by the AnimationSample nodes of a network, in all of its graphs, sorted. */
[[nodiscard]] std::set<std::string> CollectSyncGroups( const cmf::AnimationNetworkBuilder& network );

/** Returns the sync groups of the AnimationSample nodes inside a node: in the graph of a Subgraph node, the state
* graphs of a StateMachine node or the loaded network of a NetworkReference node, including nested graphs and
* networks. */
[[nodiscard]] std::set<std::string> CollectContainedSyncGroups( const cmf::AnimationNetworkBuilder& network, const cmf::AnimationGraphBuilder& graph, cmf::AnimationNodeId node );

/** Returns the sync groups of the AnimationSample nodes in a graph, including nested graphs and networks. */
[[nodiscard]] std::set<std::string> CollectGraphSyncGroups( const cmf::AnimationNetworkBuilder& network, const cmf::AnimationGraphBuilder& graph );

/** Returns an index in [0, colorCount) for a sync group name, the same in every session, to pick its color. */
[[nodiscard]] uint32_t GetSyncGroupColorIndex( std::string_view group, uint32_t colorCount );

}
