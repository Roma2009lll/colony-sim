#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include <colony/agents/Agent.hpp>
#include <colony/sim/CommandLog.hpp>
#include <colony/sim/Simulation.hpp>
#include <colony/util/Rng.hpp>
#include <colony/world/MapLoader.hpp>

namespace fs = std::filesystem;

namespace {

using colony::agents::Agent;
using colony::sim::CommandLog;
using colony::sim::CommandRejectReason;
using colony::sim::Simulation;
using colony::sim::SimulationConfig;
using colony::tasks::TaskState;
using colony::util::Cell;
using colony::world::ResourceType;

[[nodiscard]] fs::path data_path(const std::string &relative) {
  return fs::path(COLONY_TEST_DATA_DIR) / relative;
}

[[nodiscard]] fs::path scenario(const std::string &name) {
  return data_path("scenarios/" + name);
}

// Будь-яка помилка підготовки сценарію (немає файлу, неправильна карта чи
// команди) кидає виняток: тест падає, а не проходить на порожній симуляції.
[[nodiscard]] std::unique_ptr<Simulation>
make_sim(const fs::path &map_file, const fs::path &commands_file = {},
         std::uint64_t seed = 42, SimulationConfig cfg = {}) {
  auto loaded = colony::world::MapLoader::load_from_file(map_file.string());
  if (std::holds_alternative<colony::world::MapParseError>(loaded)) {
    throw std::runtime_error(
        "cannot load map " + map_file.string() + ": " +
        std::string(colony::world::MapLoader::to_string(
            std::get<colony::world::MapParseError>(loaded))));
  }
  auto world = std::get<colony::world::World>(std::move(loaded));
  CommandLog log;
  if (!commands_file.empty()) {
    auto parsed = CommandLog::load_from_file(commands_file);
    if (!parsed.ok_) {
      throw std::runtime_error("cannot load commands " +
                               commands_file.string() + " (line " +
                               std::to_string(parsed.error_line_) +
                               "): " + parsed.error_message_);
    }
    log = std::move(parsed.log_);
  }
  std::vector<Agent> agents;
  for (std::uint32_t i = 1; i <= cfg.initial_agents_; ++i) {
    agents.emplace_back(i, world.start_position());
  }
  return std::make_unique<Simulation>(std::move(world), std::move(agents), seed,
                                      std::move(log), cfg);
}

// Інваріанти стану, які мають триматися після КОЖНОГО такту.
// Повертає опис першого порушення або порожній рядок.
[[nodiscard]] std::string find_violation(const Simulation &sim) {
  const auto &world = sim.world();
  const auto &board = sim.task_board();
  const auto &stats = sim.stats();

  if (!world.check_invariants()) {
    return "world invariants broken";
  }
  if (sim.agents().size() > sim.config().max_agents) {
    return "more agents than max_agents";
  }
  if (stats.colonists_born + sim.config().initial_agents_ !=
      stats.colonists_died + sim.agents().size()) {
    return "born + initial != died + alive";
  }

  std::set<std::uint32_t> agent_ids;
  for (const Agent &agent : sim.agents()) {
    if (!agent_ids.insert(agent.id()).second) {
      return "duplicate agent id " + std::to_string(agent.id());
    }
    if (agent.is_dead()) {
      return "dead agent was not removed";
    }
    if (!world.in_bounds(agent.position()) ||
        !world[agent.position()].is_walkable()) {
      return "agent " + std::to_string(agent.id()) + " is outside the map or in a wall";
    }
    const auto hunger = agent.needs().hunger;
    if (!(hunger >= 0.0f && hunger < 100.0f)) {
      return "hunger out of range";
    }
    const auto &inv = agent.get_inventory();
    if (agent.has_resource() &&
        (inv.resource_amount == 0 ||
         inv.resource_amount > sim.config().resolve_config.max_inventory)) {
      return "inventory amount out of range";
    }
    if (agent.has_claimed_task()) {
      const auto *task = board.find_task(agent.claimed_task_id());
      if (task == nullptr || !task->is_claimed() ||
          task->assignee != agent.agent_id()) {
        return "agent " + std::to_string(agent.id()) +
               " holds a task that is not claimed by it";
      }
    }
  }

  std::set<std::pair<int, int>> active_cells;
  const auto tasks = board.task_board();
  for (std::size_t i = 0; i < tasks.size(); ++i) {
    const auto &task = tasks[i];
    if (task.id.value() != i) {
      return "task id is not equal to its index";
    }
    if (task.is_terminal()) {
      continue;
    }
    if (!active_cells.insert({task.target_cell.x, task.target_cell.y}).second) {
      return "two active tasks on one cell";
    }
    if (!world.in_bounds(task.target_cell)) {
      return "active task outside the map";
    }
    const auto &tile = world[task.target_cell];
    if (!tile.has_resource() || tile.resource != task.resource) {
      return "active task does not match the resource node";
    }
    if (task.is_open() && task.assignee.is_valid()) {
      return "open task has an assignee";
    }
    if (task.is_claimed()) {
      const auto owner = std::ranges::find_if(
          sim.agents(),
          [&](const Agent &a) { return a.agent_id() == task.assignee; });
      if (owner == sim.agents().end()) {
        return "claimed task belongs to a missing agent";
      }
      if (owner->claimed_task_id() != task.id) {
        return "claimed task is not the agent's claimed task";
      }
    }
  }
  return {};
}

// Робить n тактів, після кожного перевіряє інваріанти.
void run_ticks(Simulation &sim, std::uint32_t n) {
  for (std::uint32_t i = 0; i < n; ++i) {
    sim.step();
    const std::string violation = find_violation(sim);
    ASSERT_TRUE(violation.empty())
        << "tick " << sim.tick() << ": " << violation;
  }
}

[[nodiscard]] SimulationConfig config_with_agents(std::uint32_t agents) {
  SimulationConfig cfg{};
  cfg.initial_agents_ = agents;
  return cfg;
}

[[nodiscard]] bool tile_has_resource(const Simulation &sim, Cell cell) {
  return sim.world()[cell].has_resource();
}

// ---------------------------------------------------------------------------
// Сценарії плану, розділ «Етап 6 — Перевірка»
// ---------------------------------------------------------------------------

// (а) Один колоніст і їжа поруч виживає значно довше за час голодної смерті.
TEST(IntegrationScenarios, A_OneColonistWithFoodNextToItSurvives) {
  auto sim = make_sim(scenario("a_adjacent_food_map.txt"), {}, 42,
                      config_with_agents(1));
  float max_hunger = 0.0f;
  for (std::uint32_t t = 0; t < 600; ++t) {
    ASSERT_NO_FATAL_FAILURE(run_ticks(*sim, 1));
    for (const Agent &a : sim->agents()) {
      max_hunger = std::max(max_hunger, a.needs().hunger);
    }
  }
  EXPECT_EQ(sim->tick(), 600u);
  EXPECT_EQ(sim->agents().size(), 1u);
  EXPECT_EQ(sim->stats().colonists_died, 0u);
  EXPECT_LE(max_hunger, 70.0f) << "the colonist must eat as soon as it is hungry";
  EXPECT_GT(sim->stats().food_collected, 0u);
}

// (г) Стіни: вузол у запечатаній кімнаті недосяжний. Директива на нього
// приймається, але ніхто не «застрягає» з нею, а доступні вузли опрацьовуються.
TEST(IntegrationScenarios, G_SealedPocketDoesNotFreezeColonists) {
  auto sim = make_sim(scenario("g_sealed_pocket_map.txt"),
                      scenario("g_sealed_pocket_cmds.txt"), 42,
                      config_with_agents(2));
  const Cell pocket{7, 4};
  const Cell outside_wood{2, 6};
  ASSERT_TRUE(tile_has_resource(*sim, pocket));
  ASSERT_TRUE(tile_has_resource(*sim, outside_wood));

  ASSERT_NO_FATAL_FAILURE(run_ticks(*sim, 200));

  EXPECT_EQ(sim->stats().directives_accepted, 1u);
  EXPECT_EQ(sim->agents().size(), 2u);
  EXPECT_EQ(sim->stats().colonists_died, 0u);
  // Доступне дерево зібрано повністю (один вузол з 10 одиниць), недоступне не чіпали.
  EXPECT_FALSE(tile_has_resource(*sim, outside_wood));
  EXPECT_EQ(sim->stats().wood_collected, 10u);
  EXPECT_EQ(sim->world()[pocket].resource_amount, 10u);
  // Директива лишилась відкритою: нею не володіє жоден колоніст.
  const auto *active = sim->task_board().active_task_at(pocket);
  ASSERT_NE(active, nullptr);
  EXPECT_TRUE(active->is_directive());
  EXPECT_EQ(active->state, TaskState::Open);
  // Їжа ззовні не закінчилась: колонію не паралізовано.
  EXPECT_GT(sim->stats().food_collected, 10u);
}

// (е) Директива веде колоніста до названого вузла замість ближнього.
TEST(IntegrationScenarios, E_DirectiveSendsColonistToTheNamedNodeNotTheNearestOne) {
  const Cell near_node{5, 1};
  const Cell far_node{15, 1};
  {
    // Без директиви колоніст іде до ближнього вузла: він вичерпаний на 3-му такті.
    auto sim = make_sim(scenario("e_far_directive_map.txt"), {}, 42,
                        config_with_agents(1));
    ASSERT_NO_FATAL_FAILURE(run_ticks(*sim, 15));
    EXPECT_FALSE(tile_has_resource(*sim, near_node));
    EXPECT_EQ(sim->world()[far_node].resource_amount, 10u);
  }
  {
    // З директивою на дальній вузол (12 клітинок) той вичерпується на 13-му
    // такті, а ближній за цей час лишається недоторканим.
    auto sim = make_sim(scenario("e_far_directive_map.txt"),
                        scenario("e_far_directive_cmds.txt"), 42,
                        config_with_agents(1));
    ASSERT_NO_FATAL_FAILURE(run_ticks(*sim, 12));
    EXPECT_EQ(sim->world()[far_node].resource_amount, 10u);
    ASSERT_NO_FATAL_FAILURE(run_ticks(*sim, 1));
    EXPECT_FALSE(tile_has_resource(*sim, far_node));
    EXPECT_EQ(sim->world()[near_node].resource_amount, 10u);
    EXPECT_EQ(sim->stats().directives_accepted, 1u);
    // Виконана директива закрита, а колоніст несе здобуте на склад.
    EXPECT_EQ(sim->stats().tasks_completed, 1u);
  }
}

// (ж) Зміна балансу змінює співвідношення видобутого.
TEST(IntegrationScenarios, Zh_BalanceChangesTheRatioOfCollectedResources) {
  const auto map = scenario("zh_balance_map.txt");
  {
    auto sim = make_sim(map, scenario("zh_food_cmds.txt"), 42,
                        config_with_agents(3));
    ASSERT_NO_FATAL_FAILURE(run_ticks(*sim, 40));
    EXPECT_EQ(sim->priority_policy().food_weight(), 100u);
    EXPECT_EQ(sim->stats().wood_collected, 0u);
    EXPECT_GE(sim->stats().food_collected, 40u);
  }
  {
    auto sim = make_sim(map, scenario("zh_wood_cmds.txt"), 42,
                        config_with_agents(3));
    ASSERT_NO_FATAL_FAILURE(run_ticks(*sim, 40));
    EXPECT_EQ(sim->priority_policy().food_weight(), 0u);
    EXPECT_EQ(sim->stats().food_collected, 0u);
    EXPECT_GE(sim->stats().wood_collected, 40u);
  }
  {
    // Зміна посеред прогону: до такту 40 збирають їжу, після нього деревину.
    auto sim = make_sim(map, scenario("zh_switch_cmds.txt"), 42,
                        config_with_agents(3));
    ASSERT_NO_FATAL_FAILURE(run_ticks(*sim, 40));
    const auto food_before = sim->stats().food_collected;
    const auto wood_before = sim->stats().wood_collected;
    EXPECT_EQ(wood_before, 0u);
    ASSERT_NO_FATAL_FAILURE(run_ticks(*sim, 40));
    EXPECT_EQ(sim->stats().balance_changes, 2u);
    const auto food_gain = sim->stats().food_collected - food_before;
    const auto wood_gain = sim->stats().wood_collected - wood_before;
    // Лишається лише їжа, яку колоністи вже несли в момент перемикання.
    EXPECT_GT(wood_gain, 3 * food_gain);
  }
}

// (з) Директива на вичерпаний вузол відхиляється, інваріанти цілі.
TEST(IntegrationScenarios, Z_DirectiveOnAnExhaustedNodeIsRejected) {
  SimulationConfig cfg = config_with_agents(1);
  cfg.food_regrowth_interval = 0; // вичерпаний кущ не відростає
  auto sim = make_sim(scenario("z_exhausted_map.txt"),
                      scenario("z_exhausted_cmds.txt"), 42, cfg);
  ASSERT_NO_FATAL_FAILURE(run_ticks(*sim, 59));
  // До повторних директив обидва вузли вже вичерпано й директиви виконано.
  EXPECT_FALSE(tile_has_resource(*sim, Cell{4, 1}));
  EXPECT_FALSE(tile_has_resource(*sim, Cell{5, 1}));
  EXPECT_EQ(sim->stats().directives_accepted, 2u);
  EXPECT_EQ(sim->stats().tasks_completed, 2u);
  EXPECT_EQ(sim->stats().directives_rejected, 0u);

  ASSERT_NO_FATAL_FAILURE(run_ticks(*sim, 20));
  EXPECT_EQ(sim->stats().directives_accepted, 2u);
  EXPECT_EQ(sim->stats().directives_rejected, 2u);
  const auto receipts = sim->receipts();
  ASSERT_EQ(receipts.size(), 4u);
  for (std::size_t i = 0; i < 2; ++i) {
    EXPECT_TRUE(receipts[i].ok());
  }
  for (std::size_t i = 2; i < 4; ++i) {
    EXPECT_EQ(receipts[i].tick_, 60u);
    EXPECT_FALSE(receipts[i].accepted_);
    EXPECT_EQ(receipts[i].reason_, CommandRejectReason::NoResource);
  }
  EXPECT_EQ(sim->agents().size(), 1u);
}

// ---------------------------------------------------------------------------
// Інваріанти й випадкові команди (фазз із фіксованим seed)
// ---------------------------------------------------------------------------

[[nodiscard]] CommandLog random_command_log(std::uint64_t seed,
                                            std::uint32_t ticks, int width,
                                            int height) {
  colony::util::Rng rng(seed);
  CommandLog log;
  for (std::uint32_t tick = 0; tick < ticks; ++tick) {
    if (!rng.chance(0.25)) {
      continue;
    }
    switch (rng.range(0, 2)) {
    case 0: // клітинки навмисно виходять за межі карти
      log.add(tick, colony::sim::MarkDirective{Cell{rng.range(-3, width + 2),
                                                    rng.range(-3, height + 2)}});
      break;
    case 1: // частина id не існує
      log.add(tick, colony::sim::CancelTask{colony::tasks::TaskId{
                        static_cast<std::uint32_t>(rng.range(0, 150))}});
      break;
    default: // частина значень більша за 100
      log.add(tick, colony::sim::SetBalance{
                        static_cast<std::uint32_t>(rng.range(0, 130))});
      break;
    }
  }
  return log;
}

[[nodiscard]] std::unique_ptr<Simulation>
make_fuzz_sim(std::uint64_t seed, std::uint32_t ticks) {
  auto loaded = colony::world::MapLoader::load_from_file(
      data_path("maps/valid_colony.txt").string());
  if (std::holds_alternative<colony::world::MapParseError>(loaded)) {
    throw std::runtime_error("cannot load valid_colony.txt");
  }
  auto world = std::get<colony::world::World>(std::move(loaded));
  const int w = static_cast<int>(world.width());
  const int h = static_cast<int>(world.height());
  std::vector<Agent> agents;
  for (std::uint32_t i = 1; i <= 4; ++i) {
    agents.emplace_back(i, world.start_position());
  }
  SimulationConfig cfg{};
  cfg.initial_agents_ = 4;
  return std::make_unique<Simulation>(std::move(world), std::move(agents), seed,
                                      random_command_log(seed, ticks, w, h), cfg);
}

TEST(IntegrationInvariants, HoldAfterEveryTickUnderRandomAndInvalidCommands) {
  constexpr std::uint32_t kTicks = 400;
  for (std::uint64_t seed = 1; seed <= 12; ++seed) {
    auto sim = make_fuzz_sim(seed, kTicks);
    SCOPED_TRACE("seed " + std::to_string(seed));
    ASSERT_NO_FATAL_FAILURE(run_ticks(*sim, kTicks));
    EXPECT_GT(sim->receipts().size(), 0u);
    // Усі відхилення мають причину, а лічильники узгоджені з квитанціями.
    std::uint64_t rejected = 0;
    for (const auto &r : sim->receipts()) {
      if (!r.accepted_) {
        ++rejected;
        EXPECT_NE(r.reason_, CommandRejectReason::None);
      }
    }
    EXPECT_GE(rejected, 1u) << "the fuzz log must contain invalid commands";
  }
}

TEST(IntegrationInvariants, FuzzRunIsDeterministic) {
  for (std::uint64_t seed = 1; seed <= 4; ++seed) {
    auto a = make_fuzz_sim(seed, 300);
    auto b = make_fuzz_sim(seed, 300);
    ASSERT_NO_FATAL_FAILURE(run_ticks(*a, 300));
    ASSERT_NO_FATAL_FAILURE(run_ticks(*b, 300));
    EXPECT_EQ(a->state_hash(), b->state_hash()) << "seed " << seed;
    EXPECT_EQ(a->stats(), b->stats()) << "seed " << seed;
  }
}

// ---------------------------------------------------------------------------
// Детермінізм: той самий seed і журнал дають той самий стан через 1000 тактів
// ---------------------------------------------------------------------------

TEST(IntegrationDeterminism, SameSeedAndLogGiveSameStateAfter1000Ticks) {
  const auto map = data_path("maps/valid_colony.txt");
  const auto cmds = data_path("commands/valid_basic.txt");
  auto a = make_sim(map, cmds, 12345);
  auto b = make_sim(map, cmds, 12345);
  ASSERT_NO_FATAL_FAILURE(run_ticks(*a, 1000));
  ASSERT_NO_FATAL_FAILURE(run_ticks(*b, 1000));
  EXPECT_EQ(a->state_hash(), b->state_hash());
  EXPECT_EQ(a->stats(), b->stats());
  EXPECT_EQ(a->agents().size(), b->agents().size());
  // Відростання справді працює в цьому прогоні (інакше тест не охоплює його).
  EXPECT_GT(a->stats().food_collected, 0u);
}

TEST(IntegrationDeterminism, SeedAndCommandsAreBothPartOfTheRun) {
  const auto map = data_path("maps/valid_colony.txt");
  // Seed впливає на вибір їжа/деревина лише при проміжному балансі (50), тому
  // базовий прогін іде без команд. Команда зміни балансу змінює підсумковий
  // стан; valid_basic.txt для цього не годиться: його директиви відхиляються,
  // а баланс повертається до 50.
  auto base = make_sim(map, {}, 1);
  auto other_seed = make_sim(map, {}, 2);
  auto with_commands = make_sim(map, scenario("zh_food_cmds.txt"), 1);
  ASSERT_NO_FATAL_FAILURE(run_ticks(*base, 300));
  ASSERT_NO_FATAL_FAILURE(run_ticks(*other_seed, 300));
  ASSERT_NO_FATAL_FAILURE(run_ticks(*with_commands, 300));
  EXPECT_NE(base->state_hash(), other_seed->state_hash());
  EXPECT_NE(base->state_hash(), with_commands->state_hash());
}

// ---------------------------------------------------------------------------
// Баланс: від гравця залежить виживання (розділ 1.10 плану)
// ---------------------------------------------------------------------------

// Успіх за розділом 1.6: симуляція пережила max_ticks із ≥ 1 живим колоністом.
[[nodiscard]] bool colony_survives(const fs::path &commands, std::uint64_t seed,
                                   std::uint32_t ticks) {
  SimulationConfig cfg{};
  // Базовий сценарій: колонія за замовчуванням віддає всі сили деревині
  // (початковий баланс 0), тож їжу вона збирає лише за вказівкою гравця.
  cfg.initial_food_weight = 0;
  auto sim = make_sim(scenario("balance_far_berries_map.txt"), commands, seed, cfg);
  sim->run(ticks);
  return sim->tick() == ticks && !sim->agents().empty();
}

TEST(IntegrationBalance, ColonyWithoutDirectivesRarelySurvivesAndWithSmartPlayerDoes) {
  constexpr std::uint64_t kSeeds = 20;
  constexpr std::uint32_t kTicks = 600;
  std::uint64_t without_player = 0;
  std::uint64_t with_player = 0;
  for (std::uint64_t seed = 1; seed <= kSeeds; ++seed) {
    without_player += colony_survives({}, seed, kTicks) ? 1 : 0;
    with_player +=
        colony_survives(scenario("balance_smart_cmds.txt"), seed, kTicks) ? 1 : 0;
  }
  RecordProperty("survived_without_player", static_cast<int>(without_player));
  RecordProperty("survived_with_smart_player", static_cast<int>(with_player));
  EXPECT_LE(without_player, kSeeds * 30 / 100)
      << "without directives: " << without_player << " of " << kSeeds;
  EXPECT_GE(with_player, kSeeds * 80 / 100)
      << "with the smart player: " << with_player << " of " << kSeeds;
}

} // namespace
