#!/usr/bin/env bash
# Fail unless the GMP under PREFIX selects its x86_64 routines from the CPU it
# runs on, including CPUs newer than GMP's model table. A build without that
# still passes every GMP test.
set -euo pipefail

if [ "$#" -ne 1 ]; then
  echo "Usage: scripts/check-fat-gmp.sh PREFIX" >&2
  exit 2
fi

libraries=("$1"/lib/libgmp.a "$1"/lib/libgmp.dylib)
checked=0
for library in "${libraries[@]}"; do
  [ -f "$library" ] || continue
  checked=$((checked + 1))
  symbols=$(nm "$library" 2>/dev/null)
  # The dispatcher of --enable-fat, and the function that
  # scripts/gmp-6.3.0-fat-isa.patch adds. T: defined here, not just referenced.
  # Mach-O adds one underscore to every name.
  for symbol in __gmpn_cpuvec_init chiavdf_isa_level; do
    if ! grep -Eq " T _?${symbol}\$" <<<"$symbols"; then
      echo "$library does not define $symbol" >&2
      exit 1
    fi
  done
done
if [ "$checked" -eq 0 ]; then
  echo "No libgmp under $1/lib" >&2
  exit 1
fi
echo "GMP at $1 selects its routines by CPU"
