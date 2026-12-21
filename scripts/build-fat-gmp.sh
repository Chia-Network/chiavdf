#!/usr/bin/env bash
# Build the GMP that chiavdf's binaries link on every platform except macOS
# arm64, which has scripts/build-macos-gmp.sh. The release is pinned in
# scripts/gmp-pin.sh.
#
# x86_64 builds select their assembly routines from the CPU they run on
# (--enable-fat plus scripts/gmp-6.3.0-fat-isa.patch). GMP has no such build for
# ARM64, so there it has only the generic ones.
#
# Windows (MSYS2 UCRT64 shell), static: the wheels, the timelord, the C
# libraries and the Rust crate. The MinGW runtime archives that libgmp.a needs
# are copied next to it.
# Linux, static: the wheels, the timelord, the C libraries and the Rust crate's
# tests.
# macOS Intel, shared and static: the wheels and the timelord bundle the dylib,
# the Rust crate links the archive.
#
# GMP_TARBALL and GMP_BUILD_DIR work as described in scripts/gmp-pin.sh.
set -euo pipefail

if [ "$#" -ne 1 ]; then
  echo "Usage: scripts/build-fat-gmp.sh PREFIX" >&2
  exit 2
fi

script_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# shellcheck source=scripts/gmp-pin.sh
source "$script_dir/gmp-pin.sh"
patch_file="$script_dir/gmp-6.3.0-fat-isa.patch"

prefix=$1
fat=1
compiler=gcc
m4_path=$(command -v m4 || true)
cflags="-O3 -std=gnu17"
cxxflags="-O3 -std=gnu++17"
library_args=(--disable-shared --enable-static --with-pic)

# On x86_64, --build names a baseline CPU. Otherwise configure defines
# HAVE_HOST_CPU_<build machine>, and longlong.h then uses instructions such as
# mulx in the C code, which older CPUs do not have. --enable-fat does not undo that.
case "$(uname -s)-$(uname -m)" in
  UCRT64*-x86_64 | MINGW*-x86_64 | MSYS*-x86_64)
    m4_path=/usr/bin/m4.exe
    prefix=$(cygpath -u "$prefix")
    compiler=x86_64-w64-mingw32-gcc
    platform_args=(--build=x86_64-pc-msys --host=x86_64-w64-mingw32)
    # Take fprintf from libmingwex.a. MSVC's C runtime has it only inline, or in
    # a library that every program linking libgmp.a would have to add.
    cflags="$cflags -D__USE_MINGW_ANSI_STDIO=1"
    ;;
  Linux-x86_64)
    platform_args=(--build=x86_64-pc-linux-gnu)
    # Some distributions' GCC targets newer CPUs by default, such as Ubuntu's
    # amd64v3 variant, which GitHub's ubuntu-26.04 runners use.
    cflags="$cflags -march=x86-64"
    cxxflags="$cxxflags -march=x86-64"
    ;;
  Linux-aarch64)
    fat=0
    cflags=
    cxxflags=
    # Names no CPU, so that configure does not pick routines for the build machine.
    platform_args=(--build=aarch64-unknown-linux-gnu)
    ;;
  Darwin-x86_64)
    compiler=clang
    platform_args=("--build=x86_64-apple-darwin$(uname -r | cut -d. -f1)" CC=clang CXX=clang++)
    cflags="$GMP_CFLAGS -std=gnu17"
    library_args=(--enable-shared --enable-static --with-pic)
    export MACOSX_DEPLOYMENT_TARGET="$GMP_DEPLOYMENT_TARGET"
    ;;
  *)
    echo "Unsupported platform: $(uname -s) $(uname -m)" >&2
    exit 1
    ;;
esac

if [ ! -x "$m4_path" ]; then
  echo "GNU m4 was not found" >&2
  exit 1
fi
jobs=$(getconf _NPROCESSORS_ONLN)
echo "Building GMP $GMP_VERSION with $jobs jobs"

gmp_unpack_source
cd "$src_dir"
if [ "$fat" = 1 ]; then
  patch -p1 < "$patch_file"
  library_args+=(--enable-fat)
fi
# Without these, configure picks its own flags (ARM64).
if [ -n "$cflags" ]; then
  platform_args+=("CFLAGS=$cflags" "CXXFLAGS=$cxxflags")
fi

M4="$m4_path" ./configure \
  ${platform_args[@]+"${platform_args[@]}"} \
  --prefix="$prefix" \
  --enable-cxx \
  "${library_args[@]}"
make -j"$jobs"
make -j"$jobs" check
make install

for file in lib/libgmp.a lib/libgmpxx.a include/gmp.h include/gmpxx.h; do
  test -s "$prefix/$file"
done
if [ "$fat" = 1 ]; then
  "$script_dir/check-fat-gmp.sh" "$prefix"
fi

# License texts, for the packages that contain this GMP.
licenses="$prefix/share/licenses"
mkdir -p "$licenses/gmp"
cp COPYING COPYING.LESSERv3 COPYINGv2 COPYINGv3 "$licenses/gmp/"
if [ -n "${MINGW_PREFIX:-}" ]; then
  for runtime in libmingwex.a libgcc.a; do
    source_path=$("$compiler" -print-file-name="$runtime")
    test -s "$source_path"
    cp "$source_path" "$prefix/lib/$runtime"
  done
  mkdir -p "$licenses/mingw-w64" "$licenses/gcc"
  cp "$MINGW_PREFIX"/share/licenses/crt/COPYING* "$licenses/mingw-w64/"
  cp "$MINGW_PREFIX"/share/licenses/gcc/COPYING* "$licenses/gcc/"
fi

{
  printf 'gmp %s sha256 %s\n' "$GMP_VERSION" "$GMP_SHA256"
  printf 'fat=%s\nCFLAGS=%s\n' "$fat" "$cflags"
  printf 'compiler=%s\n' "$("$compiler" --version | head -n 1)"
} > "$prefix/share/chiavdf-gmp-build-info.txt"
cat "$prefix/share/chiavdf-gmp-build-info.txt"
echo "Built GMP $GMP_VERSION at $prefix"
