#include <colony/sim/Runner.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <stdexcept>
#include <thread>
#include <variant>
#include <vector>

namespace colony::sim {
namespace {

using Clock = std::chrono::steady_clock;

template <typename Predicate>
bool wait_until(Predicate &&pred,
                std::chrono::milliseconds timeout = std::chrono::milliseconds{
                    2000}) {
  const auto deadline = Clock::now() + timeout;
  while (Clock::now() < deadline) {
    if (pred()) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds{2});
  }
  return pred();
}

world::World make_valid_world() {
  world::World world(5, 5, {2, 2});
  world[{0, 0}].terrain = world::TerrainType::Storage;
  world[{4, 4}].resource = world::ResourceType::Food;
  world[{4, 4}].resource_amount = 5;
  return world;
}

std::vector<agents::Agent> make_initial_agents() {
  return {agents::Agent{1u, {2, 2}}};
}

SimulationConfig make_test_config(std::uint32_t food_weight = 50u) {
  SimulationConfig cfg{};
  cfg.initial_food_weight = food_weight;
  cfg.hunger_rate = 0.0f;
  return cfg;
}

bool log_has_balance(const CommandLog &log, std::uint64_t max_tick,
                     std::uint32_t expected_weight) {
  for (std::uint64_t t = 0; t <= max_tick; ++t) {
    for (const auto &entry : log.commands_for_tick(t)) {
      if (const auto *cmd = std::get_if<SetBalance>(&entry.command_)) {
        if (cmd->food_weight_ == expected_weight) {
          return true;
        }
      }
    }
  }
  return false;
}

TEST(RunnerTest, ConstructorRejectsInvalidTicksPerSecond) {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  for (const double bad_tps : {0.0, -1.0, nan, inf, -inf}) {
    EXPECT_THROW(Runner(make_valid_world(), make_initial_agents(), 42u,
                        make_test_config(), bad_tps),
                 std::invalid_argument);
  }
}

TEST(RunnerTest, StartsIdleWithInitialSnapshot) {
  Runner runner(make_valid_world(), make_initial_agents(), 42u,
                make_test_config(60u), 15.0);
  EXPECT_EQ(runner.state(), RunnerState::Idle);
  EXPECT_EQ(runner.run_id(), 1u);
  EXPECT_DOUBLE_EQ(runner.ticks_per_second(), 15.0);
  EXPECT_TRUE(runner.error_message().empty());
  const auto snap = runner.latest_snapshot();
  ASSERT_NE(snap, nullptr);
  EXPECT_EQ(snap->run_id, 1u);
  EXPECT_EQ(snap->tick, 0u);
  EXPECT_EQ(snap->food_weight, 60u);
  EXPECT_EQ(snap->agents.size(), 1u);
  EXPECT_EQ(snap->resource_tiles.size(), 1u);
}

TEST(RunnerTest, SetTicksPerSecondValidatesAndWakesSlowWorker) {
  Runner runner(make_valid_world(), make_initial_agents(), 42u,
                make_test_config(), 0.05); // 1 такт на 20 секунд
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  for (const double bad_tps : {0.0, -5.0, nan, inf, -inf}) {
    EXPECT_THROW(runner.set_ticks_per_second(bad_tps), std::invalid_argument);
  }
  EXPECT_DOUBLE_EQ(runner.ticks_per_second(), 0.05);
  runner.start();
  ASSERT_TRUE(wait_until([&] { return runner.latest_snapshot()->tick >= 1u; }));
  const auto before = Clock::now();
  runner.set_ticks_per_second(100.0);
  EXPECT_DOUBLE_EQ(runner.ticks_per_second(), 100.0);
  ASSERT_TRUE(wait_until([&] { return runner.latest_snapshot()->tick >= 5u; },
                         std::chrono::milliseconds{1000}));
  const auto elapsed = Clock::now() - before;
  EXPECT_LT(elapsed, std::chrono::seconds{1});
  runner.stop();
}

TEST(RunnerTest, StartPauseResumeStopLifecycle) {
  Runner runner(make_valid_world(), make_initial_agents(), 42u,
                make_test_config(), 100.0);
  runner.start();
  EXPECT_EQ(runner.state(), RunnerState::Running);
  ASSERT_TRUE(wait_until([&] { return runner.latest_snapshot()->tick >= 3u; }));
  runner.pause();
  EXPECT_EQ(runner.state(), RunnerState::Paused);
  std::this_thread::sleep_for(std::chrono::milliseconds{25});
  const std::uint64_t paused_tick = runner.latest_snapshot()->tick;
  std::this_thread::sleep_for(std::chrono::milliseconds{80});
  EXPECT_EQ(runner.latest_snapshot()->tick, paused_tick);
  runner.resume();
  EXPECT_EQ(runner.state(), RunnerState::Running);
  ASSERT_TRUE(
      wait_until([&] { return runner.latest_snapshot()->tick > paused_tick; }));
  runner.stop();
  EXPECT_EQ(runner.state(), RunnerState::Stopped);
  runner.stop();
  runner.start();
  EXPECT_EQ(runner.state(), RunnerState::Stopped);
}

TEST(RunnerTest, ResetInIdleIncrementsRunIdAndClearsQueuedCommands) {
  Runner runner(make_valid_world(), make_initial_agents(), 42u,
                make_test_config(50u), 100.0);
  EXPECT_EQ(runner.enqueue_command(SetBalance{90u}), 1u);
  runner.reset();
  EXPECT_EQ(runner.state(), RunnerState::Idle);
  EXPECT_EQ(runner.run_id(), 2u);
  const auto after_reset = runner.latest_snapshot();
  EXPECT_EQ(after_reset->run_id, 2u);
  EXPECT_EQ(after_reset->tick, 0u);
  EXPECT_EQ(after_reset->food_weight, 50u);
  runner.start();
  ASSERT_TRUE(wait_until([&] { return runner.latest_snapshot()->tick >= 3u; }));
  EXPECT_EQ(runner.latest_snapshot()->food_weight, 50u);
  EXPECT_FALSE(log_has_balance(runner.recorded_log(),
                               runner.latest_snapshot()->tick, 90u));
  runner.stop();
}

TEST(RunnerTest, ResetInPausedStateRestoresTickZeroAndClearsLog) {
  Runner runner(make_valid_world(), make_initial_agents(), 42u,
                make_test_config(50u), 100.0);
  runner.start();
  ASSERT_TRUE(wait_until([&] { return runner.latest_snapshot()->tick >= 2u; }));
  EXPECT_EQ(runner.enqueue_command(SetBalance{80u}), 1u);
  ASSERT_TRUE(
      wait_until([&] { return runner.latest_snapshot()->food_weight == 80u; }));
  const auto snap_before = runner.latest_snapshot();
  EXPECT_TRUE(log_has_balance(runner.recorded_log(), snap_before->tick, 80u));
  runner.pause();
  std::this_thread::sleep_for(std::chrono::milliseconds{20});
  runner.reset();
  ASSERT_TRUE(
      wait_until([&] { return runner.latest_snapshot()->run_id == 2u; }));
  EXPECT_EQ(runner.run_id(), 2u);
  EXPECT_EQ(runner.state(), RunnerState::Paused);
  EXPECT_EQ(runner.latest_snapshot()->tick, 0u);
  EXPECT_EQ(runner.latest_snapshot()->food_weight, 50u);
  EXPECT_FALSE(log_has_balance(runner.recorded_log(), snap_before->tick, 80u));
  runner.stop();
}

TEST(RunnerTest, ResetInRunningAndStoppedModes) {
  Runner runner(make_valid_world(), make_initial_agents(), 42u,
                make_test_config(50u), 100.0);
  runner.start();
  (void)runner.enqueue_command(SetBalance{85u});
  ASSERT_TRUE(
      wait_until([&] { return runner.latest_snapshot()->food_weight == 85u; }));
  const std::uint64_t tick_before_running_reset =
      runner.latest_snapshot()->tick;
  runner.reset();
  ASSERT_TRUE(
      wait_until([&] { return runner.latest_snapshot()->run_id == 2u; }));
  EXPECT_EQ(runner.state(), RunnerState::Running);
  EXPECT_EQ(runner.latest_snapshot()->food_weight, 50u);
  EXPECT_FALSE(
      log_has_balance(runner.recorded_log(), tick_before_running_reset, 85u));
  (void)runner.enqueue_command(SetBalance{77u});
  ASSERT_TRUE(
      wait_until([&] { return runner.latest_snapshot()->food_weight == 77u; }));
  const std::uint64_t tick_before_stopped_reset =
      runner.latest_snapshot()->tick;
  runner.stop();
  runner.reset();
  EXPECT_EQ(runner.state(), RunnerState::Stopped);
  EXPECT_EQ(runner.run_id(), 3u);
  EXPECT_EQ(runner.latest_snapshot()->run_id, 3u);
  EXPECT_EQ(runner.latest_snapshot()->tick, 0u);
  EXPECT_EQ(runner.latest_snapshot()->food_weight, 50u);
  EXPECT_FALSE(
      log_has_balance(runner.recorded_log(), tick_before_stopped_reset, 77u));
}

TEST(RunnerTest, StopAndDestructorReturnQuicklyWithSlowTps) {
  {
    Runner runner(make_valid_world(), make_initial_agents(), 42u,
                  make_test_config(), 0.05);
    runner.start();
    ASSERT_TRUE(
        wait_until([&] { return runner.latest_snapshot()->tick >= 1u; }));

    const auto before = Clock::now();
    runner.stop();
    EXPECT_LT(Clock::now() - before, std::chrono::seconds{1});
  }
  const auto before_dtor = Clock::now();
  {
    Runner runner(make_valid_world(), make_initial_agents(), 42u,
                  make_test_config(), 0.05);
    runner.start();
    ASSERT_TRUE(
        wait_until([&] { return runner.latest_snapshot()->tick >= 1u; }));
  }
  EXPECT_LT(Clock::now() - before_dtor, std::chrono::seconds{1});
}

TEST(RunnerTest, ResetRecoversFromErrorToPaused) {
  auto world = make_valid_world();
  auto agents = make_initial_agents();
  std::atomic<bool> should_throw{true};
  Runner::TickHook hook = [&should_throw](std::uint64_t) {
    if (should_throw.exchange(false)) {
      throw std::runtime_error("injected tick failure");
    }
  };
  Runner runner(world, agents, 42, SimulationConfig{}, 200.0, hook);
  runner.start();
  ASSERT_TRUE(wait_until([&] { return runner.state() == RunnerState::Error; }));
  EXPECT_EQ(runner.error_message(), "injected tick failure");
  runner.pause();
  runner.resume();
  EXPECT_EQ(runner.state(), RunnerState::Error);
  const std::uint64_t old_run_id = runner.run_id();
  runner.reset();
  ASSERT_TRUE(
      wait_until([&] { return runner.state() == RunnerState::Paused; }));
  EXPECT_TRUE(runner.error_message().empty());
  EXPECT_EQ(runner.run_id(), old_run_id + 1);
  EXPECT_EQ(runner.latest_snapshot()->run_id, old_run_id + 1);
  EXPECT_EQ(runner.latest_snapshot()->tick, 0u);
  runner.resume();
  ASSERT_TRUE(wait_until([&] { return runner.latest_snapshot()->tick >= 2u; }));
  EXPECT_EQ(runner.state(), RunnerState::Running);
  runner.stop();
}

TEST(RunnerTest, RecentReceiptsReportAcceptedAndRejectedCommands) {
  Runner runner(make_valid_world(), make_initial_agents(), 42u,
                make_test_config(), 200.0);
  runner.start();
  const std::uint64_t ok_id = runner.enqueue_command(MarkDirective{{4, 4}});
  const std::uint64_t oob_id = runner.enqueue_command(MarkDirective{{99, 99}});
  const std::uint64_t no_res_id = runner.enqueue_command(MarkDirective{{1, 1}});
  const std::uint64_t bad_balance_id =
      runner.enqueue_command(SetBalance{150u});
  const std::uint64_t no_task_id =
      runner.enqueue_command(CancelTask{tasks::TaskId{9999u}});
  ASSERT_TRUE(wait_until(
      [&] { return runner.latest_snapshot()->recent_receipts.size() >= 5u; }));
  runner.stop();
  const auto snap = runner.latest_snapshot();
  ASSERT_EQ(snap->recent_receipts.size(), 5u);
  const auto find = [&](std::uint64_t id) {
    for (const auto &r : snap->recent_receipts) {
      if (r.command_id == id) {
        return r;
      }
    }
    ADD_FAILURE() << "receipt for command id " << id << " not found";
    return CommandReceiptSnapShot{};
  };
  EXPECT_TRUE(find(ok_id).accepted);
  EXPECT_EQ(find(ok_id).reason, "None");
  EXPECT_FALSE(find(oob_id).accepted);
  EXPECT_EQ(find(oob_id).reason, "OutOfBounds");
  EXPECT_FALSE(find(no_res_id).accepted);
  EXPECT_EQ(find(no_res_id).reason, "NoResource");
  EXPECT_FALSE(find(bad_balance_id).accepted);
  EXPECT_EQ(find(bad_balance_id).reason, "InvalidBalance");
  EXPECT_FALSE(find(no_task_id).accepted);
  EXPECT_EQ(find(no_task_id).reason, "TaskNotFound");
  for (const auto &r : snap->recent_receipts) {
    EXPECT_LT(r.applied_tick, snap->tick);
  }
}

TEST(RunnerTest, RecentReceiptsAreBoundedAndClearedOnReset) {
  Runner runner(make_valid_world(), make_initial_agents(), 42u,
                make_test_config(), 200.0);
  runner.start();
  std::uint64_t last_id = 0;
  for (std::uint32_t i = 0; i < 80u; ++i) {
    last_id = runner.enqueue_command(SetBalance{i % 100u});
  }
  ASSERT_TRUE(wait_until([&] {
    const auto s = runner.latest_snapshot();
    return !s->recent_receipts.empty() &&
           s->recent_receipts.back().command_id == last_id;
  }));
  const auto snap = runner.latest_snapshot();
  EXPECT_EQ(snap->recent_receipts.size(), 64u);
  EXPECT_EQ(snap->recent_receipts.front().command_id, last_id - 63u);
  runner.reset();
  ASSERT_TRUE(
      wait_until([&] { return runner.latest_snapshot()->run_id == 2u; }));
  EXPECT_TRUE(runner.latest_snapshot()->recent_receipts.empty());
  runner.stop();
}

TEST(RunnerTest, RecordedJournalReplaysToSameStateHash) {
  const auto world = make_valid_world();
  const auto agents = make_initial_agents();
  SimulationConfig cfg{};
  Runner runner(world, agents, 42u, cfg, 2000.0);
  runner.start();
  ASSERT_TRUE(wait_until([&] { return runner.latest_snapshot()->tick >= 5u; }));
  (void)runner.enqueue_command(MarkDirective{{4, 4}});
  (void)runner.enqueue_command(SetBalance{90u});
  ASSERT_TRUE(
      wait_until([&] { return runner.latest_snapshot()->tick >= 40u; }));
  (void)runner.enqueue_command(MarkDirective{{99, 99}});
  (void)runner.enqueue_command(SetBalance{10u});
  ASSERT_TRUE(
      wait_until([&] { return runner.latest_snapshot()->tick >= 120u; }));
  runner.stop();
  const auto snap = runner.latest_snapshot();
  Simulation replay(world, agents, 42u, runner.recorded_log(), cfg);
  while (replay.tick() < snap->tick) {
    replay.step();
  }
  EXPECT_EQ(replay.tick(), snap->tick);
  EXPECT_EQ(replay.state_hash(), snap->stats.state_hash);
}

TEST(RunnerTest, RepeatedStartStopDoesNotHang) {
  for (int i = 0; i < 200; ++i) {
    Runner runner(make_valid_world(), make_initial_agents(), 42u,
                  make_test_config(), 1000.0);
    runner.start();
    if (i % 3 == 0) {
      runner.pause();
    }
    runner.stop();
    EXPECT_EQ(runner.state(), RunnerState::Stopped);
  }
}

TEST(RunnerTest, ResetDropsCommandsQueuedWhilePaused) {
  Runner runner(make_valid_world(), make_initial_agents(), 42u,
                make_test_config(50u), 1000.0);
  runner.start();
  ASSERT_TRUE(wait_until([&] { return runner.latest_snapshot()->tick >= 3u; }));
  runner.pause();
  std::this_thread::sleep_for(std::chrono::milliseconds{20});
  (void)runner.enqueue_command(SetBalance{90u});
  runner.reset();
  ASSERT_TRUE(
      wait_until([&] { return runner.latest_snapshot()->run_id == 2u; }));
  runner.resume();
  ASSERT_TRUE(wait_until([&] { return runner.latest_snapshot()->tick >= 5u; }));
  EXPECT_EQ(runner.latest_snapshot()->food_weight, 50u);
  EXPECT_TRUE(runner.latest_snapshot()->recent_receipts.empty());
  runner.stop();
}

TEST(RunnerTest, ResetUnderCommandLoadLeavesNoOldCommandsInNewRun) {
  Runner runner(make_valid_world(), make_initial_agents(), 42u,
                make_test_config(50u), 5000.0);
  runner.start();
  std::atomic<bool> stop_producers{false};
  std::vector<std::jthread> producers;
  for (int i = 0; i < 3; ++i) {
    producers.emplace_back([&] {
      while (!stop_producers.load(std::memory_order_acquire)) {
        (void)runner.enqueue_command(SetBalance{77u});
        std::this_thread::sleep_for(std::chrono::microseconds{100});
      }
    });
  }
  std::jthread reader([&] {
    while (!stop_producers.load(std::memory_order_acquire)) {
      const auto s = runner.latest_snapshot();
      (void)s->agents.size();
      (void)runner.recorded_log();
      (void)runner.state();
    }
  });
  for (int i = 0; i < 30; ++i) {
    runner.reset();
    std::this_thread::sleep_for(std::chrono::milliseconds{3});
  }
  stop_producers.store(true, std::memory_order_release);
  for (auto &p : producers) {
    p.join();
  }
  reader.join();
  runner.pause();
  const std::uint64_t id_before = runner.run_id();
  runner.reset();
  ASSERT_TRUE(wait_until([&] {
    return runner.latest_snapshot()->run_id > id_before &&
           runner.latest_snapshot()->tick == 0u;
  }));
  runner.resume();
  ASSERT_TRUE(wait_until([&] { return runner.latest_snapshot()->tick >= 3u; }));
  EXPECT_EQ(runner.latest_snapshot()->food_weight, 50u);
  EXPECT_FALSE(log_has_balance(runner.recorded_log(), 10u, 77u));
  runner.stop();
}

TEST(RunnerTest, ConcurrentStopAndResetAreSafe) {
  for (int i = 0; i < 50; ++i) {
    Runner runner(make_valid_world(), make_initial_agents(), 42u,
                  make_test_config(), 100000.0);
    runner.start();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
    std::jthread resetter([&] { runner.reset(); });
    runner.stop();
    resetter.join();
    EXPECT_EQ(runner.state(), RunnerState::Stopped);
  }
}

TEST(RunnerTest, StopAfterErrorEndsStoppedAndResetStillWorks) {
  Runner::TickHook hook = [](std::uint64_t) {
    throw std::runtime_error("always fails");
  };
  Runner runner(make_valid_world(), make_initial_agents(), 42u,
                make_test_config(), 200.0, hook);
  runner.start();
  ASSERT_TRUE(wait_until([&] { return runner.state() == RunnerState::Error; }));
  runner.stop();
  EXPECT_EQ(runner.state(), RunnerState::Stopped);
  EXPECT_EQ(runner.error_message(), "always fails");
  const std::uint64_t before = runner.run_id();
  runner.reset();
  EXPECT_EQ(runner.run_id(), before + 1u);
  EXPECT_EQ(runner.state(), RunnerState::Stopped);
  EXPECT_TRUE(runner.error_message().empty());
}

TEST(RunnerTest, StaticMapDescribesTerrainAndSurvivesReset) {
  Runner runner(make_valid_world(), make_initial_agents(), 42u,
                make_test_config(), 100.0);
  const auto map = runner.static_map();
  ASSERT_NE(map, nullptr);
  EXPECT_EQ(map->width, 5u);
  EXPECT_EQ(map->height, 5u);
  EXPECT_EQ(map->seed, 42u);
  EXPECT_EQ(map->terrain.size(), 25u);
  ASSERT_EQ(map->storage_cells.size(), 1u);
  EXPECT_EQ(map->storage_cells[0], (util::Cell{0, 0}));
  runner.reset();
  const auto after = runner.static_map();
  ASSERT_NE(after, nullptr);
  EXPECT_EQ(after->terrain, map->terrain);
  EXPECT_EQ(after->storage_cells, map->storage_cells);
}

} // namespace
} // namespace colony::sim