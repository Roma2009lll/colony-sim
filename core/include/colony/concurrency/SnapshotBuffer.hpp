#pragma once

#include <colony/sim/Snapshot.hpp>
#include <memory>
#include <mutex>
#include <utility>

namespace colony::concurrency { 

class SnapshotBuffer {
public:
  SnapshotBuffer() : current_(std::make_shared<const sim::Snapshot>()) {}

  void publish(std::shared_ptr<const sim::Snapshot> snapshot) {
    if (!snapshot) {
      return;
    }
    std::scoped_lock lock(mutex_);
    current_ = std::move(snapshot);
  }

  [[nodiscard]] std::shared_ptr<const sim::Snapshot> latest() const {
    std::scoped_lock lock(mutex_);
    return current_;
  }

private:
  mutable std::mutex mutex_{};
  std::shared_ptr<const sim::Snapshot> current_{};
};

} // namespace colony::concurrency