#!/usr/bin/env bash
# Build and run the host tests under ASan + UBSan.
#   tests/run.sh            run everything
#   tests/run.sh zone       run tests whose name contains "zone"
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
build="$here/build"

cmake -S "$here" -B "$build" -DCMAKE_BUILD_TYPE=Debug >/dev/null
cmake --build "$build" --parallel >/dev/null

export ASAN_OPTIONS=detect_leaks=1:abort_on_error=1
export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
"$build/hbtests" "${1:-}"
