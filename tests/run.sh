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
    "portageq get_repos /") echo "${REPOS:-gentoo guru}"; exit 0 ;;
    "eselect modules has repository") exit "${NO_MODULE:-0}" ;;
    "eix --print EIX_CACHEFILE") echo "${EIX_DB:-/dev/null}"; exit 0 ;;
esac
line=$name
for arg in "$@"; do line="$line [$arg]"; done
echo "$ROOT$line" >> "$log"
[ "$name" = "$FAIL" ] && exit "${FAIL_CODE:-1}"
exit 0
STUB
cat > "$work/bin/sudo" <<'STUB'
#!/bin/sh
ROOT="root:" exec "$@"
STUB
chmod +x "$work/stub" "$work/bin/sudo"
for tool in emerge eix eix-update equery eselect portageq apt apt-cache pacman; do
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
unset FAIL FAIL_CODE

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
expect 0 "${R}eselect [repository] [remove] [gur]$sync_done" overlay remove gur
expect 0 "${R}emerge [--sync] [x]$sync_done" overlay sync x
expect 0 "${R}emerge [--sync]$sync_done" overlay sync
expect 1 "" overlay enable 12
expect 1 "" overlay enable
expect 1 "" overlay add x git
expect 1 "" overlay nope
NO_MODULE=1 expect 1 "" overlay list
says "app-eselect/eselect-repository"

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

# Debian and Arch
export ALTPKG_DISTRO=debian
expect 0 "${R}apt [install] [-y] [a] [b]" install a b
expect 0 "${R}apt [purge] [-y] [a]" purge a
expect 1 "" purge
expect 0 "${R}apt [update]" update
expect 0 "${R}apt [upgrade] [-y]" upgrade
expect 0 "apt-cache [search] [a]" search a
expect 1 "" info a
says "only supported on Gentoo"
expect 1 "" overlay list
expect 1 "" install -b a

export ALTPKG_DISTRO=arch
expect 0 "${R}pacman [-S] [a]" install a
expect 0 "${R}pacman [-Rns] [a]" purge a
expect 0 "pacman [-Ss] [a]" search a
cp "$work/stub" "$work/bin/yay"
expect 0 "yay [-Syu]" upgrade

export ALTPKG_DISTRO=other
expect 1 "" update
expect 0 "" help
expect 1 ""

echo "$count checks, $failed failed"
[ "$failed" = 0 ]
