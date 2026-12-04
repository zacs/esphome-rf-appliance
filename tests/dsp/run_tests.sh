#!/usr/bin/env bash
# Phase 2 host tests, no hardware needed: builds the DSP, runs the unit and synthetic-signal tests, then replays
# recorded captures through our DSP and upstream rtl_433 and compares them (docs/DSP.md).
# Needs: a C compiler, CMake 3.20+, Python 3, git, and network access the first time (rtl_433 and its captures are
# fetched into tests/dsp/.cache).
#
#   tests/dsp/run_tests.sh                    # everything
#   tests/dsp/run_tests.sh my_433.92M_250k.cu8  # also compare your own captures
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
jobs="$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"

cmake -S "$here" -B "$here/build" -DCMAKE_BUILD_TYPE=RelWithDebInfo >/dev/null
cmake --build "$here/build" -j"$jobs"
ctest --test-dir "$here/build" --output-on-failure --no-tests=error
python3 "$here/compare_captures.py" --build-dir "$here/build" "$@"
