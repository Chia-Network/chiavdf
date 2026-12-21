#!/usr/bin/env bash
# Print the Depends line for the .deb staged in ROOT: the packages, and their
# lowest versions, that provide the shared libraries its files link.
set -euo pipefail

if [ "$#" -ne 1 ]; then
  echo "Usage: scripts/deb-depends.sh ROOT" >&2
  exit 2
fi
root=$(cd "$1" && pwd)

# dpkg-shlibdeps reads debian/control in the current directory.
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/debian"
printf 'Source: chiavdf\n\nPackage: chiavdf\nArchitecture: any\n' > "$work/debian/control"
cd "$work"

# --ignore-missing-info: libft4222.so is in this package itself.
depends=$(dpkg-shlibdeps -O --ignore-missing-info -l"$root/usr/lib" "$root"/usr/bin/* "$root"/usr/lib/*.so)
depends=${depends#shlibs:Depends=}
if [ -z "$depends" ]; then
  echo "dpkg-shlibdeps found no dependencies" >&2
  exit 1
fi
echo "$depends"
