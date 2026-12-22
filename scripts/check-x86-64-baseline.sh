#!/usr/bin/env bash
# Fail unless these x86_64 programs, libraries or archives run on CPUs older
# than Haswell. No other CI job would notice: every runner has a newer CPU.
#
# Newer instructions may be only in routines that are selected by CPU at run
# time. They are recognized by name, so do not strip the files first.
set -euo pipefail

if [ "$#" -eq 0 ]; then
  echo "Usage: scripts/check-x86-64-baseline.sh FILE..." >&2
  exit 2
fi

# glibc refuses to start a program that is marked as needing a newer CPU.
# Only ELF files can have the mark.
if command -v readelf >/dev/null; then
  for file in "$@"; do
    if readelf -n "$file" 2>/dev/null | grep 'x86 ISA needed:.*x86-64-v[2-9]'; then
      echo "$file is marked as needing a newer CPU; see scripts/target-x86-64-baseline.sh" >&2
      exit 1
    fi
  done
else
  for file in "$@"; do
    if [ "$(od -An -tx1 -N4 "$file" 2>/dev/null | tr -d ' \n')" = 7f454c46 ]; then
      echo "readelf is required to check ELF ISA notes on $file" >&2
      exit 1
    fi
  done
fi

# POPCNT, AVX and later, BMI, ADX and LZCNT. Older CPUs crash on these, or give
# wrong results (lzcnt). tzcnt is not listed: GMP uses it on purpose where older
# CPUs, which run it as bsf, get the same result.
#
# Selected by CPU, by function name or by the name of the object in an archive:
# GMP's routines, chiavdf's generated assembly, and the helpers in refcode/lzcnt.c.
#
# Finding no such routine means that this check cannot read the disassembly, so
# that fails too.
objdump -d "$@" | awk '
  /file format/ {
    object = $0
    sub(/:[ \t]*file format.*/, "", object)
    sub(/^.*[(\/]/, "", object)
    sub(/\)$/, "", object)
    function_name = ""
    selected_object = object ~ /^(coreihwl|coreibwl|skylake|zen)_/
    next
  }
  /^[0-9a-f]+ <.*>:/ {
    function_name = $2
    gsub(/[<>:]/, "", function_name)
    selected_function = function_name ~ /_(coreihwl|coreibwl|skylake|zen)$|(^|_)avx(2|512)_|^lzcnt(32|64)_gcc_x(86|64)$/
    next
  }
  /[ \t](mulx|adcx|adox|lzcnt|andn|bextr|blsi|blsmsk|blsr|bzhi|pdep|pext|rorx|sarx|shlx|shrx|popcnt)[lqw]?[ \t]|[ \t]v[a-z0-9]+[ \t]/ {
    if (selected_object || (function_name != "" && selected_function)) expected++
    else if (!unsafe[object, function_name]++) names = names "\n  " object " " function_name
  }
  END {
    if (names != "") {
      print "These need a newer CPU, but are not selected by CPU:" names > "/dev/stderr"
      exit 1
    }
    if (!expected) {
      print "Found none of the routines that are selected by CPU" > "/dev/stderr"
      exit 1
    }
  }'

echo "Runs on x86_64 CPUs older than Haswell: $*"
