# cpu_intensive_app

C++ sample for **performance engineering** experiments on Linux: generate CPU load and observe **thread concurrency** (spawn/kill, mutex-protected shared memory, RSS growth with live threads).

Both modes run until **Ctrl+C**.

## Prerequisites

- C++17 compiler (`g++` or `clang++`)
- CMake ≥ 3.16 (preferred), **or** GNU Make
- `pthread`

## Compile

From the project root (`cpu_intensive_app/`):

```bash
./scripts/build.sh
```

This configures CMake into `build/` and compiles `build/cpu_intensive_app`.

Equivalent:

```bash
./scripts/run.sh build
```

Or CMake directly:

```bash
cmake -S . -B build
cmake --build build -j"$(nproc)"
```

Or Make:

```bash
make
```

Binary: `build/cpu_intensive_app`

## Run (start script)

`scripts/run.sh` is the start script. Use its **help** command first:

```bash
./scripts/run.sh help
```

Same as `./scripts/run.sh -h` or `./scripts/run.sh --help`. Running it with no arguments also prints help.

If the binary is missing, `cpu` and `concurrency` build it automatically.

### CPU load

Spawns `<intensity>` busy-loop worker threads. Higher intensity → more threads → higher CPU use.

```bash
./scripts/run.sh cpu 4
```

### Thread concurrency

Ramps live threads between `<min_threads>` and `<max_threads>`. Each worker gets a unique id, a private memory slab (RSS tracks live thread count), and reads/writes a **mutex-protected** shared counter.

```bash
./scripts/run.sh concurrency 2 8
./scripts/run.sh concurrency 2 8 2000 1048576
./scripts/run.sh -c 4 16 1000 2097152
```

| Argument | Meaning | Default |
|----------|---------|---------|
| `min_threads` | Lower bound of live workers | required |
| `max_threads` | Upper bound (`>= min_threads`) | required |
| `dwell_ms` | How long to hold each thread count | `1500` |
| `bytes_per_thread` | Private slab size per live thread | `1048576` (1 MiB) |

### Pass-through to the binary

```bash
./scripts/run.sh -- 4
./scripts/run.sh -- --concurrency 2 8
```

## Run the binary directly

```bash
./build/cpu_intensive_app 4
./build/cpu_intensive_app --concurrency 2 8
./build/cpu_intensive_app --concurrency 2 8 2000 1048576
./build/cpu_intensive_app -h
```

## Layout

| Path | Role |
|------|------|
| `src/main.cpp` | CLI: CPU-load vs `--concurrency` |
| `src/cpu_load.cpp` | Busy-loop workers (`CpuLoadSimulator`) |
| `include/cpu_load.hpp` | CPU-load API |
| `src/thread_concurrency.cpp` | Variable threads, mutex, per-thread memory |
| `include/thread_concurrency.hpp` | Concurrency API |
| `scripts/build.sh` | CMake configure + compile |
| `scripts/run.sh` | Start script (help, cpu, concurrency, build) |
| `CMakeLists.txt` | CMake build |
| `Makefile` | Alternate Make build |
