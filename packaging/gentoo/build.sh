#!/bin/sh
# Packs an overlay with the ebuild and its Manifest. Works on any distribution.
# Usage: build.sh altpkg-<version>.tar.gz <output directory>
set -e
tarball=$(realpath "$1")
out=$(realpath "$2")
here=$(dirname "$(realpath "$0")")
name=$(basename "$tarball")
version=${name#altpkg-}
version=${version%.tar.gz}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

pkg=$work/altpkg/app-portage/altpkg
mkdir -p "$pkg" "$work/altpkg/metadata" "$work/altpkg/profiles"
printf 'masters = gentoo\nthin-manifests = true\nsign-manifests = false\n' > "$work/altpkg/metadata/layout.conf"
echo altpkg > "$work/altpkg/profiles/repo_name"
cp "$here/altpkg.ebuild" "$pkg/altpkg-$version.ebuild"
cat > "$pkg/metadata.xml" <<'XML'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE pkgmetadata SYSTEM "https://www.gentoo.org/dtd/metadata.dtd">
<pkgmetadata>
	<!-- maintainer-needed -->
	<upstream>
		<remote-id type="github">centi07/altpkg</remote-id>
	</upstream>
</pkgmetadata>
XML
echo "DIST $name $(stat -c %s "$tarball")" \
    "BLAKE2B $(b2sum "$tarball" | cut -d' ' -f1)" \
    "SHA512 $(sha512sum "$tarball" | cut -d' ' -f1)" > "$pkg/Manifest"
tar -C "$work" --owner=0 --group=0 --sort=name -czf "$out/altpkg-$version-gentoo-overlay.tar.gz" altpkg
