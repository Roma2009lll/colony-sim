#pragma once

#include <colony/agents/Agent.hpp>
#include <colony/concurrency/CommandQueue.hpp>
#include <colony/concurrency/SnapshotBuffer.hpp>
#include <colony/sim/CommandLog.hpp>
#include <colony/sim/Simulation.hpp>
#include <colony/sim/Snapshot.hpp>
#include <colony/world/World.hpp>

#include <condition_variable>
#include <cstddef> 
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace colony::sim {

enum class RunnerState : std::uint8_t { Idle, Running, Paused, Stopped, Error };

class Runner {
public:
  using TickHook = std::function<void(std::uint64_t tick)>;

private:
  world::World initial_world_;
  std::vector<agents::Agent> initial_agents_;
  std::uint64_t initial_seed_{0};
  SimulationConfig initial_config_{};
  std::unique_ptr<Simulation> sim_;
  std::shared_ptr<const StaticMap> static_map_{};
  CommandLog recorded_log_{};
  std::uint64_t run_id_{1};
  concurrency::CommandQueue command_queue_{};
  concurrency::SnapshotBuffer snapshot_buffer_{};
  std::deque<CommandReceiptSnapShot> recent_receipts_{};
  std::mutex lifecycle_mutex_{};
  mutable std::mutex mutex_{};
  std::condition_variable_any cv_{};
  RunnerState state_{RunnerState::Idle};
  double ticks_per_second_{10.0};
  bool reset_requested_{false};
  std::string error_message_{};
  TickHook tick_hook_{};
  std::jthread worker_{};
  static constexpr std::size_t k_max_recent_receipts = 64;

  void run_loop(std::stop_token stop_token);

  void execute_tick();

  void perform_reset(bool transition_to_paused);

  void publish_snapshot();

public:
  Runner(world::World initial_world, std::vector<agents::Agent> initial_agents,
         std::uint64_t seed, SimulationConfig config = {},
         double ticks_per_second = 10.0, TickHook tick_hook = {});

  ~Runner();

  Runner(const Runner &) = delete;
  Runner &operator=(const Runner &) = delete;
  Runner(Runner &&) = delete;
  Runner &operator=(Runner &&) = delete;

  void start();

  void stop();

  void pause();

  void resume();

  void reset();

  void set_ticks_per_second(double tps);

  [[nodiscard]] std::uint64_t enqueue_command(Command command);

  [[nodiscard]] std::shared_ptr<const StaticMap> static_map() const;

  [[nodiscard]] std::shared_ptr<const Snapshot> latest_snapshot() const;

  [[nodiscard]] CommandLog recorded_log() const;

  [[nodiscard]] RunnerState state() const;
  [[nodiscard]] double ticks_per_second() const;
  [[nodiscard]] std::string error_message() const;
  [[nodiscard]] std::uint64_t run_id() const;
};

} // namespace colony::sim