#include "cpu_load.hpp"

#include <cstdint>
#include <stdexcept>

namespace {

// Keep the ALU busy and prevent the compiler from eliding the loop.
std::uint64_t burn_cpu(std::uint64_t seed) {
  std::uint64_t x = seed;
  for (int i = 0; i < 256; ++i) {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    x *= 0x9E3779B97F4A7C15ULL;
  }
  return x;
}

}  // namespace

CpuLoadSimulator::CpuLoadSimulator(int intensity) : intensity_(intensity) {
  if (intensity_ < 1) {
    throw std::invalid_argument("intensity must be a positive integer (>= 1)");
  }
}

CpuLoadSimulator::~CpuLoadSimulator() {
  stop();
  wait();
}

void CpuLoadSimulator::start() {
  if (running_.exchange(true)) {
    return;
  }

  workers_.clear();
  workers_.reserve(static_cast<std::size_t>(intensity_));
  for (int i = 0; i < intensity_; ++i) {
    workers_.emplace_back(&CpuLoadSimulator::worker_main, this,
                          static_cast<std::size_t>(i));
  }
}

void CpuLoadSimulator::stop() {
  running_.store(false, std::memory_order_release);
}

void CpuLoadSimulator::wait() {
  for (auto& t : workers_) {
    if (t.joinable()) {
      t.join();
    }
  }
  workers_.clear();
}

void CpuLoadSimulator::worker_main(std::size_t worker_id) {
  // Volatile sink so the burn result cannot be optimized away.
  volatile std::uint64_t sink = static_cast<std::uint64_t>(worker_id) + 1;

  while (running_.load(std::memory_order_acquire)) {
    sink = burn_cpu(sink);
    (void)sink;
  }
}
