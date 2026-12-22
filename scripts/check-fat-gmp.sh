#!/usr/bin/env bash
# Fail unless the x86_64 GMP under PREFIX
# - selects its routines from the CPU it runs on, including CPUs newer than
#   GMP's model table, and
# - still runs on CPUs older than Haswell.
# GMP's own tests pass without either one on a CI runner.
set -euo pipefail

if [ "$#" -ne 1 ]; then
  echo "Usage: scripts/check-fat-gmp.sh PREFIX" >&2
  exit 2
fi

archive="$1/lib/libgmp.a"
if [ ! -f "$archive" ]; then
  echo "No libgmp.a under $1/lib" >&2
  exit 1
fi

# The dispatcher of --enable-fat, and the function that
# scripts/gmp-6.3.0-fat-isa.patch adds. T: defined here, not just referenced.
# Mach-O adds one underscore to every name.
for library in "$archive" "$1/lib/libgmp.dylib"; do
  [ -f "$library" ] || continue
  symbols=$(nm "$library" 2>/dev/null)
  for symbol in __gmpn_cpuvec_init chiavdf_isa_level; do
    if ! grep -Eq " T _?${symbol}\$" <<<"$symbols"; then
      echo "$library does not define $symbol" >&2
      exit 1
    fi
  done
done

# This fails when configure takes the build machine for the target, or when the
# compiler targets newer CPUs by default: see --build and -march in
# scripts/build-fat-gmp.sh.
"$(dirname "${BASH_SOURCE[0]}")/check-x86-64-baseline.sh" "$archive" "$1/lib/libgmpxx.a"

echo "GMP at $1 selects its routines by CPU"
