#!/usr/bin/env bash
set -euo pipefail

if (($# != 0)); then
  echo "usage: tools/lint.sh" >&2
  exit 2
fi

tidy=${CLANG_TIDY:-clang-tidy}
runner=${RUN_CLANG_TIDY:-run-clang-tidy}
compiler=${CLANGXX:-clang++}
build_dir=${TERMFORGE_TIDY_BUILD_DIR:-build-tidy}
jobs=${TERMFORGE_TIDY_JOBS:-2}

for tool in "$tidy" "$runner" "$compiler"; do
  if ! command -v "$tool" >/dev/null 2>&1; then
    echo "error: $tool was not found; install Clang and clang-tidy 20 or newer" >&2
    exit 1
  fi
done

for tool in "$tidy" "$compiler"; do
  version=$("$tool" --version)
  if [[ ! "$version" =~ version[[:space:]]([0-9]+)\. ]] || ((10#${BASH_REMATCH[1]} < 20)); then
    echo "error: TermForge linting requires Clang and clang-tidy 20 or newer; $tool reported: $version" >&2
    exit 1
  fi
done

if [[ ! "$jobs" =~ ^[1-9][0-9]*$ ]]; then
  echo "error: TERMFORGE_TIDY_JOBS must be a positive integer" >&2
  exit 2
fi

repo_root=$(git rev-parse --show-toplevel)
cd "$repo_root"

cmake -S . -B "$build_dir" \
  -DCMAKE_CXX_COMPILER="$compiler" \
  -DCMAKE_BUILD_TYPE=Release \
  -Dtermforge_TESTS=OFF \
  -Dtermforge_EXAMPLES=OFF \
  -Dtermforge_BIN=OFF \
  -Dtermforge_BENCH=OFF \
  -Dtermforge_INSTALL=OFF

"$runner" \
  -p "$build_dir" \
  -j "$jobs" \
  -clang-tidy-binary "$tidy" \
  -header-filter='^.*/(include/termforge|src/lib)/' \
  -warnings-as-errors='*' \
  -quiet \
  '^.*/src/lib/.*[.]cpp$'
