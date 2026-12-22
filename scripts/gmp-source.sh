#!/usr/bin/env bash
# shellcheck disable=SC2034  # the variables are used by the scripts that source this file
# The one GMP release that chiavdf builds from source, its macOS flags, and the
# function that downloads and unpacks it. Sourced by scripts/build-fat-gmp.sh and
# scripts/check-macos-gmp-build.sh.

GMP_VERSION=6.3.0
GMP_SHA256=be5c908a7a836c3a9bd9d62aa58563c5e9e7fef94c43a7f42dbc35bb6d02733c
# Every mirror serves the same tarball. The public GNU mirrors have failed
# intermittently, so try the Chia mirror first.
GMP_URLS=(
  "https://download.chia.net/vdf/gmp-${GMP_VERSION}.tar.lz"
  "https://ftp.gnu.org/gnu/gmp/gmp-${GMP_VERSION}.tar.lz"
  "https://gmplib.org/download/gmp/gmp-${GMP_VERSION}.tar.lz"
)

# macOS builds. Homebrew's bottle uses GMP's default two-limb division in
# mpn_hgcd2. The Lehmer loops in mpz_gcdext dominate class-group squaring and
# composition, and HGCD2_DIV2_METHOD=1 is markedly faster on Apple cores. No
# -mcpu flag: the arm64 bundle has to run on every Apple Silicon Mac, and
# -mcpu=apple-m1 measured no faster than plain -O3.
GMP_CFLAGS="-O3 -DHGCD2_DIV2_METHOD=1 -std=gnu17"
GMP_CXXFLAGS="-O3 -std=gnu++17"
# GMP 6.3.0's libtool links -flat_namespace when the deployment target is unset
# or 10.0-10.2. 11.0 is the first Apple Silicon release.
GMP_DEPLOYMENT_TARGET=11.0

gmp_build_info() {
  printf 'gmp %s sha256 %s\nfat=%s\nCFLAGS=%s\nCXXFLAGS=%s\n' "$GMP_VERSION" "$GMP_SHA256" "$1" "$2" "$3"
  [ -z "${4:-}" ] || printf 'MACOSX_DEPLOYMENT_TARGET=%s\n' "$4"
}

# The lines that identify the macOS arm64 release build. The build links its build
# info, which contains them, into the __TEXT,__chiavdf_gmp section; the check
# requires each of them exactly.
gmp_release_identity() {
  gmp_build_info 0 "$GMP_CFLAGS" "$GMP_CXXFLAGS" "$GMP_DEPLOYMENT_TARGET"
}

# Unpack the pinned source, and set build_dir and src_dir. This sets an EXIT trap
# in the script that calls it. Environment:
#   GMP_TARBALL     use this local tarball instead of downloading (hash still checked)
#   GMP_BUILD_DIR   build directory, kept afterwards (default: a temporary
#                   directory, removed when the script exits)
gmp_unpack_source() {
  local tarball url downloaded=false
  if [ -n "${GMP_BUILD_DIR:-}" ]; then
    build_dir=$GMP_BUILD_DIR
  else
    build_dir="$(mktemp -d "${TMPDIR:-/tmp}/chiavdf-gmp.XXXXXX")"
    trap 'rm -rf "$build_dir"' EXIT
  fi
  mkdir -p "$build_dir"
  build_dir="$(cd "$build_dir" && pwd)"
  # The macOS arm64 build passes a file in this directory through -Wl.
  case "$build_dir" in
    *,*)
      echo "Build directory path must not contain a comma: $build_dir" >&2
      exit 1
      ;;
  esac

  tarball="$build_dir/gmp-${GMP_VERSION}.tar.lz"
  if [ -n "${GMP_TARBALL:-}" ]; then
    if ! [ "$GMP_TARBALL" -ef "$tarball" ]; then
      cp "$GMP_TARBALL" "$tarball"
    fi
  else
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
  if [ "$(uname -s)" = Darwin ]; then
    echo "$GMP_SHA256  $tarball" | shasum -a 256 -c -
  else
    echo "$GMP_SHA256  $tarball" | sha256sum -c -
  fi

  src_dir="$build_dir/gmp-${GMP_VERSION}"
  rm -rf "$src_dir" # fresh tree, so patches apply on reruns
  tar -xf "$tarball" -C "$build_dir"
}
