#!/usr/bin/env bash
# Build GMP for macOS from the pinned tarball, as defined in
# scripts/macos-gmp-release.sh (version, tarball hash and flags). The DIV2
# method is a compile-time choice, so the release builds GMP from the pinned
# upstream tarball.
#
# By default this builds shared dylibs for the macOS arm64 release bundle.
# Set GMP_BUILD_STATIC=1 to build a PIC static archive instead (used by the
# Intel Rust CI job so test binaries do not depend on a MacPorts dylib).
#
# Every shared dylib this links carries a __TEXT,__chiavdf_gmp section with the
# release identity lines. install_name_tool and codesign keep it, so
# scripts/check-macos-gmp-build.sh can confirm which GMP a bundle ships.
set -euo pipefail

# shellcheck source=scripts/macos-gmp-release.sh
source "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/macos-gmp-release.sh"

# Every mirror serves the same tarball whose hash is pinned in
# scripts/macos-gmp-release.sh. The public GNU mirrors have failed
# intermittently, so try the Chia mirror first. GMP_TARBALL covers local
# builds.
GMP_URLS=(
  "https://download.chia.net/vdf/gmp-${GMP_VERSION}.tar.lz"
  "https://ftp.gnu.org/gnu/gmp/gmp-${GMP_VERSION}.tar.lz"
  "https://gmplib.org/download/gmp/gmp-${GMP_VERSION}.tar.lz"
)

usage() {
  cat >&2 <<'EOF'
Usage: scripts/build-macos-gmp.sh PREFIX

Builds, checks (make check), and installs GMP into the absolute PREFIX.

Environment:
  GMP_TARBALL      use this local gmp tarball instead of downloading (hash still checked)
  GMP_BUILD_DIR    build directory, kept afterwards (default: a temporary
                   directory, removed when the script exits); must not
                   contain a comma
  GMP_BUILD_JOBS   make -j value (default: hw.ncpu)
  GMP_BUILD_STATIC build static PIC libraries instead of shared dylibs
                   (default: 0)
  GMP_BUILD_CXX    build the C++ (gmpxx) library too (default: 1)
  GMP_BUILD_CHECK  run make check (default: 1)
EOF
}

if [ "$#" -ne 1 ]; then
  usage
  exit 1
fi
prefix=$1
case "$prefix" in
  /*) ;;
  *)
    echo "PREFIX must be absolute: $prefix" >&2
    exit 1
    ;;
esac
if [ "$(uname -s)" != Darwin ]; then
  echo "This GMP build is for macOS only." >&2
  exit 1
fi
case "$(uname -m)" in
  arm64) gmp_host_arch=aarch64 ;;
  x86_64) gmp_host_arch=x86_64 ;;
  *)
    echo "Unsupported macOS architecture: $(uname -m)" >&2
    exit 1
    ;;
esac
build_static=${GMP_BUILD_STATIC:-0}
build_cxx=${GMP_BUILD_CXX:-1}
run_check=${GMP_BUILD_CHECK:-1}
for setting in "$build_static" "$build_cxx" "$run_check"; do
  case "$setting" in
    0|1) ;;
    *)
      echo "GMP_BUILD_STATIC, GMP_BUILD_CXX and GMP_BUILD_CHECK must be 0 or 1" >&2
      exit 1
      ;;
  esac
done

jobs=${GMP_BUILD_JOBS:-$(sysctl -n hw.ncpu)}
if [ -n "${GMP_BUILD_DIR:-}" ]; then
  build_dir=$GMP_BUILD_DIR
else
  build_dir="$(mktemp -d "${TMPDIR:-/tmp}/chiavdf-gmp.XXXXXX")"
  trap 'rm -rf "$build_dir"' EXIT
fi
mkdir -p "$build_dir"
build_dir="$(cd "$build_dir" && pwd)"
case "$build_dir" in
  *,*)
    echo "Build directory path must not contain a comma: $build_dir" >&2
    exit 1
    ;;
esac
tarball="$build_dir/gmp-${GMP_VERSION}.tar.lz"

if [ -n "${GMP_TARBALL:-}" ]; then
  if [ "$GMP_TARBALL" -ef "$tarball" ]; then
    :
  else
    cp "$GMP_TARBALL" "$tarball"
  fi
else
  downloaded=false
  for url in "${GMP_URLS[@]}"; do
    if curl --fail --silent --show-error --location --retry 3 "$url" -o "$tarball"; then
      downloaded=true
      break
    fi
    echo "Download failed: $url" >&2
  done
  if [ "$downloaded" != true ]; then
    echo "Could not download gmp-${GMP_VERSION}.tar.lz" >&2
    exit 1
  fi
fi
echo "$GMP_SHA256  $tarball" | shasum -a 256 -c -

src_dir="$build_dir/gmp-${GMP_VERSION}"
rm -rf "$src_dir"
tar -xf "$tarball" -C "$build_dir"

build_info="$build_dir/chiavdf-gmp-build-info.txt"
{
  gmp_release_identity
  printf 'compiler=%s\n' "$(clang --version | head -n 1)"
} > "$build_info"

export MACOSX_DEPLOYMENT_TARGET="$GMP_DEPLOYMENT_TARGET"
cd "$src_dir"
if [ "$build_static" = 1 ]; then
  library_args=(--enable-static --disable-shared)
else
  library_args=(--disable-static)
fi
cxx_args=()
if [ "$build_cxx" = 1 ]; then
  cxx_args=(--enable-cxx)
fi
# --build matches Homebrew's formula: generic aarch64 mpn code, no host probe.
./configure \
  --prefix="$prefix" \
  --build="${gmp_host_arch}-apple-darwin$(uname -r | cut -d. -f1)" \
  "${cxx_args[@]}" \
  "${library_args[@]}" \
  --with-pic \
  CC=clang CXX=clang++ \
  CFLAGS="$GMP_CFLAGS" \
  CXXFLAGS="$GMP_CXXFLAGS" \
  LDFLAGS="-Wl,-sectcreate,__TEXT,__chiavdf_gmp,$build_info"
make -j "$jobs"
if [ "$run_check" = 1 ]; then
  make -j "$jobs" check
fi
make install

if [ "$build_static" = 1 ]; then
  printf 'GMP %s (%s) static libraries installed at %s\n' "$GMP_VERSION" "$GMP_CFLAGS" "$prefix"
else
  printf 'GMP %s (%s) installed at %s\n' "$GMP_VERSION" "$GMP_CFLAGS" "$prefix"
fi
