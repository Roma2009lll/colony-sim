#pragma once

#include <colony/sim/Command.hpp>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

namespace colony::concurrency {

struct QueuedCommand {
  std::uint64_t id{0};
  sim::Command command{};
};

class CommandQueue {
public:
  CommandQueue() = default;

  CommandQueue(const CommandQueue &) = delete;
  CommandQueue &operator=(const CommandQueue &) = delete;

  [[nodiscard]] std::uint64_t enqueue(sim::Command command) {
    std::scoped_lock lock(mutex_);
    queue_.emplace_back(next_id_, std::move(command));
    return next_id_++;
  }

  [[nodiscard]] std::vector<QueuedCommand> drain() {
    std::scoped_lock lock(mutex_);
    std::vector<QueuedCommand> out;
    out.swap(queue_);
    return out;
  }

  void clear() {
    std::scoped_lock lock(mutex_);
    queue_.clear();
  }

  [[nodiscard]] bool empty() const {
    std::scoped_lock lock(mutex_);
    return queue_.empty();
  }

  [[nodiscard]] std::size_t size() const {
    std::scoped_lock lock(mutex_);
    return queue_.size();
  }

private:
  mutable std::mutex mutex_{};
  std::vector<QueuedCommand> queue_{};
  std::uint64_t next_id_{1};
};

} // namespace colony::concurrency