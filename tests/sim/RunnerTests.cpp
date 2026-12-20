#include <colony/sim/Runner.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <limits>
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
  runner.enqueue_command(SetBalance{85u});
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
  runner.enqueue_command(SetBalance{77u});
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
} // namespace
} // namespace colony::sim