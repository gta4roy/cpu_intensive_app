#pragma once

#include <atomic>
#include <cstddef>
#include <vector>
#include <thread>

// Spawns `intensity` busy-loop worker threads. Higher intensity => more threads
// => higher aggregate CPU load. Runs until stop() is called (e.g. on Ctrl+C).
class CpuLoadSimulator {
 public:
  explicit CpuLoadSimulator(int intensity);
  ~CpuLoadSimulator();

  CpuLoadSimulator(const CpuLoadSimulator&) = delete;
  CpuLoadSimulator& operator=(const CpuLoadSimulator&) = delete;

  void start();
  void stop();
  void wait();

  int intensity() const { return intensity_; }
  std::size_t worker_count() const { return workers_.size(); }

 private:
  void worker_main(std::size_t worker_id);

  int intensity_;
  std::atomic<bool> running_{false};
  std::vector<std::thread> workers_;
};
