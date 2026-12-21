#include <colony/concurrency/SnapshotBuffer.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <latch>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace colony::concurrency {
namespace {

TEST(SnapshotBufferTest, StartsWithDefaultNonNullSnapshot) {
  SnapshotBuffer buffer;
  const auto snap = buffer.latest();
  ASSERT_NE(snap, nullptr);
  EXPECT_EQ(snap->run_id, 0u);
  EXPECT_EQ(snap->tick, 0u);
  EXPECT_EQ(snap->food_weight, tasks::PriorityPolicy::k_default_food_weight);
  EXPECT_EQ(snap->stored_food, 0u);
  EXPECT_EQ(snap->stored_wood, 0u);
  EXPECT_TRUE(snap->agents.empty());
  EXPECT_TRUE(snap->resource_tiles.empty());
  EXPECT_TRUE(snap->tasks.empty());
  EXPECT_TRUE(snap->recent_receipts.empty());
  EXPECT_EQ(snap->stats.alive_agents, 0u);
  EXPECT_EQ(snap->stats.state_hash, 0u);
  EXPECT_EQ(snap.get(), buffer.latest().get());
}

TEST(SnapshotBufferTest, PublishReplacesLatestAndPreservesPreviousLifetime) {
  SnapshotBuffer buffer;
  auto first = std::make_shared<sim::Snapshot>();
  first->run_id = 1u;
  first->tick = 10u;
  first->stored_food = 25u;
  first->agents.push_back(sim::AgentSnapshot{
      .id = 1u,
      .position = {},
      .hunger = 12.5f,
      .carrying_resource = world::ResourceType::None,
      .carrying_amount = 0u,
  });
  buffer.publish(first);
  const auto held = buffer.latest();
  ASSERT_NE(held, nullptr);
  EXPECT_EQ(held.get(), first.get());
  auto second = std::make_shared<sim::Snapshot>();
  second->run_id = 2u;
  second->tick = 20u;
  second->stored_food = 50u;
  buffer.publish(second);
  const auto latest = buffer.latest();
  ASSERT_NE(latest, nullptr);
  EXPECT_EQ(latest.get(), second.get());
  EXPECT_EQ(latest->run_id, 2u);
  EXPECT_EQ(latest->tick, 20u);
  EXPECT_EQ(latest->stored_food, 50u);
  EXPECT_TRUE(latest->agents.empty());
  EXPECT_EQ(held.get(), first.get());
  EXPECT_EQ(held->run_id, 1u);
  EXPECT_EQ(held->tick, 10u);
  EXPECT_EQ(held->stored_food, 25u);
  ASSERT_EQ(held->agents.size(), 1u);
  EXPECT_EQ(held->agents[0].id, 1u);
  EXPECT_FLOAT_EQ(held->agents[0].hunger, 12.5f);
}

TEST(SnapshotBufferTest, PublishNullptrIsIgnored) {
  SnapshotBuffer buffer;
  const auto initial = buffer.latest();
  ASSERT_NE(initial, nullptr);
  buffer.publish(nullptr);
  EXPECT_EQ(buffer.latest().get(), initial.get());
  auto snap = std::make_shared<sim::Snapshot>();
  snap->run_id = 3u;
  snap->tick = 7u;
  buffer.publish(snap);
  buffer.publish(nullptr);
  const auto after = buffer.latest();
  ASSERT_NE(after, nullptr);
  EXPECT_EQ(after.get(), snap.get());
  EXPECT_EQ(after->run_id, 3u);
  EXPECT_EQ(after->tick, 7u);
}

TEST(SnapshotBufferTest, ConcurrentPublishAndReadRemainConsistentAndNonNull) {
  constexpr std::uint64_t kFrames = 5000;
  constexpr std::size_t kReaders = 4;
  struct ReaderStats {
    std::size_t reads{0};
    bool saw_null{false};
    bool saw_non_monotonic{false};
    bool saw_inconsistent{false};
  };
  SnapshotBuffer buffer;
  std::vector<ReaderStats> stats(kReaders);
  std::latch start_gate{static_cast<std::ptrdiff_t>(kReaders + 1)};
  std::atomic<bool> writer_done{false};
  std::vector<std::jthread> readers;
  readers.reserve(kReaders);
  for (std::size_t r = 0; r < kReaders; ++r) {
    readers.emplace_back([&, r] {
      auto &s = stats[r];
      std::shared_ptr<const sim::Snapshot> prev;
      std::uint64_t last_tick = 0;
      start_gate.arrive_and_wait();
      while (true) {
        auto snap = buffer.latest();
        ++s.reads;
        if (!snap) {
          s.saw_null = true;
          break;
        }
        if (snap->tick < last_tick) {
          s.saw_non_monotonic = true;
        }
        last_tick = snap->tick;
        if (snap->tick == 0u) {
          if (snap->run_id != 0u || snap->stored_food != 0u ||
              snap->stored_wood != 0u || !snap->agents.empty()) {
            s.saw_inconsistent = true;
          }
        } else {
          const auto t = snap->tick;
          const auto t32 = static_cast<std::uint32_t>(t);
          if (snap->run_id != t || snap->stored_food != t32 * 2u ||
              snap->stored_wood != t32 * 3u || snap->agents.size() != 1u ||
              snap->agents[0].id != t32) {
            s.saw_inconsistent = true;
          }
        }
        prev = std::move(snap);

        if (writer_done.load(std::memory_order_acquire)) {
          break;
        }
      }

      if (prev && prev->tick > 0u) {
        const auto t32 = static_cast<std::uint32_t>(prev->tick);
        if (prev->run_id != prev->tick || prev->stored_food != t32 * 2u ||
            prev->stored_wood != t32 * 3u || prev->agents.size() != 1u ||
            prev->agents[0].id != t32) {
          s.saw_inconsistent = true;
        }
      }
    });
  }
  std::jthread writer([&] {
    start_gate.arrive_and_wait();
    for (std::uint64_t i = 1; i <= kFrames; ++i) {
      auto snap = std::make_shared<sim::Snapshot>();
      const auto i32 = static_cast<std::uint32_t>(i);
      snap->run_id = i;
      snap->tick = i;
      snap->stored_food = i32 * 2u;
      snap->stored_wood = i32 * 3u;
      snap->agents.push_back(sim::AgentSnapshot{
          .id = i32,
          .position = {},
          .hunger = 0.0f,
          .carrying_resource = world::ResourceType::None,
          .carrying_amount = 0u,
      });
      buffer.publish(std::move(snap));
    }
    writer_done.store(true, std::memory_order_release);
  });
  writer.join();
  for (auto &reader : readers) {
    reader.join();
  }
  for (std::size_t r = 0; r < kReaders; ++r) {
    EXPECT_GT(stats[r].reads, 0u);
    EXPECT_FALSE(stats[r].saw_null);
    EXPECT_FALSE(stats[r].saw_non_monotonic);
    EXPECT_FALSE(stats[r].saw_inconsistent);
  }
  const auto final_snap = buffer.latest();
  ASSERT_NE(final_snap, nullptr);
  EXPECT_EQ(final_snap->tick, kFrames);
  EXPECT_EQ(final_snap->run_id, kFrames);
  EXPECT_EQ(final_snap->stored_food, static_cast<std::uint32_t>(kFrames) * 2u);
  EXPECT_EQ(final_snap->stored_wood, static_cast<std::uint32_t>(kFrames) * 3u);
  ASSERT_EQ(final_snap->agents.size(), 1u);
  EXPECT_EQ(final_snap->agents[0].id, static_cast<std::uint32_t>(kFrames));
}

} // namespace
} // namespace colony::concurrency