#!/usr/bin/env bash
set -euo pipefail

generator=$1
cmake=$2
scratch=$(mktemp -d "${TMPDIR:-/tmp}/termforge-gen-gradient-cli.XXXXXX")
trap 'rm -rf -- "$scratch"' EXIT

compare_files() {
  if ! "$cmake" -E compare_files "$1" "$2"; then
    printf 'File comparison failed for %s and %s\n' "$1" "$2" >&2
    return 1
  fi
}

compare_slice() {
  local extract=$1 length=$2 actual=$3 expected=$4
  local slice="$scratch/slice.rgba" actual_length
  if ! "$extract" -c "$length" "$actual" >"$slice"; then
    printf 'Could not read %s bytes with %s from %s\n' "$length" "$extract" "$actual" >&2
    return 1
  fi
  actual_length=$(wc -c <"$slice")
  if [[ $actual_length -ne $length ]]; then
    printf 'Expected %s bytes from %s, got %s\n' "$length" "$actual" "$actual_length" >&2
    return 1
  fi
  compare_files "$expected" "$slice"
}

expect_failure() {
  local diagnostic=$1
  shift
  local status=0
  "$generator" "$@" >"$scratch/stdout" 2>"$scratch/stderr" || status=$?
  if [[ $status -ne 1 ]] || ! grep -Fq -- "$diagnostic" "$scratch/stderr"; then
    printf 'Expected exit 1 and "%s", got exit %s with stderr:\n' \
      "$diagnostic" "$status" >&2
    cat "$scratch/stderr" >&2
    return 1
  fi
}

asset="$scratch/gradient.rgba"
expected="$scratch/expected.rgba"
expect_failure 'usage:'
"$generator" "$asset" 3 2

# Little-endian 3x2 header followed by two rows of straight RGBA pixels.
printf '%b' \
  '\x03\x00\x00\x00\x02\x00\x00\x00' \
  '\xff\x00\x00\xff\x80\x7f\x00\xff\x00\xff\x00\xff' \
  '\xff\x00\xff\xff\x80\x7f\xff\xff\x00\xff\xff\xff' >"$expected"
compare_files "$expected" "$asset"

defaults="$scratch/defaults.rgba"
default_header="$scratch/default-header.rgba"
"$generator" "$defaults"
printf '%b' '\x40\x00\x00\x00\x40\x00\x00\x00' >"$default_header"
compare_slice head 8 "$defaults" "$default_header"
[[ $(wc -c <"$defaults") -eq 16392 ]]

# Supplying only width must retain the default height.
"$generator" "$defaults" 1
printf '%b' '\x01\x00\x00\x00\x40\x00\x00\x00' >"$default_header"
compare_slice head 8 "$defaults" "$default_header"
[[ $(wc -c <"$defaults") -eq 264 ]]

strip="$scratch/strip.rgba"
strip_expected="$scratch/expected-strip.rgba"
"$generator" "$strip" 1 3
printf '%b' \
  '\x01\x00\x00\x00\x03\x00\x00\x00' \
  '\xff\x00\x00\xff\xff\x00\x7f\xff\xff\x00\xff\xff' >"$strip_expected"
compare_files "$strip_expected" "$strip"

"$generator" "$strip" 3 1
printf '%b' \
  '\x03\x00\x00\x00\x01\x00\x00\x00' \
  '\xff\x00\x00\xff\x80\x7f\x00\xff\x00\xff\x00\xff' >"$strip_expected"
compare_files "$strip_expected" "$strip"

# Reusing the path for a smaller image must leave no trailing pixels.
"$generator" "$strip" 1 1
printf '%b' '\x01\x00\x00\x00\x01\x00\x00\x00\xff\x00\x00\xff' >"$strip_expected"
compare_files "$strip_expected" "$strip"

edge="$scratch/edge.rgba"
edge_expected="$scratch/edge-expected.rgba"
"$generator" "$edge" 2 4096
printf '%b' '\x02\x00\x00\x00\x00\x10\x00\x00' >"$edge_expected"
compare_slice head 8 "$edge" "$edge_expected"
[[ $(wc -c <"$edge") -eq 32776 ]]
# Both columns on each of the last two rows must share the same blue value.
printf '%b' '\xff\x00\xfe\xff\x00\xff\xfe\xff\xff\x00\xff\xff\x00\xff\xff\xff' >"$edge_expected"
compare_slice tail 16 "$edge" "$edge_expected"

absent="$scratch/absent.rgba"
expect_failure 'error: invalid width' "$absent" 0 2
if [[ -e $absent ]]; then
  printf 'Invalid width created %s\n' "$absent" >&2
  exit 1
fi

expect_failure 'error: invalid height' "$asset" 3 2junk
compare_files "$expected" "$asset"
expect_failure 'error: invalid height' "$asset" 3 4097
compare_files "$expected" "$asset"

mkdir "$scratch/output-directory"
expect_failure 'error: failed to write' "$scratch/output-directory" 3 2
[[ -d $scratch/output-directory ]]

partial="$scratch/partial.rgba"
(
  # Let the tool create the file and start writing, then force a short write.
  # Ignore SIGXFSZ so the tool can report the error and clean up.
  trap '' XFSZ
  ulimit -f 1
  expect_failure 'error: failed to write' "$partial" 128 128
)
if [[ -e $partial ]]; then
  printf 'Failed write left a partial asset at %s\n' "$partial" >&2
  exit 1
fi
"$generator" "$partial" 3 2
compare_files "$expected" "$partial"

# Fail while rewriting an existing asset with a small, buffered image.
rewrite="$scratch/rewrite.rgba"
cp "$asset" "$rewrite"
(
  trap '' XFSZ
  ulimit -f 1
  expect_failure 'error: failed to write' "$rewrite" 17 17
)
# An intact previous asset is safe to keep. A partially rewritten file is not.
if [[ -e $rewrite ]]; then
  compare_files "$expected" "$rewrite"
fi
"$generator" "$rewrite" 3 2
compare_files "$expected" "$rewrite"
