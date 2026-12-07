#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

#include <colony/sim/Simulation.hpp>
#include <colony/world/MapLoader.hpp>

namespace fs = std::filesystem;

namespace {
fs::path data_path(const std::string &relative) {
  return fs::path(COLONY_TEST_DATA_DIR) / relative;
}

void assert_tick_invariants(const colony::sim::Simulation &sim) {
  auto &world = sim.world();
  ASSERT_TRUE(world.check_invariants())
      << "World invariants broken at tick " << sim.tick();
  ASSERT_LE(sim.agents().size(), sim.config().max_agents);
  for (const auto &agent : sim.agents()) {
    if (agent.is_dead()) {
      EXPECT_FALSE(agent.has_claimed_task()) << "Dead agent still holds a task";
      continue;
    }
    ASSERT_TRUE(world.in_bounds(agent.position())) << "Agent out of bounds";
    EXPECT_NE(world[agent.position()].terrain, colony::world::TerrainType::Wall)
        << "Agent walked into a wall";
  }
}

std::unique_ptr<colony::sim::Simulation>
run_scenario(const fs::path &map_file, const fs::path &commands_file,
             std::uint32_t ticks, std::uint64_t seed = 42,
             colony::sim::SimulationConfig cfg = {}) {
  auto world_load_res = colony::world::MapLoader::load_from_file(map_file);
  if (std::holds_alternative<colony::world::MapParseError>(world_load_res)) {
    return std::make_unique<colony::sim::Simulation>();
  }
  auto world = std::get<colony::world::World>(std::move(world_load_res));
  auto commands = commands_file.empty()
                      ? colony::sim::CommandLogParseResult{}
                      : colony::sim::CommandLog::load_from_file(commands_file);
  std::vector<colony::agents::Agent> agents;
  agents.reserve(cfg.initial_agents_);
  for (std::uint32_t i = 1; i <= cfg.initial_agents_; i++) {
    agents.emplace_back(i, world.start_position());
  }
  auto sim = std::make_unique<colony::sim::Simulation>(
      std::move(world), std::move(agents), seed, std::move(commands.log_), cfg);
  for (std::uint32_t t = 0; t < ticks; ++t) {
    sim->step();
    assert_tick_invariants(*sim);
  }
  return sim;
}
} // namespace

TEST(IntegrationSmokeTest, ValidColonyWithBasicCommandsRunsCleanly) {
  auto sim = run_scenario(data_path("maps/valid_colony.txt"),
                          data_path("commands/valid_basic.txt"), 200);
  EXPECT_EQ(sim->tick(), 200u);
}

TEST(IntegrationDeterminismTest,
     IdenticalSeedsProduceIdentical1000TickStateWithRegrowth) {
  colony::sim::SimulationConfig cfg{};
  cfg.food_regrowth_interval = 12;
  cfg.food_regrowth_amount = 1;
  cfg.max_tile_food = 10;
  const auto map_file = data_path("maps/valid_colony.txt");
  const auto cmd_file = data_path("commands/valid_basic.txt");
  auto sim1 = run_scenario(map_file, cmd_file, 1000, /*seed=*/12345, cfg);
  auto sim2 = run_scenario(map_file, cmd_file, 1000, /*seed=*/12345, cfg);
  EXPECT_EQ(sim1->state_hash(), sim2->state_hash());
  EXPECT_EQ(sim1->stats().food_collected, sim2->stats().food_collected);
  EXPECT_EQ(sim1->stats().wood_collected, sim2->stats().wood_collected);
  EXPECT_EQ(sim1->agents().size(), sim2->agents().size());
}

TEST(IntegrationBalanceTest, SurvivalWithoutDirectivesIsAtMost30Percent) {
  constexpr std::uint64_t kSeedCount = 20;
  constexpr std::uint32_t kTicks = 1000;
  const auto map_file = data_path("scenarios/balance_hard_map.txt");
  std::size_t survived_colonies = 0;
  for (std::uint64_t seed = 1; seed <= kSeedCount; ++seed) {
    auto sim = run_scenario(map_file, /*commands_file=*/{}, kTicks, seed);
    bool any_alive = false;
    for (const auto &agent : sim->agents()) {
      if (agent.is_alive()) {
        any_alive = true;
        break;
      }
    }
    if (any_alive) {
      ++survived_colonies;
    }
  }
  const double survival_rate =
      static_cast<double>(survived_colonies) / static_cast<double>(kSeedCount);
  EXPECT_LE(survival_rate, 0.30) << "Survived " << survived_colonies
                                 << " out of " << kSeedCount << " seeds";
}

TEST(IntegrationScenariosTest, ScenarioA) {
  auto sim = run_scenario(data_path("scenarios/scenario_a_map.txt"),
                          data_path("scenarios/scenario_a_cmds.txt"), 400);
  EXPECT_FALSE(sim->agents().empty());
  EXPECT_GT(sim->stats().food_collected, 0u);
  EXPECT_GT(sim->stats().wood_collected, 0u);
  EXPECT_EQ(sim->stats().directives_accepted, 4u);
}

TEST(IntegrationScenariosTest, ScenarioG) {
  colony::sim::SimulationConfig cfg{};
  cfg.food_regrowth_interval = 0;
  auto sim =
      run_scenario(data_path("scenarios/scenario_g_map.txt"),
                   data_path("scenarios/scenario_g_cmds.txt"), 600, 42, cfg);
  EXPECT_GT(sim->stats().colonists_died, 0u);
}

TEST(IntegrationScenariosTest, ScenarioE) {
  auto sim = run_scenario(data_path("scenarios/scenario_e_map.txt"),
                          data_path("scenarios/scenario_e_cmds.txt"), 400);
  EXPECT_FALSE(sim->agents().empty());
  EXPECT_GT(sim->stats().food_collected, 0u);
}

TEST(IntegrationScenariosTest, ScenarioZh) {
  auto sim = run_scenario(data_path("scenarios/scenario_zh_map.txt"),
                          data_path("scenarios/scenario_zh_cmds.txt"), 300);
  EXPECT_GE(sim->stats().directives_accepted, 2u);
  EXPECT_GE(sim->stats().directives_rejected, 2u);
  EXPECT_GE(sim->stats().directives_cancelled, 1u);
  EXPECT_EQ(sim->stats().balance_changes, 1u);
}

TEST(IntegrationScenariosTest, ScenarioZ) {
  colony::sim::SimulationConfig cfg{};
  cfg.food_regrowth_interval = 12;
  cfg.food_regrowth_amount = 1;
  cfg.max_tile_food = 10;
  auto sim =
      run_scenario(data_path("scenarios/scenario_z_map.txt"),
                   data_path("scenarios/scenario_z_cmds.txt"), 1000, 42, cfg);
  EXPECT_EQ(sim->tick(), 1000u);
  EXPECT_FALSE(sim->agents().empty());
  EXPECT_GT(sim->stats().food_collected, 15u);
}