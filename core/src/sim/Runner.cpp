#include <colony/sim/Runner.hpp>

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath> 
#include <stdexcept>
#include <utility>

namespace colony::sim {

Runner::Runner(world::World initial_world,
               std::vector<agents::Agent> initial_agents, std::uint64_t seed,
               SimulationConfig config, double ticks_per_second,
               TickHook tick_hook)
    : initial_world_(std::move(initial_world)),
      initial_agents_(std::move(initial_agents)), initial_seed_(seed),
      initial_config_(config), ticks_per_second_(ticks_per_second),
      tick_hook_(std::move(tick_hook)) {
  if (!std::isfinite(ticks_per_second_) || ticks_per_second_ <= 0.0) {
    throw std::invalid_argument("ticks_per_second must be positive and finite");
  }
  sim_ = std::make_unique<Simulation>(initial_world_, initial_agents_,
                                      initial_seed_, CommandLog{},
                                      initial_config_);
  static_map_ = std::make_shared<const StaticMap>(sim_->make_static_map());
  publish_snapshot();
}

Runner::~Runner() { stop(); }

void Runner::start() {
  std::scoped_lock lifecycle(lifecycle_mutex_);
  {
    std::scoped_lock lock(mutex_);
    if (state_ != RunnerState::Idle) {
      return;
    }
    state_ = RunnerState::Running;
  }
  try {
    worker_ = std::jthread([this](std::stop_token st) { run_loop(st); });
  } catch (...) {
    std::scoped_lock lock(mutex_);
    state_ = RunnerState::Idle;
    throw;
  }
}

void Runner::stop() {
  std::scoped_lock lifecycle(lifecycle_mutex_);
  {
    std::scoped_lock lock(mutex_);
    state_ = RunnerState::Stopped;
  }
  if (worker_.joinable()) {
    worker_.request_stop();
    cv_.notify_one();
    worker_.join();
  }
}

void Runner::pause() {
  bool changed = false;
  {
    std::scoped_lock lock(mutex_);
    if (state_ == RunnerState::Running) {
      state_ = RunnerState::Paused;
      changed = true;
    }
  }
  if (changed) {
    cv_.notify_one();
  }
}

void Runner::resume() {
  bool changed = false;
  {
    std::scoped_lock lock(mutex_);
    if (state_ == RunnerState::Paused) {
      state_ = RunnerState::Running;
      changed = true;
    }
  }
  if (changed) {
    cv_.notify_one();
  }
}

void Runner::set_ticks_per_second(double ticks_per_second) {
  if (!std::isfinite(ticks_per_second) || ticks_per_second <= 0.0) {
    throw std::invalid_argument("ticks_per_second must be positive and finite");
  }
  {
    std::scoped_lock lock(mutex_);
    ticks_per_second_ = ticks_per_second;
  }
  cv_.notify_one();
}

void Runner::reset() {
  std::scoped_lock lifecycle(lifecycle_mutex_);
  bool notify_worker = false;
  bool run_inline = false;
  {
    std::scoped_lock lock(mutex_);
    if (state_ == RunnerState::Running || state_ == RunnerState::Paused ||
        state_ == RunnerState::Error) {
      reset_requested_ = true;
      notify_worker = true;
    } else if (state_ == RunnerState::Idle || state_ == RunnerState::Stopped) {
      run_inline = true;
    }
  }

  if (run_inline) {
    perform_reset(false);
  } else if (notify_worker) {
    cv_.notify_one();
  }
}

void Runner::perform_reset(bool transition_to_paused) {
  auto next_sim = std::make_unique<Simulation>(initial_world_, initial_agents_,
                                               initial_seed_, CommandLog{},
                                               initial_config_);
  auto next_map =
      std::make_shared<const StaticMap>(next_sim->make_static_map());
  auto next_snap = std::make_shared<sim::Snapshot>(next_sim->make_snapshot());

  sim_ = std::move(next_sim);
  command_queue_.clear();
  {
    std::scoped_lock lock(mutex_);
    ++run_id_;
    static_map_ = std::move(next_map);
    recorded_log_ = CommandLog{};
    recent_receipts_.clear();
    error_message_.clear();
    if (transition_to_paused) {
      state_ = RunnerState::Paused;
    }
    next_snap->run_id = run_id_;
    next_snap->recent_receipts.clear();
    snapshot_buffer_.publish(std::move(next_snap));
  }
}

std::uint64_t Runner::enqueue_command(Command command) {
  return command_queue_.enqueue(std::move(command));
}

std::shared_ptr<const StaticMap> Runner::static_map() const {
  std::scoped_lock lock(mutex_);
  return static_map_;
}

std::shared_ptr<const Snapshot> Runner::latest_snapshot() const {
  return snapshot_buffer_.latest();
}

CommandLog Runner::recorded_log() const {
  std::scoped_lock lock(mutex_);
  return recorded_log_;
}

RunnerState Runner::state() const {
  std::scoped_lock lock(mutex_);
  return state_;
}

double Runner::ticks_per_second() const {
  std::scoped_lock lock(mutex_);
  return ticks_per_second_;
}

std::string Runner::error_message() const {
  std::scoped_lock lock(mutex_);
  return error_message_;
}

std::uint64_t Runner::run_id() const {
  std::scoped_lock lock(mutex_);
  return run_id_;
}

void Runner::run_loop(std::stop_token stop_token) {
  using Clock = std::chrono::steady_clock;
  auto calc_period = [](double tps) -> Clock::duration {
    if (!std::isfinite(tps) || tps <= 0.0) {
      return std::chrono::seconds{1};
    }
    return std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(1.0 / tps));
  };
  auto next_tick = Clock::now();
  while (!stop_token.stop_requested()) {
    try {
      bool do_reset = false;
      bool transition_to_paused = false;
      bool do_tick = false;
      {
        std::unique_lock lock(mutex_);
        if (reset_requested_) {
          reset_requested_ = false;
          transition_to_paused = (state_ == RunnerState::Error);
          do_reset = true;
          next_tick = Clock::now();
        } else if (state_ == RunnerState::Paused) {
          cv_.wait(lock, stop_token, [this] {
            return reset_requested_ || state_ != RunnerState::Paused;
          });
          if (stop_token.stop_requested()) {
            break;
          }
          next_tick = Clock::now();
          continue;
        } else if (state_ == RunnerState::Error) {
          cv_.wait(lock, stop_token, [this] {
            return reset_requested_ || state_ != RunnerState::Error;
          });
          if (stop_token.stop_requested()) {
            break;
          }
          next_tick = Clock::now();
          continue;
        } else if (state_ != RunnerState::Running) {
          break;
        } else {
          const double local_tps = ticks_per_second_;
          const auto now = Clock::now();
          if (now < next_tick) {
            cv_.wait_until(lock, stop_token, next_tick, [this, local_tps] {
              return reset_requested_ || state_ != RunnerState::Running ||
                     ticks_per_second_ != local_tps;
            });
            if (stop_token.stop_requested()) {
              break;
            }
            if (ticks_per_second_ != local_tps) {
              next_tick = Clock::now() + calc_period(ticks_per_second_);
              continue;
            }
            if (reset_requested_ || state_ != RunnerState::Running ||
                Clock::now() < next_tick) {
              continue;
            }
          }
          do_tick = true;
          next_tick = Clock::now() + calc_period(local_tps);
        }
      }
      if (do_reset) {
        perform_reset(transition_to_paused);
      } else if (do_tick) {
        execute_tick();
      }
    } catch (const std::exception &e) {
      std::scoped_lock lock(mutex_);
      reset_requested_ = false;
      if (state_ != RunnerState::Stopped) {
        state_ = RunnerState::Error;
        error_message_ = e.what();
      }
      cv_.notify_all();
    } catch (...) {
      std::scoped_lock lock(mutex_);
      reset_requested_ = false;
      if (state_ != RunnerState::Stopped) {
        state_ = RunnerState::Error;
        error_message_ = "Unknown error in simulation runner";
      }
      cv_.notify_all();
    }
  }
}

void Runner::execute_tick() {
  if (tick_hook_) {
    tick_hook_(sim_->tick());
  }
  auto queued = command_queue_.drain();
  if (!queued.empty()) {
    const std::uint64_t target_tick = sim_->tick();
    {
      std::scoped_lock lock(mutex_);
      for (const auto &item : queued) {
        recorded_log_.add(target_tick, item.command);
      }
    }
    for (auto &item : queued) {
      sim_->add_command(target_tick, std::move(item.command));
    }
  }
  const std::size_t receipts_before = sim_->receipts().size();
  sim_->step();
  const auto all_receipts = sim_->receipts();
  if (!queued.empty() && all_receipts.size() > receipts_before) {
    const std::size_t new_count = all_receipts.size() - receipts_before;
    assert(new_count == queued.size());
    const std::size_t matched = std::min(queued.size(), new_count);
    for (std::size_t i = 0; i < matched; ++i) {
      const auto &r = all_receipts[receipts_before + i];
      CommandReceiptSnapShot entry{};
      entry.command_id = queued[i].id;
      entry.applied_tick = r.tick_;
      entry.accepted = r.accepted_;
      entry.reason = r.reason_str();
      recent_receipts_.push_back(std::move(entry));
    }
    if (recent_receipts_.size() > k_max_recent_receipts) {
      const auto excess = static_cast<std::ptrdiff_t>(recent_receipts_.size() -
                                                      k_max_recent_receipts);
      recent_receipts_.erase(recent_receipts_.begin(),
                             recent_receipts_.begin() + excess);
    }
  }
  publish_snapshot();
}

void Runner::publish_snapshot() {
  auto snap = std::make_shared<sim::Snapshot>(sim_->make_snapshot());
  {
    std::scoped_lock lock(mutex_);
    snap->run_id = run_id_;
    snap->recent_receipts.assign(recent_receipts_.begin(),
                                 recent_receipts_.end());
  }
  snapshot_buffer_.publish(std::move(snap));
}
} // namespace colony::sim