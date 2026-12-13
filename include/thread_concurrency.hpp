#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

// Spawns and retires a variable number of worker threads in [min_threads, max_threads].
// Each worker has a unique id, a private memory slab (RSS grows with live threads),
// and reads/writes a mutex-protected shared store.
class ThreadConcurrencySimulator {
 public:
  struct Config {
    int min_threads = 1;
    int max_threads = 1;
    int dwell_ms = 1500;
    std::size_t bytes_per_thread = 1024 * 1024;  // 1 MiB per live thread
  };

  explicit ThreadConcurrencySimulator(Config config);
  ~ThreadConcurrencySimulator();

  ThreadConcurrencySimulator(const ThreadConcurrencySimulator&) = delete;
  ThreadConcurrencySimulator& operator=(const ThreadConcurrencySimulator&) =
      delete;

  void start();
  void stop();
  void wait();

  int min_threads() const { return config_.min_threads; }
  int max_threads() const { return config_.max_threads; }
  int live_threads() const { return live_count_.load(std::memory_order_acquire); }
  std::uint64_t shared_counter() const;

 private:
  struct SharedStore {
    mutable std::mutex mutex;
    std::uint64_t counter = 0;
    // One slot per live thread id. Grows and shrinks with concurrency.
    std::unordered_map<int, std::uint64_t> per_thread_slots;
  };

  struct Worker {
    int id = 0;
    std::atomic<bool> stop{false};
    std::vector<std::uint8_t> local_memory;
    std::thread thread;
  };

  void controller_main();
  void worker_main(Worker* worker);
  void scale_to(int target);
  void spawn_one();
  void retire_one();
  void join_all();

  Config config_;
  SharedStore store_;
  std::vector<std::unique_ptr<Worker>> workers_;
  std::mutex workers_mutex_;
  std::atomic<bool> running_{false};
  std::atomic<int> live_count_{0};
  std::atomic<int> next_thread_id_{1};
  std::thread controller_;
};
