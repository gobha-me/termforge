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
"$generator" "$asset" 3 2

# Little-endian 3x2 header followed by two rows of straight RGBA pixels.
printf '%b' \
  '\x03\x00\x00\x00\x02\x00\x00\x00' \
  '\xff\x00\x00\xff\x80\x7f\x00\xff\x00\xff\x00\xff' \
  '\xff\x00\xff\xff\x80\x7f\xff\xff\x00\xff\xff\xff' >"$expected"
cmp "$expected" "$asset"

absent="$scratch/absent.rgba"
expect_failure 'error: invalid width' "$absent" 0 2
if [[ -e $absent ]]; then
  printf 'Invalid width created %s\n' "$absent" >&2
  exit 1
fi

expect_failure 'error: invalid height' "$asset" 3 2junk
cmp "$expected" "$asset"

mkdir "$scratch/output-directory"
expect_failure 'error: failed to write' "$scratch/output-directory" 3 2
[[ -d $scratch/output-directory ]]
