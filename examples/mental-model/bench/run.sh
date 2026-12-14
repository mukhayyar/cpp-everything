#!/bin/sh
# Build and run both sides with full optimization for this machine.
set -e
cd "$(dirname "$0")"
native=-mcpu=native
c++ -std=c++20 -O3 -march=native -x c++ -fsyntax-only /dev/null 2>/dev/null && native=-march=native
c++ -std=c++20 -O3 $native kernels.cpp -o kernels_cpp
./kernels_cpp
if command -v rustc >/dev/null 2>&1; then
  rustc -C opt-level=3 -C target-cpu=native kernels.rs -o kernels_rs 2>/dev/null
  echo
  ./kernels_rs
else
  echo "(rustc not found: skipped the Rust side)"
fi
