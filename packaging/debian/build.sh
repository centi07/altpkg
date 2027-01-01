#!/bin/sh
# Builds a .deb. Run on the oldest Debian to support, as its libc becomes the
# minimum. Needs gcc, make and dpkg-dev.
# Usage: build.sh altpkg-<version>.tar.gz <output directory>
set -e
tarball=$(realpath "$1")
out=$(realpath "$2")
version=$(basename "$tarball" .tar.gz)
version=${version#altpkg-}
arch=$(dpkg --print-architecture)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

tar xf "$tarball"
cd "altpkg-$version"
make CFLAGS="$(dpkg-buildflags --get CFLAGS)" CPPFLAGS="$(dpkg-buildflags --get CPPFLAGS)" \
    LDFLAGS="$(dpkg-buildflags --get LDFLAGS)"
make check

root=$work/root
make install DESTDIR="$root"
strip "$root/usr/bin/altpkg"
install -Dm644 LICENSE "$root/usr/share/doc/altpkg/copyright"
install -Dm644 README.md "$root/usr/share/doc/altpkg/README.md"

# dpkg-shlibdeps only works next to a debian/control
mkdir -p debian "$root/DEBIAN"
printf 'Source: altpkg\n\nPackage: altpkg\nArchitecture: any\n' > debian/control
depends=$(dpkg-shlibdeps -O "$root/usr/bin/altpkg" | sed -n 's/^shlibs:Depends=//p')
[ -n "$depends" ]
cat > "$root/DEBIAN/control" <<CONTROL
Package: altpkg
Version: $version
Architecture: $arch
Maintainer: centi07 <centi07@users.noreply.github.com>
Depends: $depends, apt
Recommends: sudo | opendoas
Installed-Size: $(du -sk "$root/usr" | cut -f1)
Section: admin
Priority: optional
Homepage: https://github.com/centi07/altpkg
Description: universal package manager wrapper
 One set of commands to install, remove, search and query packages
 on Debian/Ubuntu, Arch Linux and Gentoo.
CONTROL
echo /etc/altpkg/altpkg.conf > "$root/DEBIAN/conffiles"
dpkg-deb --root-owner-group -Zxz --build "$root" "$out/altpkg_${version}_$arch.deb"
