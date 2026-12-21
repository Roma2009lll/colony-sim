#include <colony/concurrency/CommandQueue.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <latch>
#include <thread>
#include <variant>
#include <vector>

namespace colony::concurrency {
namespace {

TEST(CommandQueueTest, StartsEmptyAndDrainReturnsEmpty) {
  CommandQueue queue;
  EXPECT_TRUE(queue.empty());
  EXPECT_EQ(queue.size(), 0u);
  EXPECT_TRUE(queue.drain().empty());
}

TEST(CommandQueueTest, EnqueueAndDrainPreserveFifoOrderAndIds) {
  CommandQueue queue;
  const std::uint64_t id1 = queue.enqueue(sim::MarkDirective{{3, 4}});
  const std::uint64_t id2 =
      queue.enqueue(sim::CancelTask{tasks::TaskId{7}});
  const std::uint64_t id3 = queue.enqueue(sim::SetBalance{75});
  EXPECT_EQ(id1, 1u);
  EXPECT_EQ(id2, 2u);
  EXPECT_EQ(id3, 3u);
  EXPECT_FALSE(queue.empty());
  EXPECT_EQ(queue.size(), 3u);
  const auto drained = queue.drain();
  ASSERT_EQ(drained.size(), 3u);
  EXPECT_TRUE(queue.empty());
  EXPECT_EQ(queue.size(), 0u);
  EXPECT_EQ(drained[0].id, 1u);
  ASSERT_TRUE(std::holds_alternative<sim::MarkDirective>(drained[0].command));
  const auto &dir = std::get<sim::MarkDirective>(drained[0].command);
  EXPECT_EQ(dir.cell_.x, static_cast<decltype(dir.cell_.x)>(3));
  EXPECT_EQ(dir.cell_.y, static_cast<decltype(dir.cell_.y)>(4));
  EXPECT_EQ(drained[1].id, 2u);
  ASSERT_TRUE(std::holds_alternative<sim::CancelTask>(drained[1].command));
  const auto &cancel = std::get<sim::CancelTask>(drained[1].command);
  EXPECT_EQ(cancel.task_id_.value(), 7u);
  EXPECT_EQ(drained[2].id, 3u);
  ASSERT_TRUE(std::holds_alternative<sim::SetBalance>(drained[2].command));
  const auto &balance = std::get<sim::SetBalance>(drained[2].command);
  EXPECT_EQ(balance.food_weight_, 75u);
  EXPECT_TRUE(queue.drain().empty());
}

TEST(CommandQueueTest, ClearEmptiesQueueWithoutResettingIds) {
  CommandQueue queue;
  EXPECT_EQ(queue.enqueue(sim::SetBalance{10}), 1u);
  EXPECT_EQ(queue.enqueue(sim::SetBalance{20}), 2u);
  EXPECT_EQ(queue.size(), 2u);
  queue.clear();
  EXPECT_TRUE(queue.empty());
  EXPECT_EQ(queue.size(), 0u);
  EXPECT_TRUE(queue.drain().empty());
  EXPECT_EQ(queue.enqueue(sim::SetBalance{30}), 3u);
}

TEST(CommandQueueTest, DrainLeavesNextIdMonotonic) {
  CommandQueue queue;
  EXPECT_EQ(queue.enqueue(sim::SetBalance{15}), 1u);
  EXPECT_EQ(queue.drain().size(), 1u);
  EXPECT_TRUE(queue.drain().empty());
  EXPECT_EQ(queue.enqueue(sim::SetBalance{25}), 2u);
}

TEST(CommandQueueTest, ConcurrentEnqueueAndDrainPreserveAllCommandsAndOrder) {
  constexpr std::size_t kProducers = 4;
  constexpr std::size_t kPerProducer = 2000;
  constexpr std::size_t kTotal = kProducers * kPerProducer;
  CommandQueue queue;
  std::vector<std::uint64_t> returned_ids(kTotal, 0);
  std::vector<QueuedCommand> consumed;
  consumed.reserve(kTotal);
  std::latch start_gate{static_cast<std::ptrdiff_t>(kProducers + 1)};
  std::atomic<std::size_t> producers_finished{0};
  std::jthread consumer([&] {
    start_gate.arrive_and_wait();
    while (true) {
      auto batch = queue.drain();
      consumed.insert(consumed.end(), batch.begin(), batch.end());
      if (producers_finished.load(std::memory_order_acquire) == kProducers) {
        auto tail = queue.drain();
        consumed.insert(consumed.end(), tail.begin(), tail.end());
        break;
      }
      std::this_thread::yield();
    }
  });
  std::vector<std::jthread> producers;
  producers.reserve(kProducers);
  for (std::size_t p = 0; p < kProducers; ++p) {
    producers.emplace_back([&, p] {
      start_gate.arrive_and_wait();
      for (std::size_t i = 0; i < kPerProducer; ++i) {
        const std::size_t encoded = p * kPerProducer + i;
        returned_ids[encoded] = queue.enqueue(
            sim::CancelTask{tasks::TaskId{static_cast<std::uint32_t>(encoded)}});
      }
      producers_finished.fetch_add(1, std::memory_order_release);
    });
  }
  for (auto &producer : producers) {
    producer.join();
  }
  consumer.join();
  EXPECT_TRUE(queue.empty());
  ASSERT_EQ(consumed.size(), kTotal);
  std::vector<std::uint8_t> seen(kTotal, 0);
  std::vector<std::size_t> next_seq(kProducers, 0);
  for (std::size_t i = 0; i < kTotal; ++i) {
    EXPECT_EQ(consumed[i].id, static_cast<std::uint64_t>(i + 1));
    ASSERT_TRUE(std::holds_alternative<sim::CancelTask>(consumed[i].command));
    const std::size_t encoded =
        std::get<sim::CancelTask>(consumed[i].command).task_id_.value();
    ASSERT_LT(encoded, kTotal);
    EXPECT_EQ(seen[encoded], 0u);
    seen[encoded] = 1u;
    EXPECT_EQ(consumed[i].id, returned_ids[encoded]);
    const std::size_t producer = encoded / kPerProducer;
    const std::size_t seq = encoded % kPerProducer;
    EXPECT_EQ(seq, next_seq[producer]);
    ++next_seq[producer];
  }
}

} // namespace
} // namespace colony::concurrency