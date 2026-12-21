#!/usr/bin/env bash
# Build the pinned GMP that selects its assembly routines from the CPU it runs
# on (--enable-fat plus scripts/gmp-6.3.0-fat-isa.patch). x86_64 only: GMP has
# no fat build for ARM64.
#
# Windows (MSYS2 MINGW64 shell), static: linked into the wheels, the timelord,
# the C libraries and the Rust crate. The MinGW runtime archives it needs are
# copied next to libgmp.a.
# Linux, static: linked into the timelord. The wheels build their own copy in
# pyproject.toml, because auditwheel bundles a shared libgmp.
# macOS Intel, shared and static: built once with PREFIX=/opt/macos-x86_64-deps
# for the prebuilt package that .github/actions/install-macos-intel-deps
# downloads.
set -euo pipefail

if [ "$#" -ne 1 ]; then
  echo "Usage: $0 PREFIX" >&2
  exit 2
fi

script_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
patch_file="$script_dir/gmp-6.3.0-fat-isa.patch"
version=6.3.0
sha256=be5c908a7a836c3a9bd9d62aa58563c5e9e7fef94c43a7f42dbc35bb6d02733c
prefix=$1
build_root="${RUNNER_TEMP:-${TMPDIR:-/tmp}}/chiavdf-gmp-build"
cflags="-O3 -std=gnu17"
sha256_check=(sha256sum --check --status)
library=lib/libgmp.a
library_args=(--disable-shared --enable-static)
windows=0

case "$(uname -s)-$(uname -m)" in
  MINGW*-x86_64 | MSYS*-x86_64)
    windows=1
    m4_path=/usr/bin/m4.exe
    prefix=$(cygpath -u "$prefix")
    build_root=$(cygpath -u "$build_root")
    configure_args=(--build=x86_64-pc-msys --host=x86_64-w64-mingw32)
    ;;
  Linux-x86_64)
    m4_path=$(command -v m4 || true)
    # The baseline x86-64 build triplet keeps configure from tuning the C code
    # for the build machine.
    configure_args=(--build=x86_64-pc-linux-gnu --with-pic)
    ;;
  Darwin-x86_64)
    m4_path=$(command -v m4 || true)
    configure_args=("--build=x86_64-apple-darwin$(uname -r | cut -d. -f1)" --with-pic CC=clang CXX=clang++)
    sha256_check=(shasum -a 256 -c -s)  # macOS has a different sha256sum
    library=lib/libgmp.dylib
    library_args=(--enable-shared --enable-static)
    # Same division method and minimum macOS as scripts/macos-gmp-release.sh.
    cflags="$cflags -DHGCD2_DIV2_METHOD=1"
    export MACOSX_DEPLOYMENT_TARGET=11.0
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
"$m4_path" --version

jobs=$(getconf _NPROCESSORS_ONLN)

mkdir -p "$build_root"
cd "$build_root"

curl --fail --silent --show-error --location --retry 3 \
  "https://download.chia.net/vdf/gmp-${version}.tar.lz" \
  -o "gmp-${version}.tar.lz"
echo "$sha256  gmp-${version}.tar.lz" | "${sha256_check[@]}"
rm -rf "gmp-${version}"  # fresh tree, so the patch below applies on reruns
tar -xf "gmp-${version}.tar.lz"
cd "gmp-${version}"
patch -p1 < "$patch_file"

M4="$m4_path" CFLAGS="$cflags" CXXFLAGS="-O3 -std=gnu++17" ./configure \
  "${configure_args[@]}" \
  --prefix="$prefix" \
  --enable-fat \
  "${library_args[@]}" \
  --enable-cxx
make -j"$jobs"
make -j"$jobs" check
make install

for file in "$library" "${library/libgmp./libgmpxx.}" include/gmp.h include/gmpxx.h; do
  test -s "$prefix/$file"
done
# A build without the run-time dispatcher would still pass every test above.
nm "$prefix/$library" 2>/dev/null | grep -c '__gmpn_cpuvec_init' >/dev/null || {
  echo "GMP was built without run-time CPU selection" >&2
  exit 1
}

if [ "$windows" = 1 ]; then
  for runtime in libmingwex.a libgcc.a; do
    source_path=$(x86_64-w64-mingw32-gcc -print-file-name="$runtime")
    test -s "$source_path"
    cp "$source_path" "$prefix/lib/$runtime"
  done
fi
echo "Built GMP ${version} with run-time CPU selection at $prefix"
