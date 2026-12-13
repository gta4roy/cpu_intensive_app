#!/usr/bin/env bash
# Run cpu_intensive_app (CPU load or thread-concurrency modes).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-${ROOT}/build}"
BIN="${BUILD_DIR}/cpu_intensive_app"

usage() {
  cat <<EOF
Usage: $(basename "$0") <command> [args...]

Commands:
  help, -h, --help
      Show this help.

  cpu <intensity>
      Existing CPU-load mode. intensity = number of busy worker threads (>= 1).
      Example:
        $(basename "$0") cpu 4

  concurrency <min_threads> <max_threads> [dwell_ms] [bytes_per_thread]
  -c <min_threads> <max_threads> [dwell_ms] [bytes_per_thread]
      Spawn/kill threads in [min, max]. Each thread gets a unique id and a
      private memory slab; shared counter/slots are mutex-protected.
      dwell_ms           Hold each thread count this long (default 1500).
      bytes_per_thread   Private slab size in bytes (default 1048576).
      Examples:
        $(basename "$0") concurrency 2 8
        $(basename "$0") concurrency 2 8 2000 1048576
        $(basename "$0") -c 4 16 1000 2097152

  build
      Configure and compile the binary (same as scripts/build.sh).

  -- <binary args...>
      Pass arguments straight through to cpu_intensive_app.
      Example:
        $(basename "$0") -- 4
        $(basename "$0") -- --concurrency 2 8

Stop any running mode with Ctrl+C.

Binary: ${BIN}
EOF
}

ensure_binary() {
  if [[ -x "${BIN}" ]]; then
    return 0
  fi
  echo "Binary not found at ${BIN}; building..."
  "${ROOT}/scripts/build.sh"
  if [[ ! -x "${BIN}" ]]; then
    echo "error: build did not produce ${BIN}" >&2
    exit 1
  fi
}

require_positive_int() {
  local name="$1"
  local value="$2"
  if [[ ! "${value}" =~ ^[1-9][0-9]*$ ]]; then
    echo "error: ${name} must be a positive integer (got '${value}')" >&2
    usage
    exit 1
  fi
}

if [[ $# -lt 1 ]]; then
  usage
  exit 1
fi

cmd="$1"
shift

case "${cmd}" in
  help|-h|--help)
    usage
    exit 0
    ;;
  build)
    exec "${ROOT}/scripts/build.sh"
    ;;
  cpu)
    if [[ $# -ne 1 ]]; then
      echo "error: cpu requires <intensity>" >&2
      usage
      exit 1
    fi
    require_positive_int intensity "$1"
    ensure_binary
    echo "Running CPU load: intensity=$1"
    echo "Stop with Ctrl+C."
    exec "${BIN}" "$1"
    ;;
  concurrency|-c)
    if [[ $# -lt 2 || $# -gt 4 ]]; then
      echo "error: concurrency requires <min_threads> <max_threads> [dwell_ms] [bytes_per_thread]" >&2
      usage
      exit 1
    fi
    require_positive_int min_threads "$1"
    require_positive_int max_threads "$2"
    if (( "$2" < "$1" )); then
      echo "error: max_threads must be >= min_threads" >&2
      exit 1
    fi
    if [[ $# -ge 3 ]]; then
      require_positive_int dwell_ms "$3"
    fi
    if [[ $# -eq 4 ]]; then
      require_positive_int bytes_per_thread "$4"
    fi
    ensure_binary
    echo "Running concurrency mode: $*"
    echo "Stop with Ctrl+C."
    exec "${BIN}" --concurrency "$@"
    ;;
  --)
    ensure_binary
    exec "${BIN}" "$@"
    ;;
  *)
    echo "error: unknown command '${cmd}'" >&2
    usage
    exit 1
    ;;
esac
