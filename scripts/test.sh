#!/usr/bin/env bash
#
# Build (if needed) and run the freecoder test suite.

set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$repo_root"

preset="${1:-debug}"
build_dir="$repo_root/build"
[[ "$preset" != "debug" ]] && build_dir="$repo_root/build/${preset}"

if [[ ! -f "$build_dir/CMakeCache.txt" ]]; then
  cmake --preset "$preset"
fi

cmake --build "$build_dir" --parallel
ctest --test-dir "$build_dir" --output-on-failure
