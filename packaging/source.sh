#!/bin/sh
# Creates dist/altpkg-<version>.tar.gz from the current commit.
set -e
cd "$(dirname "$0")/.."
version=$(sed -n 's/^#define VERSION "\(.*\)"$/\1/p' altpkg.c)
[ -n "$version" ]
mkdir -p dist
git archive --prefix="altpkg-$version/" HEAD | gzip -9n > "dist/altpkg-$version.tar.gz"
echo "dist/altpkg-$version.tar.gz"
