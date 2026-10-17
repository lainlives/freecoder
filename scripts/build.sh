#!/usr/bin/env bash
#
# Configure and build freecoder.
#
# Usage: scripts/build.sh [preset] [--clean] [--rocm] [--no-llama]
#   preset   one of: debug (default), release, asan
#   --clean  remove the build directory first
#   --rocm   enable ROCm/HIP support (requires ROCm installed)
#   --no-llama disable llama.cpp build (CPU-only)

set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$repo_root"

preset="debug"
clean=0
rocm=0
no_llama=0
for arg in "$@"; do
  case "$arg" in
    --clean) clean=1 ;;
    debug|release|asan) preset="$arg" ;;
    --rocm) rocm=1 ;;
    --no-llama) no_llama=1 ;;
    *) echo "unknown argument: $arg" >&2; exit 2 ;;
  esac
done

if [[ "$clean" -eq 1 ]]; then
  echo "Removing build directory for preset '$preset'..."
  rm -rf "$repo_root/build/${preset}"
  [[ "$preset" == "debug" ]] && rm -rf "$repo_root/build"
fi

# Source ROCm environment if requested
if [[ "$rocm" -eq 1 ]]; then
  echo "Sourcing ROCm environment..."
  if [[ -f "$repo_root/../opt/rocm/rocm_env.sh" ]]; then
    source "$repo_root/../opt/rocm/rocm_env.sh"
  elif command -v roc-settings >/dev/null 2>&1; then
    roc-settings --init-env
    export PATH="/opt/rocm/bin:$PATH"
  else
    echo "WARNING: ROCm environment not found. Enable ROCm manually or set FREECODER_ENABLE_HIP=ON with HIP_ROOT_DIR"
  fi
fi

echo "Configuring preset '$preset'..."
cmake --preset "$preset"

echo "Building preset '$preset'..."
cmake --build "$repo_root/build/${preset}" --parallel

echo "Done. Binaries are in $repo_root/build/${preset}/out/bin"
