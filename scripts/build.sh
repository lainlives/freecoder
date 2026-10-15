#!/usr/bin/env bash
#
# Configure and build freecoder.
#
# Usage: scripts/build.sh [preset] [--clean]
#   preset   one of: debug (default), release, asan
#   --clean  remove the build directory first

set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$repo_root"

preset="debug"
clean=0
for arg in "$@"; do
  case "$arg" in
    --clean) clean=1 ;;
    debug|release|asan) preset="$arg" ;;
    *) echo "unknown argument: $arg" >&2; exit 2 ;;
  esac
done

if [[ "$clean" -eq 1 ]]; then
  echo "Removing build directory for preset '$preset'..."
  rm -rf "$repo_root/build/${preset}"
  [[ "$preset" == "debug" ]] && rm -rf "$repo_root/build"
fi

echo "Configuring preset '$preset'..."
cmake --preset "$preset"

echo "Building preset '$preset'..."
cmake --build "$repo_root/build/${preset}" --parallel

echo "Done. Binaries are in $repo_root/build/${preset}/out/bin"
