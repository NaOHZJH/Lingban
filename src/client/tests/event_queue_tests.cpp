#include <atomic>
#include <chrono>
#include <cstddef>
#include <iostream>
#include <set>
#include <string_view>
#include <thread>
#include <vector>

#include "desktop_pet/client/event_queue.hpp"

namespace client = desktop_pet::client;

namespace {

int g_failures = 0;

void check(bool condition, std::string_view what, int line) {
  if (!condition) {
    std::cerr << "line " << line << ": check failed: " << what << "\n";
    ++g_failures;
  }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

void test_fifo() {
  client::EventQueue<int> queue(8);
  CHECK(queue.Push(1));
  CHECK(queue.Push(2, true));
  int value = 0;
  CHECK(queue.TryPop(value) && value == 1);
  CHECK(queue.TryPop(value) && value == 2);
  CHECK(!queue.TryPop(value));
  CHECK(queue.dropped() == 0);
}

void test_critical_survives_noncritical_overflow() {
  client::EventQueue<int> queue(3);
  CHECK(queue.Push(0));
  CHECK(queue.Push(1));
  CHECK(queue.Push(2));
  CHECK(queue.Push(99, true));   // evicts 0
  CHECK(queue.Push(100));        // evicts 1
  int value = 0;
  CHECK(queue.TryPop(value) && value == 2);
  CHECK(queue.TryPop(value) && value == 99);
  CHECK(queue.TryPop(value) && value == 100);
  CHECK(!queue.TryPop(value));
  CHECK(queue.dropped() == 2);
}

void test_noncritical_rejected_when_full_of_critical() {
  client::EventQueue<int> queue(2);
  CHECK(queue.Push(10, true));
  CHECK(queue.Push(11, true));
  CHECK(!queue.Push(12));
  CHECK(queue.dropped() == 1);
  int value = 0;
  CHECK(queue.TryPop(value) && value == 10);
  CHECK(queue.TryPop(value) && value == 11);
}

void test_critical_overflow_is_counted() {
  client::EventQueue<int> queue(2);
  CHECK(queue.Push(10, true));
  CHECK(queue.Push(11, true));
  CHECK(queue.Push(12, true));
  CHECK(queue.dropped() == 1);
  int value = 0;
  CHECK(queue.TryPop(value) && value == 11);
  CHECK(queue.TryPop(value) && value == 12);
}

void test_wait_and_close() {
  client::EventQueue<int> queue(4);
  int value = 0;
  CHECK(!queue.WaitPop(value, std::chrono::milliseconds(10)));

  std::thread producer([&queue] {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    queue.Push(7);
  });
  CHECK(queue.WaitPop(value, std::chrono::milliseconds(1000)));
  CHECK(value == 7);
  producer.join();

  std::thread closer([&queue] {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    queue.Close();
  });
  CHECK(!queue.WaitPop(value, std::chrono::milliseconds(1000)));
  closer.join();
  CHECK(queue.closed());
  CHECK(!queue.Push(8));
}

void test_concurrent_accounting() {
  client::EventQueue<int> queue(64);
  constexpr int kProducers = 4;
  constexpr int kPerProducer = 1000;
  std::vector<std::thread> producers;
  producers.reserve(kProducers);
  for (int producer = 0; producer < kProducers; ++producer) {
    producers.emplace_back([&queue, producer, kPerProducer] {
      for (int i = 0; i < kPerProducer; ++i) {
        queue.Push(producer * 10000 + i);
      }
    });
  }
  for (auto& thread : producers) {
    thread.join();
  }

  std::set<int> seen;
  int value = 0;
  std::size_t delivered = 0;
  while (queue.TryPop(value)) {
    ++delivered;
    seen.insert(value);
  }
  const std::size_t produced =
      static_cast<std::size_t>(kProducers * kPerProducer);
  CHECK(seen.size() == delivered);
  CHECK(delivered + queue.dropped() == produced);
  CHECK(queue.size() == 0);
}

}  // namespace

int main() {
  test_fifo();
  test_critical_survives_noncritical_overflow();
  test_noncritical_rejected_when_full_of_critical();
  test_critical_overflow_is_counted();
  test_wait_and_close();
  test_concurrent_accounting();

  if (g_failures != 0) {
    std::cerr << g_failures << " check(s) failed\n";
    return 1;
  }
  std::cout << "event queue tests passed\n";
  return 0;
}
