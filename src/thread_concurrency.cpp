#include "thread_concurrency.hpp"

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>

ThreadConcurrencySimulator::ThreadConcurrencySimulator(Config config)
    : config_(config) {
  if (config_.min_threads < 1) {
    throw std::invalid_argument("min_threads must be >= 1");
  }
  if (config_.max_threads < config_.min_threads) {
    throw std::invalid_argument("max_threads must be >= min_threads");
  }
  if (config_.dwell_ms < 1) {
    throw std::invalid_argument("dwell_ms must be >= 1");
  }
  if (config_.bytes_per_thread < 64) {
    throw std::invalid_argument("bytes_per_thread must be >= 64");
  }
}

ThreadConcurrencySimulator::~ThreadConcurrencySimulator() {
  stop();
  wait();
}

void ThreadConcurrencySimulator::start() {
  if (running_.exchange(true)) {
    return;
  }
  live_count_.store(0, std::memory_order_release);
  next_thread_id_.store(1, std::memory_order_release);
  controller_ = std::thread(&ThreadConcurrencySimulator::controller_main, this);
}

void ThreadConcurrencySimulator::stop() {
  running_.store(false, std::memory_order_release);
}

void ThreadConcurrencySimulator::wait() {
  if (controller_.joinable()) {
    controller_.join();
  }
  join_all();
}

std::uint64_t ThreadConcurrencySimulator::shared_counter() const {
  std::lock_guard<std::mutex> lock(store_.mutex);
  return store_.counter;
}

void ThreadConcurrencySimulator::controller_main() {
  scale_to(config_.min_threads);

  bool growing = true;
  while (running_.load(std::memory_order_acquire)) {
    const int current = live_count_.load(std::memory_order_acquire);
    int target = current;
    if (growing) {
      target = current + 1;
      if (target > config_.max_threads) {
        growing = false;
        target = current - 1;
      }
    } else {
      target = current - 1;
      if (target < config_.min_threads) {
        growing = true;
        target = current + 1;
      }
    }
    if (config_.min_threads == config_.max_threads) {
      target = config_.min_threads;
    }

    scale_to(target);

    std::uint64_t counter = 0;
    std::size_t slots = 0;
    {
      std::lock_guard<std::mutex> lock(store_.mutex);
      counter = store_.counter;
      slots = store_.per_thread_slots.size();
    }
    const int live = live_count_.load(std::memory_order_acquire);
    std::cout << "concurrency: live_threads=" << live
              << " next_id=" << next_thread_id_.load()
              << " shared_counter=" << counter
              << " shared_slots=" << slots << " approx_local_bytes="
              << static_cast<unsigned long long>(live) * config_.bytes_per_thread
              << std::endl;

    const auto deadline =
        std::chrono::steady_clock::now() +
        std::chrono::milliseconds(config_.dwell_ms);
    while (running_.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
  }

  scale_to(0);
}

void ThreadConcurrencySimulator::scale_to(int target) {
  if (target < 0) {
    target = 0;
  }
  while (live_count_.load(std::memory_order_acquire) < target &&
         running_.load(std::memory_order_acquire)) {
    spawn_one();
  }
  // Allow scale-down even while stopping so workers exit cleanly.
  while (live_count_.load(std::memory_order_acquire) > target) {
    retire_one();
  }
}

void ThreadConcurrencySimulator::spawn_one() {
  auto worker = std::make_unique<Worker>();
  worker->id = next_thread_id_.fetch_add(1, std::memory_order_acq_rel);
  worker->stop.store(false, std::memory_order_release);
  worker->local_memory.assign(config_.bytes_per_thread, 0);

  {
    std::lock_guard<std::mutex> lock(store_.mutex);
    store_.per_thread_slots[worker->id] = 0;
  }

  Worker* raw = worker.get();
  raw->thread = std::thread(&ThreadConcurrencySimulator::worker_main, this, raw);

  {
    std::lock_guard<std::mutex> lock(workers_mutex_);
    workers_.push_back(std::move(worker));
  }
  live_count_.fetch_add(1, std::memory_order_acq_rel);
}

void ThreadConcurrencySimulator::retire_one() {
  std::unique_ptr<Worker> retiring;
  {
    std::lock_guard<std::mutex> lock(workers_mutex_);
    if (workers_.empty()) {
      return;
    }
    retiring = std::move(workers_.back());
    workers_.pop_back();
  }
  retiring->stop.store(true, std::memory_order_release);
  if (retiring->thread.joinable()) {
    retiring->thread.join();
  }
  {
    std::lock_guard<std::mutex> lock(store_.mutex);
    store_.per_thread_slots.erase(retiring->id);
  }
  live_count_.fetch_sub(1, std::memory_order_acq_rel);
}

void ThreadConcurrencySimulator::join_all() {
  std::vector<std::unique_ptr<Worker>> leftover;
  {
    std::lock_guard<std::mutex> lock(workers_mutex_);
    leftover.swap(workers_);
  }
  for (auto& worker : leftover) {
    worker->stop.store(true, std::memory_order_release);
    if (worker->thread.joinable()) {
      worker->thread.join();
    }
    {
      std::lock_guard<std::mutex> lock(store_.mutex);
      store_.per_thread_slots.erase(worker->id);
    }
    live_count_.fetch_sub(1, std::memory_order_acq_rel);
  }
}

void ThreadConcurrencySimulator::worker_main(Worker* worker) {
  const int id = worker->id;
  std::uint64_t local_ops = 0;

  while (!worker->stop.load(std::memory_order_acquire)) {
    // Touch private memory so RSS tracks live thread count.
    auto& buf = worker->local_memory;
    const std::size_t idx = local_ops % buf.size();
    buf[idx] = static_cast<std::uint8_t>((buf[idx] + id) & 0xFF);
    buf[(idx + 4096) % buf.size()] ^= static_cast<std::uint8_t>(local_ops);

    {
      std::lock_guard<std::mutex> lock(store_.mutex);
      const std::uint64_t seen = store_.counter;
      store_.counter = seen + 1;
      store_.per_thread_slots[id] =
          seen ^ (static_cast<std::uint64_t>(id) << 32) ^ local_ops;
    }

    ++local_ops;
  }
}
