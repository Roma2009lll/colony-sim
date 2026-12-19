#pragma once

#include <colony/tasks/PriorityPolicy.hpp>
#include <colony/tasks/TaskBoard.hpp>
#include <colony/world/World.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace colony::sim {

struct StaticMap {
  std::uint32_t width{0};
  std::uint32_t height{0};
  std::uint64_t seed{0};
  util::Cell start_position{};
  std::vector<world::TerrainType> terrain{};
  std::vector<util::Cell> storage_cells{};
};

struct AgentSnapshot {
  std::uint32_t id{0};
  util::Cell position{};
  float hunger{0.0f};
  world::ResourceType carrying_resource{world::ResourceType::None};
  std::uint32_t carrying_amount{0};
};

struct ResourceTileSnapshot {
  util::Cell position{};
  world::ResourceType resource{world::ResourceType::None};
  std::uint32_t amount{0}; 
};

struct TaskSnapshot {
  std::uint64_t id{0};
  util::Cell target_cell{};
  tasks::TaskPriority priority{tasks::TaskPriority::Normal};
  world::ResourceType resource{world::ResourceType::None};
  std::optional<std::uint32_t> claimed_by{};
};

struct CommandReceiptSnapShot {
  std::uint64_t command_id{0};
  std::uint64_t applied_tick{0};
  bool accepted{false};
  std::string reason{};
};

struct StatsSnapshot {
  std::size_t alive_agents{0};
  std::size_t dead_agents{0};
  std::size_t born_agents{0};
  std::uint64_t food_gathered{0};
  std::uint64_t wood_gathered{0};
  std::uint64_t state_hash{0};
};

struct Snapshot {
  std::uint64_t run_id{0};
  std::uint64_t tick{0};
  std::uint32_t food_weight{tasks::PriorityPolicy::k_default_food_weight};
  std::uint32_t stored_food{0};
  std::uint32_t stored_wood{0};
  std::vector<AgentSnapshot> agents{};
  std::vector<ResourceTileSnapshot> resource_tiles{};
  std::vector<TaskSnapshot> tasks{};
  std::vector<CommandReceiptSnapShot> recent_receipts{};
  StatsSnapshot stats{};
};

} // namespace colony::sim