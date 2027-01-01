#!/bin/sh
# Runs altpkg against fake package managers that only record their arguments.
# Usage: tests/run.sh path/to/altpkg

altpkg=$(realpath "$1") || exit 1
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
log=$work/log
export log
failed=0
count=0

mkdir "$work/bin" "$work/cwd"
cat > "$work/stub" <<'STUB'
#!/bin/sh
name=${0##*/}
case "$name $*" in
    "portageq get_repos /")
        if [ -e "$log.dropped" ]; then echo "gentoo guru"; else echo "gentoo guru x"; fi
        exit 0 ;;
    "eselect repository disable "*|"eselect repository remove "*) : > "$log.dropped" ;;
    "emerge --sync"*) [ -z "$HOOK" ] || echo updated >> "$EIX_DB" ;;  # like eix-postsync
    "eselect modules has repository") exit "${NO_MODULE:-0}" ;;
    "pacman -Qdtq") printf "$ORPHANS"; exit 0 ;;
    "pacman -Q aur") exit 0 ;;
    "pacman -Q "?*) exit 1 ;;
    "dpkg -S /bin/ls") [ -n "$MERGED" ] && exit 1 ;;
    "apt-cache search "*nope*) exit 0 ;;
    "portageq envvar PORTAGE_TMPDIR") echo "${TMPDIR_VAR-$FAKE}"; exit 0 ;;
    "portageq envvar PKGDIR") echo "$FAKE/binpkgs"; exit 0 ;;
    "pgrep "*) exit "${PGREP:-1}" ;;
    "eix --print EIX_CACHEFILE") echo "${EIX_DB:-/dev/null}"; exit 0 ;;
esac
line=$name
for arg in "$@"; do line="$line [$arg]"; done
# altpkg probes some queries with stderr on /dev/null; log only the visible run
[ /dev/stderr -ef /dev/null ] || echo "$ROOT$line" >> "$log"
case $name in
    apt) echo "Listing..."; [ -n "$NOTHING" ] || echo "a/stable" ;;
    apt-cache) echo "a - b" ;;
    yay) [ -n "$NOTHING" ] || printf 'extra/ab 1\n    not this\naur/a 2 (+1)\n    this one\n' ;;
esac
[ "$name" = "$FAIL" ] && exit "${FAIL_CODE:-1}"
exit 0
STUB
cat > "$work/bin/sudo" <<'STUB'
#!/bin/sh
ROOT="root:" exec "$@"
STUB
chmod +x "$work/stub" "$work/bin/sudo"
for tool in emerge eix eix-update equery eselect portageq apt apt-cache dpkg pacman pactree \
    apt-get paccache pgrep du find eclean-dist eclean-pkg eclean-kernel; do
    cp "$work/stub" "$work/bin/$tool"
done

R=root:
[ "$(id -u)" = 0 ] && R=

# expect <exit code> <expected log> <altpkg arguments...>
expect() {
    code=$1 wanted=$2
    shift 2
    count=$((count + 1))
    : > "$log"
    rm -f "$log.dropped"
    (cd "$work/cwd" && PATH=$work/bin exec "$altpkg" "$@") > "$work/out" 2>&1
    got_code=$?
    got=$(cat "$log")
    if [ "$got_code" != "$code" ] || [ "$got" != "$wanted" ]; then
        failed=$((failed + 1))
        printf 'FAIL: altpkg %s\n  expected (%s): %s\n  got      (%s): %s\n' \
            "$*" "$code" "$wanted" "$got_code" "$got"
        cat "$work/out"
    fi
}

# says <text>: the last run printed this text
says() {
    count=$((count + 1))
    grep -qF -- "$1" "$work/out" && return
    failed=$((failed + 1))
    echo "FAIL: output does not contain: $1"
    cat "$work/out"
}

without() { mkdir -p "$work/off"; for t in "$@"; do mv "$work/bin/$t" "$work/off/"; done; }
restore() { mv "$work"/off/* "$work/bin/"; }

nl='
'
sync_done="$nl${R}eix-update"

export ALTPKG_DISTRO=gentoo

# install
expect 0 "${R}emerge [--ask] [--verbose] [a/b] [>=c/d-1.0]" install a/b '>=c/d-1.0'
expect 0 "${R}emerge [--ask] [--verbose] [--getbinpkg] [a]" install -b a
expect 0 "${R}emerge [--ask] [--verbose] [--getbinpkg] [--usepkgonly] [a]" install --bin-only a
expect 0 "${R}emerge [--ask] [--verbose] [--getbinpkg=n] [--usepkg=n] [a]" install a -s
expect 0 "${R}emerge [--ask=n] [--verbose] [--oneshot] [a]" install -1y a
expect 0 "emerge [--pretend] [--verbose] [a]" install -p a
expect 0 "${R}emerge [--ask] [--verbose] [a] [--jobs=2] [-t]" install a -- --jobs=2 -t
expect 0 "${R}emerge [--ask] [--verbose] [foo; touch pwned]" install 'foo; touch pwned'
[ -e "$work/cwd/pwned" ] && { echo "FAIL: shell injection"; failed=$((failed + 1)); }
expect 1 "" install
expect 1 "" install --unmerge a
expect 1 "" install -i a
expect 1 "" install - a
expect 1 "" install ""

# remove, purge, upgrade, update
expect 0 "${R}emerge [--ask] [--verbose] [--depclean] [a] [b]" remove a b
expect 0 "emerge [--pretend] [--verbose] [--depclean] [a]" remove -p a
expect 1 "" remove
expect 0 "${R}emerge [--ask] [--verbose] [--depclean] [a]$nl${R}emerge [--ask] [--verbose] [--depclean]" purge a
expect 0 "${R}emerge [--ask] [--verbose] [--depclean]" purge
expect 0 "${R}emerge [--ask] [--verbose] [--update] [--deep] [--newuse] [@world]" upgrade
expect 1 "" upgrade a
expect 0 "${R}emerge [--sync]$sync_done" update

# exit codes
export FAIL=emerge FAIL_CODE=7
expect 7 "${R}emerge [--ask] [--verbose] [a]" install a
expect 7 "${R}emerge [--ask] [--verbose] [--depclean] [a]" purge a
expect 7 "${R}emerge [--sync]" update
FAIL_CODE=130 expect 130 "${R}emerge [--ask] [--verbose] [a]" install a
says "Install interrupted"
FAIL_CODE=255 expect 255 "${R}emerge [--ask] [--verbose] [a]" install a
says "Install failed (exit code 255)"
unset FAIL FAIL_CODE

# a Portage hook may have updated the eix database already
HOOK=1 EIX_DB=$work/eix.db expect 0 "${R}emerge [--sync]" update  # creates it
HOOK=1 EIX_DB=$work/eix.db expect 0 "${R}emerge [--sync]" update  # changes it
HOOK=1 EIX_DB=$work/eix.db expect 0 "${R}emerge [--sync] [x]" overlay sync x
EIX_DB=$work/eix.db expect 0 "${R}emerge [--sync]$sync_done" update
EIX_DB=$work/missing.db expect 0 "${R}emerge [--sync]$sync_done" update

# search and queries
expect 0 "eix [a]" search a
expect 0 "eix [-I] [-e] [-s] [-S] [a]" search -ide a
expect 1 "" search a b
expect 0 "eix [-v] [-e] [a]" info a
expect 0 "eix [-I] [-c]" list
expect 0 "equery [files] [a]" files a
expect 0 "equery [belongs] [/bin/sh]" owner /bin/sh
expect 0 "equery [depends] [a]" depends a
FAIL=eix expect 1 "eix [a]" search a
FAIL=eix EIX_DB=/nonexistent expect 1 "eix [a]" search a
says "altpkg update"

# overlays
expect 0 "eselect [repository] [list] [-i]" overlay
expect 0 "eselect [repository] [list]" overlay list -a
expect 0 "${R}eselect [repository] [enable] [x] [y]$nl${R}emerge [--sync] [x] [y]$sync_done" overlay enable x y
expect 0 "${R}eselect [repository] [add] [x] [git] [https://e.org/x]$nl${R}emerge [--sync] [x]$sync_done" \
    overlay add x git https://e.org/x
expect 0 "${R}eselect [repository] [disable] [x]$sync_done" overlay disable x
expect 0 "${R}eselect [repository] [remove] [-f] [x]$sync_done" overlay remove -f x
expect 1 "${R}eselect [repository] [remove] [guru]$sync_done" overlay remove guru
says "still enabled"
expect 1 "" overlay remove gur
says "'gur' is not enabled"
expect 1 "" overlay disable x typo
expect 0 "${R}emerge [--sync] [x]$sync_done" overlay sync x
expect 0 "${R}emerge [--sync]$sync_done" overlay sync
expect 1 "" overlay enable 12
expect 1 "" overlay enable
expect 1 "" overlay add x git
expect 1 "" overlay nope
NO_MODULE=1 expect 1 "" overlay list
says "app-eselect/eselect-repository"

# clean: du and find are fake too, nothing is ever deleted
export FAKE=$work/fake
mkdir -p "$FAKE/portage" "$FAKE/binpkgs"
preview="du [-sh] [$FAKE/portage/]${nl}eclean-dist [--deep] [--pretend]${nl}eclean-pkg [--deep] [--pretend]"
cleaned="${R}find [$FAKE/portage/] [-xdev] [-mindepth] [1] [-delete]$nl${R}eclean-dist [--deep]$nl${R}eclean-pkg [--deep]"
expect 0 "$preview" clean -p
PGREP=0 expect 0 "$preview" clean -p
expect 0 "$preview$nl${R}eclean-kernel [--num] [2] [--pretend]" clean -pk
expect 0 "$cleaned" clean -y
expect 0 "$cleaned$nl${R}eclean-kernel [--num] [2]" clean -y --kernels
expect 1 "$preview" clean < /dev/null
says "Nothing was deleted"
echo n > "$work/no"; echo y > "$work/yes"; echo > "$work/enter"
expect 1 "$preview" clean < "$work/no"
expect 1 "$preview" clean < "$work/enter"
expect 0 "$preview$nl$cleaned" clean < "$work/yes"
PGREP=0 expect 1 "" clean -y
says "emerge is running"
PGREP=0 expect 1 "" clean < "$work/yes"
PGREP=3 expect 1 "" clean -y
TMPDIR_VAR= expect 1 "" clean -y
TMPDIR_VAR=relative expect 1 "" clean -y
FAIL=eclean-dist expect 1 "du [-sh] [$FAKE/portage/]${nl}eclean-dist [--deep] [--pretend]" clean < "$work/yes"
rmdir "$FAKE/portage" "$FAKE/binpkgs"
expect 0 "${R}eclean-dist [--deep]" clean -y
expect 1 "" clean a
without eclean-dist eclean-kernel
expect 1 "" clean -y
says "app-portage/gentoolkit"
restore
without eclean-kernel
expect 1 "" clean -yk
says "app-admin/eclean-kernel"
restore

# missing optional tools
without eix eix-update equery
expect 0 "emerge [--search] [a]" search a
expect 0 "emerge [--searchdesc] [a]" search -d a
expect 1 "" search -i a
says "app-portage/eix"
expect 1 "" files a
says "app-portage/gentoolkit"
expect 0 "${R}emerge [--sync]" update
restore
without eix
expect 0 "equery [meta] [a]" info a
expect 0 "equery [list] [*]" list
restore
if [ -n "$R" ]; then
    without sudo
    expect 1 "" install a
    says "neither 'sudo' nor 'doas'"
    expect 0 "eix [a]" search a
    restore
fi

# Debian
export ALTPKG_DISTRO=debian
expect 0 "${R}apt [install] [a] [b]" install a b
expect 0 "${R}apt [install] [-y] [--mark-auto] [a]" install -y1 a
expect 0 "apt [install] [--simulate] [a]" install -p a
expect 0 "${R}apt [install] [a] [--no-install-recommends]" install a -- --no-install-recommends
expect 0 "${R}apt [remove] [a]" remove a
expect 0 "${R}apt [purge] [--autoremove] [a]" purge a
expect 0 "${R}apt [autoremove] [--purge]" purge
expect 0 "${R}apt [update]" update
expect 0 "${R}apt [upgrade] [-y]" upgrade -y
expect 0 "apt-cache [search] [a]" search a
expect 0 "apt-cache [search] [a]" search -d a
expect 0 'apt-cache [search] [--names-only] [^g\+\+$]' search -e g++
expect 0 "apt [list] [--installed] [*a*]" search -i a
expect 0 "apt [list] [--installed] [a]" search -ie a
expect 1 "" search -id a
expect 1 "" search nope
says "No matches found"
NOTHING=1 expect 1 "" search -i a
expect 0 "apt [show] [a]" info a
expect 0 "apt [list] [--installed]" list
expect 0 "dpkg [-L] [a]" files a
expect 0 "dpkg [-S] [/bin/ls]" owner /bin/ls
MERGED=1 expect 0 "dpkg [-S] [/usr/bin/ls]" owner /bin/ls
expect 0 "apt-cache [rdepends] [--installed] [a]" depends a
expect 0 "apt-get [clean] [--simulate]" clean -p
expect 0 "${R}apt-get [clean]" clean -y
expect 1 "apt-get [clean] [--simulate]" clean < "$work/no"
expect 1 "" clean -k
says "only supported on Gentoo"
expect 1 "" overlay list
says "only supported on Gentoo"
expect 1 "" install -b a
says "only supported on Gentoo"
FAIL=apt FAIL_CODE=100 expect 100 "${R}apt [install] [a]" install a

# Arch
export ALTPKG_DISTRO=arch
expect 0 "${R}pacman [-S] [a]" install a
expect 0 "${R}pacman [-S] [--noconfirm] [--asdeps] [a]" install -y1 a
expect 0 "pacman [-S] [--print] [--print-format] [%n %v] [a]" install -p a
expect 0 "${R}pacman [-R] [a]" remove a
expect 0 "${R}pacman [-Rns] [a]" purge a
expect 0 "pacman [-Rs] [--print] [--print-format] [%n %v] [a]" purge -p a
ORPHANS='x\ny\n' expect 0 "${R}pacman [-Rns] [x] [y]" purge
ORPHANS= expect 0 "" purge
says "No orphaned packages"
expect 0 "${R}pacman [-Sy]" update
says "altpkg upgrade"
expect 0 "${R}pacman [-Syu]" upgrade
expect 0 "pacman [-Su] [--print] [--print-format] [%n %v]" upgrade -p
expect 0 "pacman [-Ss] [a]" search a
expect 0 'pacman [-Ss] [^g\+\+$]' search -e g++
expect 0 "pacman [-Qs] [a]" search -i a
expect 0 "pacman [-Si] [a]" info a
expect 0 "pacman [-Qi] [aur]" info aur
expect 0 "pacman [-Q]" list
expect 0 "pacman [-Ql] [a]" files a
expect 0 "pacman [-Qo] [/bin/ls]" owner /bin/ls
expect 0 "pactree [--reverse] [--depth] [1] [a]" depends a
expect 0 "paccache [-d]${nl}paccache [-d] [-u] [-k0]" clean -p
expect 0 "${R}paccache [-r]$nl${R}paccache [-r] [-u] [-k0]" clean -y
without paccache
expect 1 "" clean -y
says "pacman-contrib"
restore
without pactree
expect 1 "" depends a
says "altpkg install pacman-contrib"
restore
cp "$work/stub" "$work/bin/yay"
if [ -n "$R" ]; then
    expect 0 "yay [-S] [a]" install a
    expect 0 "yay [-Syu]" upgrade
    expect 0 "yay [-Ss] [a]" search a
    NOTHING=1 expect 1 "" search a
    says "No matches found"
    expect 0 "" search -e a
    says "this one"
    grep -q "not this" "$work/out" && { echo "FAIL: inexact match"; failed=$((failed + 1)); }
    expect 1 "" search -e b
else
    expect 0 "pacman [-S] [a]" install a
fi

export ALTPKG_DISTRO=other
expect 1 "" update
expect 0 "" help
expect 0 "" --version
says "altpkg "
expect 1 ""

echo "$count checks, $failed failed"
[ "$failed" = 0 ]
