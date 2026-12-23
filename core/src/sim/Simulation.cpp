#include <colony/sim/Simulation.hpp>

#include <algorithm>
#include <cassert>
#include <utility>
#include <variant>

namespace colony::sim {
namespace {
[[nodiscard]] constexpr CommandRejectReason
to_reject_reason(tasks::TaskError error) noexcept {
  switch (error) {
  case tasks::TaskError::None:
    return CommandRejectReason::None;
  case tasks::TaskError::OutOfBounds:
    return CommandRejectReason::OutOfBounds;
  case tasks::TaskError::NoResource:
    return CommandRejectReason::NoResource;
  case tasks::TaskError::DuplicateDirective:
    return CommandRejectReason::DuplicateDirective;
  case tasks::TaskError::TaskNotFound:
    return CommandRejectReason::TaskNotFound;
  case tasks::TaskError::AlreadyTerminal:
    return CommandRejectReason::AlreadyTerminal;
  default:
    return CommandRejectReason::TaskNotFound;
  }
}
} // namespace

Simulation::Simulation(world::World world,
                       std::vector<agents::Agent> initial_agents,
                       std::uint64_t seed, CommandLog command_log,
                       SimulationConfig config)
    : world_(std::move(world)), agents_(std::move(initial_agents)),
      command_log_(std::move(command_log)), config_(config), seed_(seed) {
  std::uint32_t max_id = 0;
  std::ranges::sort(agents_, {}, &agents::Agent::id);
  for (const auto &agent : agents_) {
    max_id = std::max(max_id, agent.id());
  }
  next_agent_id_ = max_id + 1;
  priority_policy_.set_food_weight(config_.initial_food_weight);
  task_board_.sync_with_world(world_);
  stats_.final_state_hash = state_hash();
}

void Simulation::apply_tick_commands() {
  std::span<const CommandEntry> comands_in_tick =
      command_log_.commands_for_tick(tick_);
  for (const auto &com : comands_in_tick) {
    CommandReceipt receipt{.tick_ = tick_, .command_ = com.command_};
    std::visit(
        [&receipt, this](const auto &cmd) {
          using T = std::decay_t<decltype(cmd)>;
          if constexpr (std::is_same_v<T, MarkDirective>) {
            auto res = task_board_.create_directive(world_, cmd.cell_);
            if (res.ok()) {
              receipt.accepted_ = true;
              receipt.reason_ = CommandRejectReason::None;
              stats_.directives_accepted++;
            } else {
              receipt.accepted_ = false;
              receipt.reason_ = to_reject_reason(res.error);
              stats_.directives_rejected++;
            }
          } else if constexpr (std::is_same_v<T, CancelTask>) {
            const tasks::Task *target = task_board_.find_task(cmd.task_id_);
            if (target != nullptr && !target->is_terminal() &&
                !target->is_directive()) {
              receipt.accepted_ = false;
              receipt.reason_ = CommandRejectReason::NotDirective;
            } else {
              auto res = task_board_.cancel(cmd.task_id_);
              if (res.ok()) {
                receipt.accepted_ = true;
                receipt.reason_ = CommandRejectReason::None;
                stats_.directives_cancelled++;
              } else {
                receipt.accepted_ = false;
                receipt.reason_ = to_reject_reason(res.error);
              }
            }
          } else if constexpr (std::is_same_v<T, SetBalance>) {
            if (cmd.food_weight_ <= tasks::PriorityPolicy::k_max_weight) {
              priority_policy_.set_food_weight(cmd.food_weight_);
              receipt.accepted_ = true;
              receipt.reason_ = CommandRejectReason::None;
              stats_.balance_changes++;
            } else {
              receipt.accepted_ = false;
              receipt.reason_ = CommandRejectReason::InvalidBalance;
            }
          }
        },
        com.command_);
    receipts_.push_back(std::move(receipt));
  }
}

void Simulation::update_world_and_needs() {
  for (auto &agent : agents_) {
    if (agent.is_alive()) {
      agent.needs().tick(config_.hunger_rate);
    }
  }
  const bool regrow_food = config_.food_regrowth_interval > 0 && tick_ > 0 &&
                           (tick_ % config_.food_regrowth_interval == 0);
  const bool regrow_wood = config_.wood_regrowth_interval > 0 && tick_ > 0 &&
                           (tick_ % config_.wood_regrowth_interval == 0);
  if (regrow_food || regrow_wood) {
    for (std::size_t y = 0; y < world_.height(); ++y) {
      for (std::size_t x = 0; x < world_.width(); ++x) {
        util::Cell current_cell{static_cast<decltype(util::Cell::x)>(x),
                                static_cast<decltype(util::Cell::y)>(y)};
        world::Tile &tile = world_[current_cell];
        if (regrow_food && tile.resource == world::ResourceType::Food &&
            tile.resource_amount < config_.max_tile_food) {
          tile.resource_amount =
              std::min(config_.max_tile_food,
                       tile.resource_amount + config_.food_regrowth_amount);
        } else if (regrow_wood && tile.resource == world::ResourceType::Wood &&
                   tile.resource_amount < config_.max_tile_wood) {
          tile.resource_amount =
              std::min(config_.max_tile_wood,
                       tile.resource_amount + config_.wood_regrowth_amount);
        }
      }
    }
  }
  task_board_.sync_with_world(world_);
}

std::vector<ai::Decision> Simulation::plan_intents() const {
  std::vector<ai::Decision> intents(agents_.size());
  for (std::size_t i = 0; i < agents_.size(); i++) {
    if (agents_[i].is_alive()) {
      util::Rng rng = util::Rng::for_agent(seed_, tick_, agents_[i].id());
      intents[i] =
          ai::decide(agents_[i], world_, task_board_, priority_policy_, rng);
    }
  }
  return intents;
}

void Simulation::commit_tick() {
  for (auto &agent : agents_) {
    if (agent.is_dead()) {
      task_board_.release_all_by_agent(agent.agent_id());
      agent.clear_claimed_task();
      stats_.colonists_died++;
    }
  }
  std::erase_if(agents_,
                [](const agents::Agent &agent) { return agent.is_dead(); });
  if (agents_.size() < config_.max_agents &&
      world_.stored_food() >= config_.birth_food_cost &&
      world_.stored_wood() >= config_.birth_wood_cost) {
    [[maybe_unused]] const bool food_paid =
        world_.consume_stored_food(config_.birth_food_cost);
    [[maybe_unused]] const bool wood_paid =
        world_.consume_stored_wood(config_.birth_wood_cost);
    assert(food_paid && wood_paid);
    agents_.emplace_back(next_agent_id_++, world_.start_position());
    stats_.colonists_born++;
  }
  tick_++;
  stats_.final_state_hash = state_hash();
  assert(world_.check_invariants());
}

void Simulation::step() {
  apply_tick_commands();
  update_world_and_needs();
  std::vector<ai::Decision> intends = plan_intents();
  resolve(intends, agents_, world_, task_board_, stats_,
          config_.resolve_config);
  commit_tick();
}

void Simulation::run(std::uint64_t max_ticks) {
  while (!is_finished(max_ticks)) {
    step();
  }
}

void Simulation::add_command(std::uint64_t tick, Command command) {
  command_log_.add(tick, std::move(command));
}

Snapshot Simulation::make_snapshot() const {
  Snapshot snap{};
  snap.tick = tick_;
  snap.food_weight = priority_policy_.food_weight();
  snap.stored_food = world_.stored_food();
  snap.stored_wood = world_.stored_wood();
  snap.agents.reserve(agents_.size());
  for (const auto &agent : agents_) {
    if (!agent.is_alive()) {
      continue;
    }
    const auto &inv = agent.get_inventory();
    snap.agents.push_back(AgentSnapshot{
        .id = agent.id(),
        .position = agent.position(),
        .hunger = agent.needs().hunger,
        .carrying_resource = inv.resource,
        .carrying_amount = inv.resource_amount,
    });
  }
  for (std::size_t y = 0; y < world_.height(); ++y) {
    for (std::size_t x = 0; x < world_.width(); ++x) {
      const util::Cell cell{static_cast<decltype(util::Cell::x)>(x),
                            static_cast<decltype(util::Cell::y)>(y)};
      const world::Tile &tile = world_[cell];
      if (tile.has_resource()) {
        snap.resource_tiles.push_back(ResourceTileSnapshot{
            .position = cell,
            .resource = tile.resource,
            .amount = tile.resource_amount,
        });
      }
    }
  }
  const auto all_tasks = task_board_.task_board();
  snap.tasks.reserve(all_tasks.size());
  for (const auto &task : all_tasks) {
    if (task.is_terminal()) {
      continue;
    }
    std::optional<std::uint32_t> claimed_by{};
    if (task.is_claimed() && task.assignee.is_valid()) {
      claimed_by = task.assignee.value();
    }
    snap.tasks.push_back(TaskSnapshot{
        .id = static_cast<std::uint64_t>(task.id.value()),
        .target_cell = task.target_cell,
        .priority = task.priority,
        .resource = task.resource,
        .claimed_by = claimed_by,
    });
  }
  snap.stats = StatsSnapshot{
      .alive_agents = snap.agents.size(),
      .dead_agents = static_cast<std::size_t>(stats_.colonists_died),
      .born_agents = static_cast<std::size_t>(stats_.colonists_born),
      .food_gathered = stats_.food_collected,
      .wood_gathered = stats_.wood_collected,
      .state_hash = stats_.final_state_hash,
  };
  return snap;
}

StaticMap Simulation::make_static_map() const {
  StaticMap map{};
  map.width = static_cast<std::uint32_t>(world_.width());
  map.height = static_cast<std::uint32_t>(world_.height());
  map.seed = seed_;
  map.start_position = world_.start_position();
  map.terrain.reserve(world_.width() * world_.height());
  for (std::size_t y = 0; y < world_.height(); ++y) {
    for (std::size_t x = 0; x < world_.width(); ++x) {
      const util::Cell cell{static_cast<decltype(util::Cell::x)>(x),
                            static_cast<decltype(util::Cell::y)>(y)};
      const auto &tile = world_[cell];
      map.terrain.push_back(tile.terrain);
      if (tile.terrain == world::TerrainType::Storage) {
        map.storage_cells.push_back(cell);
      }
    }
  }
  return map;
}

} // namespace colony::sim