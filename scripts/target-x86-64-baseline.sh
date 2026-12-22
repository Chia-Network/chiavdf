#!/usr/bin/env bash
# Make a GitHub runner's GCC build x86_64 Linux programs that run on every x86_64
# CPU. Run this once, after installing the compiler and before building anything
# that ships; scripts/check-x86-64-baseline.sh checks the result.
#
# The ubuntu-latest image is Ubuntu's amd64v3 variant. There, GCC targets
# Haswell-class CPUs by default. The C startup files also mark every program that
# links them as needing such a CPU, whatever the compiler flags are.
#
# Does nothing on other architectures.
set -euo pipefail

if [ "$(uname -s)-$(uname -m)" != Linux-x86_64 ]; then
  exit 0
fi
if [ "${GITHUB_ACTIONS:-}" != true ]; then
  echo "This changes the system's C startup files, so it runs only on a GitHub runner." >&2
  exit 1
fi

printf 'CFLAGS=-march=x86-64\nCXXFLAGS=-march=x86-64\n' >> "$GITHUB_ENV"

for name in crt1.o crtbegin.o; do
  for file in "$(dirname "$(gcc -print-file-name="$name")")"/*.o; do
    if readelf -n "$file" 2>/dev/null | grep -q 'x86 ISA needed:.*x86-64-v[2-9]'; then
      echo "Removing the CPU requirement from $file"
      sudo objcopy --remove-section=.note.gnu.property "$file"
    fi
  done
done
