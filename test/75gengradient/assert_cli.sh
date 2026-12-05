#!/usr/bin/env bash
set -euo pipefail

generator=$1
scratch=$(mktemp -d "${TMPDIR:-/tmp}/termforge-gen-gradient-cli.XXXXXX")
trap 'rm -rf -- "$scratch"' EXIT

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
cmp "$expected" "$asset"

defaults="$scratch/defaults.rgba"
default_header="$scratch/default-header.rgba"
"$generator" "$defaults"
printf '%b' '\x40\x00\x00\x00\x40\x00\x00\x00' >"$default_header"
head -c 8 "$defaults" | cmp "$default_header" -
[[ $(wc -c <"$defaults") -eq 16392 ]]

# Supplying only width must retain the default height.
"$generator" "$defaults" 1
printf '%b' '\x01\x00\x00\x00\x40\x00\x00\x00' >"$default_header"
head -c 8 "$defaults" | cmp "$default_header" -
[[ $(wc -c <"$defaults") -eq 264 ]]

strip="$scratch/strip.rgba"
strip_expected="$scratch/expected-strip.rgba"
"$generator" "$strip" 1 3
printf '%b' \
  '\x01\x00\x00\x00\x03\x00\x00\x00' \
  '\xff\x00\x00\xff\xff\x00\x7f\xff\xff\x00\xff\xff' >"$strip_expected"
cmp "$strip_expected" "$strip"

"$generator" "$strip" 3 1
printf '%b' \
  '\x03\x00\x00\x00\x01\x00\x00\x00' \
  '\xff\x00\x00\xff\x80\x7f\x00\xff\x00\xff\x00\xff' >"$strip_expected"
cmp "$strip_expected" "$strip"

# Reusing the path for a smaller image must leave no trailing pixels.
"$generator" "$strip" 1 1
printf '%b' '\x01\x00\x00\x00\x01\x00\x00\x00\xff\x00\x00\xff' >"$strip_expected"
cmp "$strip_expected" "$strip"

edge="$scratch/edge.rgba"
edge_expected="$scratch/edge-expected.rgba"
"$generator" "$edge" 2 4096
printf '%b' '\x02\x00\x00\x00\x00\x10\x00\x00' >"$edge_expected"
head -c 8 "$edge" | cmp "$edge_expected" -
[[ $(wc -c <"$edge") -eq 32776 ]]
# Both columns on each of the last two rows must share the same blue value.
printf '%b' '\xff\x00\xfe\xff\x00\xff\xfe\xff\xff\x00\xff\xff\x00\xff\xff\xff' >"$edge_expected"
tail -c 16 "$edge" | cmp "$edge_expected" -

absent="$scratch/absent.rgba"
expect_failure 'error: invalid width' "$absent" 0 2
if [[ -e $absent ]]; then
  printf 'Invalid width created %s\n' "$absent" >&2
  exit 1
fi

expect_failure 'error: invalid height' "$asset" 3 2junk
cmp "$expected" "$asset"
expect_failure 'error: invalid height' "$asset" 3 4097
cmp "$expected" "$asset"

# Narrowing these before validation would yield the valid endpoints 1 and 4096.
expect_failure 'error: invalid width' "$asset" 4294967297 2
cmp "$expected" "$asset"
expect_failure 'error: invalid height' "$asset" 3 4294971392
cmp "$expected" "$asset"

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
cmp "$expected" "$partial"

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
  cmp "$expected" "$rewrite"
fi
"$generator" "$rewrite" 3 2
cmp "$expected" "$rewrite"

# Unsigned conversion can turn a negative magnitude into a valid dimension.
# Check both argument positions, even if one failure leaves an artifact.
wrap_magnitude=$(getconf ULONG_MAX)
wrapped_width=$'\t-'"$wrap_magnitude"
wrapped_height=" -$wrap_magnitude"
wrap_failed=0
expect_failure 'error: invalid width' "$absent" "$wrapped_width" 2 || wrap_failed=1
if [[ -e $absent ]]; then
  printf 'Negative width created %s\n' "$absent" >&2
  wrap_failed=1
fi
expect_failure 'error: invalid height' "$asset" 3 "$wrapped_height" || wrap_failed=1
cmp "$expected" "$asset"
[[ $wrap_failed -eq 0 ]]
