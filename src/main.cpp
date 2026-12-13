#include "cpu_load.hpp"
#include "thread_concurrency.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

std::atomic<bool> g_stop_requested{false};

void on_signal(int /*signo*/) {
  g_stop_requested.store(true, std::memory_order_release);
}

void print_usage(const char* argv0) {
  std::cerr
      << "Usage:\n"
      << "  " << argv0 << " <intensity>\n"
      << "      Busy-loop CPU load. intensity = worker thread count (>= 1).\n"
      << "  " << argv0
      << " --concurrency <min_threads> <max_threads> [dwell_ms] [bytes_per_thread]\n"
      << "  " << argv0
      << " -c <min_threads> <max_threads> [dwell_ms] [bytes_per_thread]\n"
      << "      Vary live threads in [min, max], each with a unique id.\n"
      << "      Workers mutex-protect a shared counter/slots and hold a private\n"
      << "      memory slab so RSS grows as concurrency grows.\n"
      << "      dwell_ms           Hold each thread count this long (default 1500).\n"
      << "      bytes_per_thread   Private slab size (default 1048576).\n"
      << "  Stop with Ctrl+C.\n";
}

int parse_positive_int(const char* text, const char* name) {
  std::size_t consumed = 0;
  const int value = std::stoi(text, &consumed);
  if (consumed != std::string(text).size() || value < 1) {
    throw std::invalid_argument(std::string(name) + " must be a positive integer");
  }
  return value;
}

unsigned long parse_positive_ulong(const char* text, const char* name) {
  std::size_t consumed = 0;
  const unsigned long value = std::stoul(text, &consumed);
  if (consumed != std::string(text).size() || value < 1) {
    throw std::invalid_argument(std::string(name) + " must be a positive integer");
  }
  return value;
}

int run_cpu_load(int intensity) {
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

int run_concurrency(const ThreadConcurrencySimulator::Config& config) {
  ThreadConcurrencySimulator simulator(config);

  const unsigned hw = std::thread::hardware_concurrency();
  std::cout << "cpu_intensive_app concurrency mode\n"
            << "  min_threads:       " << simulator.min_threads() << "\n"
            << "  max_threads:       " << simulator.max_threads() << "\n"
            << "  dwell_ms:          " << config.dwell_ms << "\n"
            << "  bytes_per_thread:  " << config.bytes_per_thread << "\n"
            << "  hardware concurrency: " << (hw == 0 ? 1u : hw) << "\n"
            << "Threads ramp within the range; each gets a unique id.\n"
            << "Press Ctrl+C to stop.\n"
            << std::flush;

  simulator.start();

  while (!g_stop_requested.load(std::memory_order_acquire)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }

  simulator.stop();
  simulator.wait();

  std::cout << "\nStopped. shared_counter=" << simulator.shared_counter() << "\n";
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    print_usage(argv[0]);
    return 1;
  }

  const std::string mode = argv[1];
  if (mode == "-h" || mode == "--help") {
    print_usage(argv[0]);
    return 0;
  }

  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);

  try {
    if (mode == "--concurrency" || mode == "-c") {
      if (argc < 4 || argc > 6) {
        print_usage(argv[0]);
        return 1;
      }
      ThreadConcurrencySimulator::Config config;
      config.min_threads = parse_positive_int(argv[2], "min_threads");
      config.max_threads = parse_positive_int(argv[3], "max_threads");
      if (argc >= 5) {
        config.dwell_ms = parse_positive_int(argv[4], "dwell_ms");
      }
      if (argc == 6) {
        config.bytes_per_thread =
            static_cast<std::size_t>(parse_positive_ulong(argv[5], "bytes_per_thread"));
      }
      return run_concurrency(config);
    }

    if (argc != 2) {
      print_usage(argv[0]);
      return 1;
    }

    const int intensity = parse_positive_int(argv[1], "intensity");
    return run_cpu_load(intensity);
  } catch (const std::exception& ex) {
    std::cerr << "error: " << ex.what() << "\n";
    print_usage(argv[0]);
    return 1;
  }
}
