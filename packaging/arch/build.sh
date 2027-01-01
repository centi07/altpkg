#!/bin/bash
# Builds the Arch package and a ready to use PKGBUILD. Run as root in a
# throwaway Arch container with base-devel: it creates a user for makepkg.
# Usage: build.sh altpkg-<version>.tar.gz <output directory>
set -e
tarball=$(realpath "$1")
out=$(realpath "$2")
here=$(dirname "$(realpath "$0")")
version=$(basename "$tarball" .tar.gz)
version=${version#altpkg-}
sum=$(sha256sum "$tarball" | cut -d' ' -f1)

id altpkg-build > /dev/null 2>&1 || useradd --system altpkg-build
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
sed "1d; s/@VERSION@/$version/; s/@SHA256@/$sum/" "$here/PKGBUILD" > "$work/PKGBUILD"
cp "$tarball" "$work/"  # makepkg uses it instead of downloading
chown -R altpkg-build "$work"
cd "$work"
runuser -u altpkg-build -- env HOME="$work" PKGEXT=.pkg.tar.zst makepkg
install -m644 PKGBUILD altpkg-"$version"-*.pkg.tar.zst "$out/"
