#!/usr/bin/env bash
#
# Apply clang-format to all C++ sources and headers.

set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$repo_root"

if ! command -v clang-format >/dev/null 2>&1; then
  echo "clang-format not found on PATH" >&2
  exit 1
fi

mapfile -t files < <(
  find include src tests plugins \
    \( -name '*.cpp' -o -name '*.cc' -o -name '*.hpp' -o -name '*.h' \) -type f
)

if [[ "${#files[@]}" -eq 0 ]]; then
  echo "No source files found."
  exit 0
fi

clang-format -i "${files[@]}"
echo "Formatted ${#files[@]} file(s)."
