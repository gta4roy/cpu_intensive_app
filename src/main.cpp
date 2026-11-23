#include "cpu_load.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

namespace {

std::atomic<bool> g_stop_requested{false};

void on_signal(int /*signo*/) {
  g_stop_requested.store(true, std::memory_order_release);
}

void print_usage(const char* argv0) {
  std::cerr << "Usage: " << argv0 << " <intensity>\n"
            << "  intensity  Positive integer. Number of busy worker threads.\n"
            << "             Higher value => higher CPU load.\n"
            << "  Stop with Ctrl+C.\n";
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    print_usage(argv[0]);
    return 1;
  }

  int intensity = 0;
  try {
    std::size_t consumed = 0;
    intensity = std::stoi(argv[1], &consumed);
    if (consumed != std::string(argv[1]).size() || intensity < 1) {
      throw std::invalid_argument("invalid intensity");
    }
  } catch (const std::exception&) {
    std::cerr << "error: intensity must be a positive integer\n";
    print_usage(argv[0]);
    return 1;
  }

  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);

  CpuLoadSimulator simulator(intensity);

  const unsigned hw = std::thread::hardware_concurrency();
  std::cout << "cpu_intensive_app starting\n"
            << "  intensity (worker threads): " << simulator.intensity() << "\n"
            << "  hardware concurrency:       " << (hw == 0 ? 1u : hw) << "\n"
            << "Press Ctrl+C to stop.\n"
            << std::flush;

  simulator.start();

  while (!g_stop_requested.load(std::memory_order_acquire)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }

  simulator.stop();
  simulator.wait();

  std::cout << "\nStopped.\n";
  return 0;
}
