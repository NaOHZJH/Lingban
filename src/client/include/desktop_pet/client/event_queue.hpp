#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <utility>

namespace desktop_pet::client {

// Thread-safe bounded hand-off queue. Critical entries are protected from
// eviction by non-critical traffic, so terminal events survive a backlog of
// text fragments. Every eviction or rejection is counted by dropped().
template <typename T>
class EventQueue {
 public:
  explicit EventQueue(std::size_t capacity = 1024)
      : capacity_(capacity == 0 ? 1 : capacity) {}

  EventQueue(const EventQueue&) = delete;
  EventQueue& operator=(const EventQueue&) = delete;

  // Returns false for a rejected non-critical push (queue full of critical
  // entries) or after Close(). Critical pushes are always admitted; if every
  // slot is critical the oldest critical entry is evicted and counted.
  bool Push(T value, bool critical = false) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (closed_) {
      ++dropped_;
      return false;
    }
    if (items_.size() >= capacity_) {
      auto victim = std::find_if(items_.begin(), items_.end(),
                                 [](const Item& item) { return !item.critical; });
      if (victim != items_.end()) {
        items_.erase(victim);
        ++dropped_;
      } else if (critical) {
        items_.pop_front();
        ++dropped_;
      } else {
        ++dropped_;
        return false;
      }
    }
    items_.push_back(Item{std::move(value), critical});
    ready_.notify_one();
    return true;
  }

  bool TryPop(T& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (items_.empty()) {
      return false;
    }
    out = std::move(items_.front().value);
    items_.pop_front();
    return true;
  }

  // Waits for an item, a closed queue, or the timeout. Queued items remain
  // drainable after Close().
  bool WaitPop(T& out, std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(mutex_);
    ready_.wait_for(lock, timeout,
                    [this] { return !items_.empty() || closed_; });
    if (items_.empty()) {
      return false;
    }
    out = std::move(items_.front().value);
    items_.pop_front();
    return true;
  }

  // Discards queued entries; they are counted as dropped so overflow remains
  // observable.
  void Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    dropped_ += items_.size();
    items_.clear();
  }

  void Close() {
    std::lock_guard<std::mutex> lock(mutex_);
    closed_ = true;
    ready_.notify_all();
  }

  std::size_t size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return items_.size();
  }

  std::size_t dropped() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return dropped_;
  }

  bool closed() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return closed_;
  }

  std::size_t capacity() const noexcept { return capacity_; }

 private:
  struct Item {
    T value;
    bool critical;
  };

  const std::size_t capacity_;
  mutable std::mutex mutex_;
  std::condition_variable ready_;
  std::deque<Item> items_;
  std::size_t dropped_ = 0;
  bool closed_ = false;
};

}  // namespace desktop_pet::client
