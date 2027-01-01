#!/bin/sh
# Runs altpkg against fake package managers that only record their arguments.
# Usage: tests/run.sh path/to/altpkg

altpkg=$(realpath "$1") || exit 1
here=$(dirname "$(realpath "$0")")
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
    "emerge --ask --verbose --depclean gone/x") /bin/rm "$GONE" ;;  # altpkg removes itself
    "emerge --sync"*) [ -z "$HOOK" ] || echo updated >> "$EIX_DB" ;;  # like eix-postsync
    "eselect modules has repository") exit "${NO_MODULE:-0}" ;;
    "pacman -Qdtq") printf "$ORPHANS"; exit 0 ;;
    "pacman -Q aur") exit 0 ;;
    "pacman -Q "?*) exit 1 ;;
    "dpkg -S /bin/ls") [ -n "$MERGED" ] && exit 1 ;;
    "apt-cache search "*nope*) exit 0 ;;
    "portageq envvar FEATURES EMERGE_DEFAULT_OPTS PKGDIR") printf '%s\n' "${FEATURES_VAR-x getbinpkg}" "$OPTS_VAR" /nonexistent; exit 0 ;;
    "eselect repository list"*) [ -z "$JSON" ] || {
        printf 'Available repositories:\n  [1]   one * (https://one.org/a_(b))\n  [27]  two (https://two.org)\n'
        printf '  [155] mine @\n  [156] moved # (https://m.org)\n'; } ;;
    "glsa-check --nocolor --emergelike --pretend affected") printf '%s\n' "$ADVICE" ;;
    "portageq envvar PORTAGE_TMPDIR") echo "${TMPDIR_VAR-$FAKE}"; exit 0 ;;
    "portageq envvar PKGDIR") echo "$FAKE/binpkgs"; exit 0 ;;
    "emerge --pretend --color=n --nospinner --update --deep --newuse @world")
        [ -z "$PLANS" ] || echo x >> "$PLANS"
        [ -z "$DURING" ] || /bin/touch "$DURING"
        [ -z "$HANG" ] || { echo $$ > "$HANG"; exec /bin/sleep 30; }
        printf '%s\n' "" "These are the packages that would be merged, in order:" "" "$PLAN"
        exit "${PLAN_CODE:-0}" ;;
    "emerge --pretend --color=n --nospinner --update --oneshot "*)
        [ -z "$PLANS" ] || echo x >> "$PLANS"
        printf '%s\n' "These are the packages that would be merged, in order:"
        printf '%s\n' "$HOLD" >&2; exit 0 ;;
    "portageq repositories_configuration /") [ -z "$NO_REPOS" ] || exit 1
        printf '[DEFAULT]\nmain-repo = gentoo\n\n[gentoo]\nauto-sync = yes\nlocation = /repos/gentoo\n\n[x]\nlocation = /repos/x\n\n[mine]\nlocation = /repos/mine\n\n[moved]\nlocation = /repos/moved\n'; exit 0 ;;
    "portageq envvar ARCH") echo "${ARCH_VAR-amd64}"; exit 0 ;;
    "portageq envvar EMERGE_DEFAULT_OPTS") printf '%s\n' "$OPTS_VAR"; exit 0 ;;
    "emerge --pretend --verbose --color=n --nospinner --autounmask=y --autounmask-write=n --autounmask-backtrack=y --oneshot "*)
        printf '%s\n' "${EMERGE_DEFAULT_OPTS-unset}" > "$log.opts"
        printf '%s\n' "$NEEDS"; [ -z "$EMERGE_FAILS" ]; exit $? ;;
    "emerge --pretend --verbose --color=n --nospinner --oneshot "*)  # the trial
        trial=$PORTAGE_CONFIGROOT/etc/portage
        printf '%s\n' "${EMERGE_DEFAULT_OPTS-unset}" > "$log.opts"
        for file in "$trial"/* "$trial"/package.use/*; do echo "${file#"$trial"/}"; done > "$log.trial"
        cat "$trial/package.use/zzzz-altpkg" >> "$log.trial"
        if [ -n "$HINT" ]; then
            case $(cat "$trial/package.use/zzzz-altpkg") in
                *" $HINT"*) ;;
                *) printf '%s\n' 'emerge: there are no ebuilds built with USE flags to satisfy "h/int[x]".' \
                    "- h/int-1.2::gentoo (Change USE: +$HINT)" "- h/other-1::gentoo (Change USE: -no)"; exit 1 ;;
            esac
        fi
        [ -z "$PROBLEM" ] || { printf '%s\n' "$PROBLEM"; exit 1; }
        printf '%s\n' "${MERGES-$NEEDS}"; exit 0 ;;
    "emerge --pretend --verbose --color=n --nospinner "*" planned") printf '%s\n' "$MERGES" ;;
    "emerge --pretend --verbose --color=n --nospinner planned") printf '%s\n' "$MERGES" ;;
    "portageq envvar CONFIG_PROTECT") printf '%s\n' "${PROTECT-/etc /usr/share/nope}"; exit 0 ;;
    "find "*._cfg*) exec "$(PATH=/usr/bin:/bin command -v find)" "$@" ;;
    "pacdiff --output") printf '/etc/b.conf.pacnew\n/etc/a.pacsave\n'; exit 0 ;;
    "emerge --pretend --color=n --nospinner --getbinpkg --update --deep --newuse @world")
        echo "[binary     U  ] a/b-2 [1]"; exit 0 ;;
    "eix --nocolor --pure-packages --only-names -u") printf "$NEWER" ;;
    "du -sh "*) printf '8,0K\t%s\n' "$3" ;;
    "eclean-dist --deep") printf '%s\n' ">>> Cleaning distfiles..." " [   19.5 K ] a.tar.gz" " ===========" \
        " [    5.3 M ] Total space from 18 files were freed in the distfiles directory" ;;
    "eclean-pkg --deep") printf '%s\n' "$PACKAGES" ;;
    "pgrep "*) printf '%s\n' "${PROCS-7 python emerge -a x-p --deep}"; exit "${PGREP:-1}" ;;
    "emerge --pretend --verbose --color=n --nospinner --nodeps "*) printf '%s\n' "$FLAGS" ;;
    "emerge --pretend --verbose --color=n --nospinner --binpkg-respect-use=y "*)
        cat "$PORTAGE_CONFIGROOT/etc/portage/package.use/packages" > "$log.tried"
        [ -z "$HANG" ] || { echo $$ > "$HANG"; exec /bin/sleep 30; }
        printf '%s\n' "$FLAGS"; [ -n "$FLAGS" ] || FAIL=emerge ;;
    "equery --quiet --no-color depends c/two") printf 'x/one-1.2-r3\n * text\nx/b-c-3\n' ;;
    "eix --print EIX_CACHEFILE") echo "${EIX_DB:-/dev/null}"; exit 0 ;;
esac
line=$name
for arg in "$@"; do line="$line [$arg]"; done
# altpkg probes some queries with stderr on /dev/null; log only the visible run
[ /dev/stderr -ef /dev/null ] || [ "$name$JSON" = find1 ] || printf '%s\n' "$ROOT$line" >> "$log"
if [ -n "$JSON" ] && [ "$name" != "$FAIL" ]; then
    case "$name $*" in
        "eix "*" --category --regex "*)
            printf 'games-fps/quake\t1 \t2\tgentoo\t2\tgentoo\t\tA shooter\ngames-rpg/x\t\t\t\t2\tguru\t\tA game\n'
            printf 'dev-qt/qtbase\t\t6\tgentoo\t6\tgentoo\t\tThe Qt\nodd/x\t\t1\tmine\t1\tmine\t\tOdd\n' ;;
        "find "*) echo "$ALTPKG_ROOT/var/cache/edb/binhost/e.org/x/Packages" ;;
        eix\ *)
            printf 'a/b\t1 2 \t2\tgentoo\t3\tx\thttps://a https://b\tSay "hi" \\ \303\263 \377\n'
            printf 'a/c\t\t\t\t\t\t\t\n' ;;
        "dpkg-query "*)
            printf 'installed\tab\t1.0\thttps://ab\tnon-free/games\tShort ab\n'
            printf 'installed\tab\t1.0\thttps://ab\tnon-free/games\tShort ab\n'
            printf 'config-files\tgone\t1.0\t\t\tRemoved\n'
            printf 'installed\tlocal\t3\t\t\tNot in apt\n' ;;
        "apt-cache search many")
            echo "zz - Long zz"
            i=0
            while [ $i -lt 200 ]; do echo "p$i - Many"; i=$((i + 1)); done
            echo "local - Not in a repository" ;;
        "apt-cache dumpavail")
            echo "Package: other"; echo "Version: 1"; echo
            i=0
            while [ $i -lt 200 ]; do echo "Package: p$i"; echo "Version: $i"; echo; i=$((i + 1)); done
            echo "Package: zz"; echo "Version: 9"; echo "Section: games"; echo
            echo "Package: ab"; echo "Version: 1.1"; echo "Section: contrib/games"; echo "Description: The ab"; echo ;;
        "apt-cache show --no-all-versions local") echo "Package: local"; echo "Version: 3" ;;
        "apt-cache search "*) printf 'zz - Long zz\nab - Long ab\n' ;;
        "apt-cache show "*)
            printf 'Package: zz\nVersion: 9\nDescription-en: Long zz\n more: text\nDescription-md5: 123\n\n'
            printf 'Package: ab\nVersion: 1.1\nHomepage: https://ab\nDescription: Long ab\n\n' ;;
        "pacman -Q --"*|"pacman -Q") printf 'ab 1-1\nlocal 3-1\n' ;;
        "pacman -Sl") printf 'core ab 2-1 [installed: 1-1]\nextra ab 1-9\nextra zz 9-1\n' ;;
        "pacman -Ss "*|"yay -Ss "*) printf 'core/ab 2-1 (grp) [installed: 1-1]\n    The ab\nextra/zz 9-1\n    The zz\n' ;;
        "pacman -Qu"*|"yay -Qu"*) [ -n "$NOTHING" ] && exit 1
            printf 'ab 1-1 -> 2-1\nlocal 3-1 -> 4-1\nheld 1-1 -> 2-1 [ignored]\n' ;;
        "pacman -Qs "*) printf 'local/ab 1-1 (grp)\n    The ab\n' ;;
        "pacman -Qi "*)
            printf 'Name            : ab\nVersion         : 1-1\nDescription     : The ab\n'
            printf 'URL             : https://ab\nOptional Deps   : x: for x\n                  y: for y\n\n'
            printf 'Name            : local\nVersion         : 3-1\nDescription     : None\n\n'
            case "$*" in *" held"*) printf 'Name            : held\nVersion         : 1-1\n\n' ;; esac ;;
        "pacman -Si "*|"yay -Si "*)
            printf 'Repository      : extra\nName            : zz\nVersion         : 9-1\n'
            printf 'Description     : The long\n                  zz\nURL             : https://zz\n\n' ;;
    esac
    exit 0
fi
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
ln -s "$(command -v cat)" "$work/bin/cat"
mkdir -p "$work/root/var/db/pkg/a/b-2" "$work/root/var/db/pkg/a/b-1" "$work/root/var/cache/edb/binhost/e.org/x"
touch "$work/root/var/db/pkg/a/b-2/BINPKGMD5"
printf 'ARCH: amd64\n\nCPV: a/b-2\nUSE: x\n\nCPV: a/d-1\n' > "$work/root/var/cache/edb/binhost/e.org/x/Packages"
export ALTPKG_ROOT="$work/root"
export TMPDIR="$work/tmp"
mkdir "$TMPDIR"
export XDG_CACHE_HOME=/nonexistent  # nothing is kept, except in the tests of that
for tool in glsa-check emerge eix eix-update equery eselect portageq apt apt-cache dpkg pacman pactree \
    dpkg-query apt-get paccache pgrep du find eclean-dist eclean-pkg eclean-kernel \
    dispatch-conf pacdiff; do
    cp "$work/stub" "$work/bin/$tool"
done

R=root:
[ "$(id -u)" = 0 ] && R=

# An altpkg that hangs or calls itself again and again must not take the system with it
limit=$(command -v timeout) && limit="$limit -s KILL 20"

# prints <json lines>: the last run printed exactly this array
prints() {
    count=$((count + 1))
    wanted="[$nl$1$nl]"
    [ "$(cat "$work/out")" = "$wanted" ] && return
    failed=$((failed + 1))
    printf 'FAIL: expected output:\n%s\ngot:\n' "$wanted"
    cat "$work/out"
}

# expect <exit code> <expected log> <altpkg arguments...>
expect() {
    code=$1 wanted=$2
    shift 2
    count=$((count + 1))
    : > "$log"
    rm -f "$log.dropped"
    (cd "$work/cwd" && PATH=$work/bin exec $limit "$altpkg" "$@") > "$work/out" 2>&1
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

says_not() {
    count=$((count + 1))
    grep -qF -- "$1" "$work/out" || return
    failed=$((failed + 1))
    echo "FAIL: output contains: $1"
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
mkdir -p "$work/root/var/db/pkg/c/py-3.13" "$work/root/var/db/pkg/c/py-3.14-r1" "$work/root/var/db/pkg/c/py-100x-1"
echo 3.13 > "$work/root/var/db/pkg/c/py-3.13/SLOT"
echo 3.14/3.14t > "$work/root/var/db/pkg/c/py-3.14-r1/SLOT"
echo 0 > "$work/root/var/db/pkg/c/py-100x-1/SLOT"
some="emerge [--ask] [--verbose] [--update] [--oneshot]"
expect 0 "$R$some [c/py:3.13] [c/py:3.14]" upgrade c/py
expect 0 "$R$some [c/py-100x:0] [c/py:3.13] [c/py:3.14]" upgrade c/py-100x py
expect 0 "emerge [--pretend] [--verbose] [--getbinpkg] [--update] [--oneshot] [c/py-100x:0]" upgrade -pb c/py-100x
expect 1 "" upgrade c/py c/nope
says "'c/nope' is not installed"
expect 1 "" upgrade 'c/*'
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

# JSON
format='<category>/<name>\t<installedversions:ALTPKG_INSTALLED>\t<bestversion:ALTPKG_VERSION>\t<bestversion:ALTPKG_REPOSITORY>\t<bestversion*:ALTPKG_VERSION>\t<bestversion*:ALTPKG_REPOSITORY>\t<homepage>\t<description>\n'
eix="eix [--nocolor] [--pure-packages] [--format] [$format]"
export JSON=1
expect 0 "$eix [-I] [-e] [a]" search -ie --json a
prints '  {"name": "a/b", "installed": ["1", "2"], "installed_from": "binary", "available": "2", "available_from": "binary", "repository": "gentoo", "homepage": "https://a", "description": "Say \"hi\" \\ ó \ufffd", "category": "other"},
  {"name": "a/c", "installed": [], "installed_from": null, "available": null, "available_from": null, "repository": null, "homepage": null, "description": null, "category": "other"}'
expect 0 "$eix [-I]" list -j
FEATURES_VAR= expect 0 "$eix [-e] [a]" info -j a
says '"installed_from": "binary", "available": "2", "available_from": "source"'
FEATURES_VAR= OPTS_VAR="--jobs=4 -g" expect 0 "$eix [-e] [a]" info -j a
says '"available_from": "binary"'
rm "$work/root/var/db/pkg/a/b-2/BINPKGMD5"
expect 0 "$eix [-e] [a]" info -j a
says '"installed_from": "source"'
expect 0 "$eix [-e] [a]" info -j a
FAIL=eix expect 1 "$eix [a]" search -j a
upgradable=$(printf '%s' "$format" | sed 's/<bestversion:ALTPKG_VERSION>/<bestslotupgradeversions:ALTPKG_UPGRADE>/')
updates="eix [--nocolor] [--pure-packages] [--format] [$upgradable] [-u]"
# only what emerge would update
expect 1 "$updates" list -ju
says "[]"
PLAN='[ebuild  N     ] a/b-2
[ebuild   R    ] a/c-1
[ebuild     U  ] a/b-100x-3 [2]
[binary     U  ] a/b-x-3-1 [2]' expect 1 "$updates" list -ju
says "[]"
PLAN='[ebuild     U  ] a/b-1.9-r1:0/1::gentoo [1::gentoo] USE="x"' expect 0 "$updates" list -ju
says '"available": "1.9-r1", "available_from": "source"'
PLAN='[binary     U  ] a/b-2-r3-1 [1]' expect 0 "$updates" list -ju
says '"available": "2-r3", "available_from": "binary"'
PLAN='[ebuild     U  ] a/b-1.5 [1]
[binary     U  ] a/b-2-4 [1]
[ebuild     U  ] a/b-1.6 [1]' expect 0 "$updates" list -ju
says '"available": "2", "available_from": "binary"'
# versions that are held back
mkdir -p "$work/root/var/db/pkg/a/c-1"
echo 0 | tee "$work/root/var/db/pkg/a/b-2/SLOT" "$work/root/var/db/pkg/a/c-1/SLOT" > /dev/null
HOLD='WARNING: One or more updates/rebuilds have been skipped due to a dependency conflict:

a/c:0

  (a/c-2:0/2::gentoo, ebuild scheduled for merge) USE="" conflicts with
    =a/c-1*:0/1= required by (x/y-3.1-r2:0/0::gentoo, installed) USE="z"
    ^                 ^^^
    =a/c-1*:= required by (x/y-3.1-r2:0/0::gentoo, installed) USE="z"
    <a/c-2 required by (x/w-1:0/0::gentoo, installed) USE=""

other/one:0
    <other/one-2 required by (x/v-1:0/0::gentoo, installed) USE=""'
export HOLD
PLAN='[ebuild     U  ] a/b-2 [1]' expect 0 "$updates" list -jua
says '"description": "Say \"hi\" \\ ó \ufffd", "category": "other"},'
says '"description": null, "category": "other", "held": true, "held_by": ["x/y-3.1-r2", "x/w-1"]}'
PLAN='[ebuild     U  ] a/b-2 [1]' expect 0 "$updates" list -ju
says_not "held"
HOLD= expect 0 "$updates" list -jua
says '"held": true, "held_by": []}'
PLAN_CODE=1 expect 0 "$updates" list -jua
says_not '"held"'
expect 1 "" list -ja
says "together with '-u'"
PLAN_CODE=1 expect 0 "$updates" list -ju
says "emerge cannot plan"
says '"name": "a/c"'
expect 1 "" files -j a
without eix
expect 1 "" list -j
says "app-portage/eix"
restore
unset JSON
names="eix [--nocolor] [--pure-packages] [--only-names] [-u]"
expect 1 "$names" list -u
says "No updates found"
NEWER='a/b\na/c\na/d\n' PLAN='[ebuild     U  ] a/b-2 [1]
[ebuild     U  ] a/d-2 [1]' expect 0 "$names$nl""eix [-c] [-e] [a/b] [-o] [-e] [a/d]" list -u
says "does not install now: 1"
NEWER='a/b\na/c\n' PLAN='[ebuild     U  ] a/b-2 [1]' expect 0 "$names$nl""eix [-c] [-e] [a/b]" list -ua
says "  a/c, held back by x/y-3.1-r2 x/w-1"
NEWER='a/c\na/b\n' PLAN='[ebuild     U  ] a/b-2 [1]' expect 0 "$names$nl""eix [-c] [-e] [a/b]" list -ua
NEWER='a/b\n' expect 1 "$names" list -ua
says "No updates found"
says "  a/b"
NEWER='a/b\n' expect 1 "$names" list -u
says "No updates found"
NEWER='a/b\n' PLAN_CODE=1 expect 0 "$names$nl""eix [-c] [-e] [a/b]" list -u
expect 1 "" search -u a

# the plan is kept until something changes
mkdir -p "$work/cache" "$work/root/etc/portage/package.use" "$work/root/etc/portage/gnupg" "$work/root/var/lib/portage"
echo x > "$work/eix.db"
touch "$work/root/var/lib/portage/world"
# plans <number> <what>: emerge was asked that many times since the last check
plans() {
    count=$((count + 1))
    asked=$(grep -c x "$work/plans" 2> /dev/null)
    : > "$work/plans"
    [ "${asked:-0}" = "$1" ] && return
    failed=$((failed + 1))
    echo "FAIL: emerge was asked ${asked:-0} times, expected $1: $2"
}
shown="${nl}eix [-c] [-e] [a/b]"
kept() {
    NEWER='a/b\n' PLANS=$work/plans XDG_CACHE_HOME=$work/cache EIX_DB=$work/eix.db \
        PLAN="${1-[ebuild     U  ] a/b-2 [1]}" expect "${2:-0}" "$names${3-$shown}" list -u
}
kept
plans 1 "the first time"
kept "other"
plans 0 "nothing has changed"
for change in etc/portage/make.conf etc/portage/package.use/new var/lib/portage/world var/db/pkg var/db/pkg/a; do
    touch "$work/root/$change"
    kept
    plans 1 "$change"
done
rm "$work/root/etc/portage/package.use/new"
kept
plans 1 "a removed file"
echo y >> "$work/eix.db"
kept
plans 1 "the eix database"
USE=x kept
plans 1 "USE"
kept
plans 1 "USE again"
touch "$work/root/etc/portage/gnupg"
echo > "$work/root/etc/portage/gnupg/a"
kept
plans 0 "keys"
touch -d "2 days ago" "$work/cache/altpkg/updates"
kept
plans 1 "an old plan"
echo broken > "$work/cache/altpkg/updates"
kept
plans 1 "a broken file"
touch "$work/root/var/db/pkg/a"
DURING=$work/root/var/db/pkg/a kept
kept
plans 2 "a change while emerge was planning"
touch "$work/root/var/db/pkg/a"
PLAN_CODE=1 kept
PLAN_CODE=1 kept
plans 2 "failed plans"
kept "" 1 ""
kept "" 1 ""
plans 1 "a plan without updates"
mkdir -p "$work/root/etc/altpkg"
echo "cache_hours = 0" > "$work/root/etc/altpkg/altpkg.conf"
kept
kept
plans 2 "cache_hours = 0"
echo "cache_hours = 72" > "$work/root/etc/altpkg/altpkg.conf"
kept "" 1 ""
plans 0 "the plan from before"
touch -d "2 days ago" "$work/cache/altpkg/updates"
kept "" 1 ""
plans 0 "a plan that is old, but not too old"
touch "$work/cache/altpkg/updates"
rm -r "$work/root/etc/altpkg"
for i in 1 2; do
    NEWER='a/c\n' PLANS=$work/plans XDG_CACHE_HOME=$work/cache EIX_DB=$work/eix.db expect 1 "$names" list -ua
    says "  a/c, held back by x/y-3.1-r2 x/w-1"
done
plans 1 "the reasons"  # the plan itself is known
count=$((count + 1))
[ "$(ls -A "$work/cache/altpkg" | tr '\n' ' ')" = "held updates " ] || { failed=$((failed + 1)); echo "FAIL: files left in the cache"; }

# a killed altpkg takes its emerge with it
NEWER='a/b\n' HANG=$work/hang PATH=$work/bin "$altpkg" list -u > /dev/null 2>&1 &
waiting=$!
i=0
while [ ! -s "$work/hang" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
kill -9 $waiting
wait $waiting 2> /dev/null
i=0
while kill -0 "$(cat "$work/hang")" 2> /dev/null && [ $i -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
count=$((count + 1))
[ -s "$work/hang" ] && [ $i -lt 50 ] || { failed=$((failed + 1)); echo "FAIL: emerge is still running"; }

without eix
expect 1 "" list -u
says "app-portage/eix"
restore

# overlays
expect 0 "eselect [repository] [list] [-i]" overlay
expect 0 "eselect [repository] [list]" overlay list -a
mkdir -p "$work/root/var/db/pkg/o/a-1" "$work/root/var/db/pkg/o/a-2-r1" "$work/root/var/db/pkg/o/b-x-1" "$work/root/var/db/pkg/o/-MERGING-c-1" \
    "$work/root/repos/mine/.git" "$work/root/repos/moved/.git"
echo mine | tee "$work/root/var/db/pkg/o/a-1/repository" "$work/root/var/db/pkg/o/a-2-r1/repository" "$work/root/var/db/pkg/o/-MERGING-c-1/repository" > /dev/null
echo two > "$work/root/var/db/pkg/o/b-x-1/repository"
touch -d @1000 "$work/root/repos/mine/.git/HEAD" "$work/root/repos/moved/.git/HEAD"
touch -d @2000 "$work/root/repos/mine/.git/FETCH_HEAD"
JSON=1 expect 0 "" overlay list --json -a
prints '  {"name": "one", "enabled": true, "official": true, "homepage": "https://one.org/a_(b)", "synced": null, "packages": []},
  {"name": "two", "enabled": false, "official": true, "homepage": "https://two.org", "synced": null, "packages": ["o/b-x"]},
  {"name": "mine", "enabled": true, "official": false, "homepage": null, "synced": 2000, "packages": ["o/a"]},
  {"name": "moved", "enabled": true, "official": true, "homepage": "https://m.org", "synced": 1000, "packages": []}'
NO_REPOS=1 JSON=1 expect 0 "" overlay list --json
says '"homepage": null, "synced": null, "packages": ["o/a"]'
rm -r "$work/root/var/db/pkg/o" "$work/root/repos/mine" "$work/root/repos/moved"
FAIL=eselect expect 1 "" overlay list -j
says "Cannot read the list of overlays"
expect 0 "" distro
says "gentoo"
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

# news
expect 0 "eselect [news] [list]" news
expect 0 "${R}eselect [news] [read] [new]" news read
expect 0 "${R}eselect [news] [read] [all]" news read all
expect 0 "${R}eselect [news] [read] [--quiet] [new]" news mark
expect 0 "${R}eselect [news] [read] [--quiet] [2026-a] [2026-b]" news mark 2026-a 2026-b
expect 1 "" news mark --raw
expect 1 "" news list x
expect 1 "" news nope
expect 1 "" news --json
prints_nothing() { count=$((count + 1)); [ "$(cat "$work/out")" = "[]" ] || { failed=$((failed + 1)); echo "FAIL: not an empty array"; cat "$work/out"; }; }
prints_nothing
lists=$work/root/var/lib/gentoo/news
mkdir -p "$lists"
printf '2026-02-02-new\n2026-03-03-gone\n../x\n' > "$lists/news-gentoo.unread"
printf '2025-01-01-old\n' > "$lists/news-gentoo.read"
printf '2025-01-01-old\n' > "$lists/news-gentoo.skip"
printf '2026-01-01-other\n' > "$lists/news-x.unread"
printf '2026-01-01-other\n' > "$lists/news-lost.unread"  # no longer enabled
news() {  # <repository> <item> <language> <title>
    mkdir -p "$work/root/repos/$1/metadata/news/$2"
    printf 'Title: %s\nAuthor: Me <me@e.org>\nAuthor: You\nPosted: 2026-01-01\n\nSay "%s":\n\n  Title: no\n' "$4" "$3" \
        > "$work/root/repos/$1/metadata/news/$2/$2.$3.txt"
}
news gentoo 2026-02-02-new en "New: one"
news gentoo 2026-02-02-new pl "Nowy"
news gentoo 2025-01-01-old en "Old"
news x 2026-01-01-other en "Other"
item() {  # <item> <repository> <unread> <title> <language>
    printf '%s' "  {\"id\": \"$1\", \"repository\": \"$2\", \"unread\": $3, \"title\": \"$4\", \"author\": \"Me <me@e.org>\", \"date\": \"2026-01-01\", \"text\": \"Say \\\"$5\\\":\\u000a\\u000a  Title: no\\u000a\"}"
}
rest="$(item 2026-01-01-other x true Other en),$nl$(item 2025-01-01-old gentoo false Old en)"
LC_ALL= LANG=C expect 0 "" news --json
prints "$(item 2026-02-02-new gentoo true 'New: one' en),$nl$rest"
LC_ALL= LANG=pl_PL.UTF-8 expect 0 "" news list -j
prints "$(item 2026-02-02-new gentoo true Nowy pl),$nl$rest"
LC_ALL= LANG=../../x expect 0 "" news -j
NO_REPOS=1 expect 1 "" news -j
says "Cannot read the list of repositories"
# whoever may write there needs no sudo
mkdir -p "$lists"
expect 0 "eselect [news] [read] [--quiet] [new]" news mark
rm -r "$work/root/var/lib/gentoo" "$work/root/repos"

# security advisories
mkdir -p "$work/root/repos/gentoo/metadata/glsa"
printf '<glsa id="202601-01">\n<title>A &amp; B: Bad</title>\n<synopsis>Some\n  text.</synopsis>\n<announced>2026-01-02</announced>\n<impacts/><impact type="high">\n<p>One</p>\n<p>two.</p></impact>\n</glsa>\n' \
    > "$work/root/repos/gentoo/metadata/glsa/glsa-202601-01.xml"
ADVICE='Checking GLSA 202601-01
>>> The following updates will be performed for this GLSA:
>>> Updates that will be performed:
     a/b-2-r1 (vulnerable: a/b-1, a/b-1.5-r3)
>>> No upgrade path exists for these packages:
     c/d-x-3


Checking GLSA 202602-02
>>> The following updates will be performed for this GLSA:
>>> Updates that will be performed:
     e/f-9 (vulnerable: e/f-8)

'
export ADVICE
expect 0 "" security
says "GLSA 202601-01: A & B: Bad (high, 2026-01-02)"
says "  a/b 1.5-r3, fixed in 2-r1"
says "  c/d-x 3, no version with a fix can be installed"
says "GLSA 202602-02: no description (unknown severity, unknown date)"
expect 0 "" security --json
prints '  {"id": "202601-01", "title": "A & B: Bad", "severity": "high", "date": "2026-01-02", "synopsis": "Some text.", "impact": "One two.", "workaround": null, "packages": [{"name": "a/b", "version": "1", "fixed": "2-r1"}, {"name": "a/b", "version": "1.5-r3", "fixed": "2-r1"}, {"name": "c/d-x", "version": "3", "fixed": null}]},
  {"id": "202602-02", "title": null, "severity": null, "date": null, "synopsis": null, "impact": null, "workaround": null, "packages": [{"name": "e/f", "version": "8", "fixed": "9"}]}'
FAIL=glsa-check expect 1 "" security -j
says "glsa-check failed"
ADVICE= expect 0 "" security
says "No security advisory"
ADVICE= expect 0 "" security -j
says "[]"
expect 1 "" security x
unset ADVICE
rm -r "$work/root/repos/gentoo/metadata/glsa"

# history, from the log of emerge
mkdir -p "$work/root/var/log"
cat > "$work/root/var/log/emerge.log" <<'LOG'
1000: Started emerge on: Jan 01, 2027 10:00:00
1000:  *** emerge --ask a/src
1000:  >>> emerge (1 of 3) a/src-1.9-r1 to /
1001:  === (1 of 3) Cleaning (a/src-1.9-r1::/r/a/src/src-1.9-r1.ebuild)
1001:  >>> emerge (2 of 3) a/bin-pkg-1.0_rc1 to /
1001:  === (1 of 3) Compiling/Merging (a/src-1.9-r1::/r/a/src/src-1.9-r1.ebuild)
1002:  === (2 of 3) Merging Binary (a/bin-pkg-1.0_rc1::/p/a/bin-pkg-1.0_rc1.gpkg.tar)
1005:  ::: completed emerge (2 of 3) a/bin-pkg-1.0_rc1 to /
4702:  === (1 of 3) Merging (a/src-1.9-r1::/r/a/src/src-1.9-r1.ebuild)
4722:  ::: completed emerge (1 of 3) a/src-1.9-r1 to /
4723:  >>> emerge (3 of 3) a/fails-1 to /
4724:  *** terminating.
5000:  >>> emerge (1 of 2) a/src-1.10 to /
5060:  === (1 of 2) Merging (a/src-1.10::/r/a/src/src-1.10.ebuild)
5061:  === Unmerging... (a/src-1.9-r1)
5062:  >>> unmerge success: a/src-1.9-r1
5080:  ::: completed emerge (1 of 2) a/src-1.10 to /
5081:  >>> emerge (2 of 2) a/bin-pkg-1.0_pre2 to /
5082:  === (2 of 2) Merging Binary (a/bin-pkg-1.0_pre2::/p/x)
5083:  >>> unmerge success: a/bin-pkg-1.0_rc1
5084:  ::: completed emerge (2 of 2) a/bin-pkg-1.0_pre2 to /
garbage
6000:  >>> unmerge success: a/fails-1
6001:  >>> unmerge success: ../x
6002:  >>> emerge (1 of 1) a/src-1.10 to /
6003:  === (1 of 1) Merging (a/src-1.10::/r/x)
6004:  >>> unmerge success: a/src-1.10
6012:  ::: completed emerge (1 of 1) a/src-1.10 to /
7000:  ::: completed emerge (1 of 1) b/src-more-3 to /
LOG
TZ=UTC expect 0 "" history
says "1970-01-01 01:18  new        a/src 1.9-r1  (source, 1h 2m)"
says "1970-01-01 00:16  new        a/bin-pkg 1.0_rc1  (binary, 3s)"
says "1970-01-01 01:24  update     a/src 1.9-r1 -> 1.10  (source, 1m 20s)"
says "1970-01-01 01:24  downgrade  a/bin-pkg 1.0_rc1 -> 1.0_pre2  (binary, 2s)"
says "1970-01-01 01:40  remove     a/fails 1"
says "1970-01-01 01:40  reinstall  a/src 1.10  (source, 10s)"
says "1970-01-01 01:56  new        b/src-more 3"
count=$((count + 1)); [ "$(wc -l < "$work/out")" = 7 ] || { failed=$((failed + 1)); echo "FAIL: history"; cat "$work/out"; }
expect 0 "" history a/src
says "Compiled 3 times, on average in 21m 10s"
count=$((count + 1)); grep -q more "$work/out" && { failed=$((failed + 1)); echo "FAIL: other package in the history"; }
expect 0 "" history src
says "b/src-more 3"
expect 1 "" history nope
says "No matches found"
expect 1 "" history a b
expect 0 "" history --json bin
prints '  {"name": "a/bin-pkg", "version": "1.0_pre2", "action": "downgrade", "replaced": "1.0_rc1", "source": "binary", "time": 5084, "seconds": 2},
  {"name": "a/bin-pkg", "version": "1.0_rc1", "action": "new", "replaced": null, "source": "binary", "time": 1005, "seconds": 3}'
expect 0 "" history -j fails
prints '  {"name": "a/fails", "version": "1", "action": "remove", "replaced": null, "source": null, "time": 6000, "seconds": null}'
expect 0 "" history -j more
prints '  {"name": "b/src-more", "version": "3", "action": "new", "replaced": null, "source": null, "time": 7000, "seconds": null}'
i=0
while [ $i -lt 60 ]; do echo "80$((i + 10)):  >>> unmerge success: c/many-$i"; i=$((i + 1)); done >> "$work/root/var/log/emerge.log"
expect 0 "" history many
says "These are the newest 50 of 60"
says "c/many 59"
count=$((count + 1)); grep -q "c/many 9$" "$work/out" && { failed=$((failed + 1)); echo "FAIL: too much history"; }
expect 0 "" history -a many
says "c/many 0"
if [ "$(id -u)" != 0 ]; then
    chmod 000 "$work/root/var/log/emerge.log"
    expect 1 "" history --json
    says "Only root and members of the group portage"
    mv "$work/bin/sudo" "$work/sudo"
    printf '#!/bin/sh\necho "sudo $1" >> "$log"\nchmod 600 "$2"\nexec "$@"\n' > "$work/bin/sudo"
    chmod +x "$work/bin/sudo"
    ln -s "$(command -v chmod)" "$work/bin/chmod"
    expect 0 "sudo cat" history a/src
    says "a/src 1.10"
    rm "$work/bin/chmod"
    mv "$work/sudo" "$work/bin/sudo"
fi
rm "$work/root/var/log/emerge.log"
expect 1 "" history
says "Cannot read"
expect 1 "" history --nope

# all USE flags of a package
mkdir -p "$work/root/var/db/repos/gentoo/c/f" "$work/root/var/db/repos/gentoo/profiles/desc" "$work/root/var/db/pkg/c/f-1" "$work/root/etc/portage/package.use"
printf '<use>\n<flag name="loc">Uses\n\t<pkg>a/b</pkg> &amp; &lt;x&gt; </flag>\n</use>\n' > "$work/root/var/db/repos/gentoo/c/f/metadata.xml"
printf '# x\nglob - Global one\nlocal - No\n' > "$work/root/var/db/repos/gentoo/profiles/use.desc"
echo "intel - For Intel" > "$work/root/var/db/repos/gentoo/profiles/desc/video_cards.desc"
echo "glob video_cards_intel amd64" > "$work/root/var/db/pkg/c/f-1/USE"
echo "+glob loc video_cards_intel" > "$work/root/var/db/pkg/c/f-1/IUSE"
packages=$work/root/etc/portage/package.use/packages
printf '## c\nc/f loc -glob # why\n\n## d\nd/f glob VIDEO_CARDS: loc\n' > "$packages"
ask="emerge [--pretend] [--verbose] [--color=n] [--nospinner] [--nodeps] [--oneshot] [--usepkg=n] [--getbinpkg=n]"
FLAGS='[ebuild     U  ] c/f-2:0::gentoo [1:0::gentoo] USE="loc* -glob (-fix) new%*" VIDEO_CARDS="intel" 7 KiB'
export FLAGS
expect 0 "$ask [c/f]" use flags --json c/f
prints '  {"flag": "loc", "enabled": true, "fixed": false, "installed": false, "set": "on", "description": "Uses a/b & <x>"},
  {"flag": "glob", "enabled": false, "fixed": false, "installed": true, "set": "off", "description": "Global one"},
  {"flag": "fix", "enabled": false, "fixed": true, "installed": null, "set": null, "description": null},
  {"flag": "new", "enabled": true, "fixed": false, "installed": null, "set": null, "description": null},
  {"flag": "video_cards_intel", "enabled": true, "fixed": false, "installed": true, "set": null, "description": "For Intel"}'
expect 0 "$ask [c/f]" use flags c/f
says "+ loc                      (set in package.use) Uses a/b & <x>"
FLAGS= expect 1 "$ask [c/f]" use flags -j c/f
expect 1 "" use flags
# and changes of them
file_is() {  # <text>
    count=$((count + 1))
    [ "$(cat "$packages")" = "$1" ] && return
    failed=$((failed + 1))
    echo "FAIL: package.use is:"
    cat "$packages"
}
before=$(cat "$packages")
TRIED=1 expect 0 "emerge [--pretend] [--verbose] [--color=n] [--nospinner] [--binpkg-respect-use=y] [--oneshot] [c/f]" use apply --json --use c/f new --reset c/f glob
prints '  {"name": "c/f", "version": "2", "repository": "gentoo", "action": "update", "installed": "1", "source": "source"}'
file_is "$before"
count=$((count + 1)); [ "$(cat "$log.tried")" = "## c${nl}c/f loc new # why${nl}${nl}## d${nl}d/f glob VIDEO_CARDS: loc" ] || { failed=$((failed + 1)); echo "FAIL: tried:"; cat "$log.tried"; }
count=$((count + 1)); [ -z "$(ls -A "$TMPDIR")" ] || { failed=$((failed + 1)); echo "FAIL: trial is left"; }
# also after a signal, which ends emerge too
rm -f "$work/hang"
HANG=$work/hang PATH=$work/bin "$altpkg" use apply --json --use c/f new > /dev/null 2>&1 &
waiting=$!
i=0
while [ ! -s "$work/hang" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
kill $waiting
wait $waiting 2> /dev/null
code=$?
count=$((count + 1))
if [ $code != 143 ] || [ ! -s "$work/hang" ] || kill -0 "$(cat "$work/hang")" 2> /dev/null || [ -n "$(ls -A "$TMPDIR")" ]; then
    failed=$((failed + 1)); echo "FAIL: a signal ($code) leaves emerge or the trial"
fi
# without a temporary directory nothing else is deleted: the path is cut after 2047 characters
long=$work/long part=$(printf '%0100d' 0)
while [ ${#long} -lt 1900 ]; do long=$long/$part; done
long=$long/$(printf "%0$((2046 - ${#long}))d" 0)
mkdir -p "$long" "${long}longer"
: > "$long/mine"
TMPDIR=${long}longer expect 1 "" use apply --json --use c/f new
says "Cannot create a temporary configuration"
count=$((count + 1)); [ ${#long} = 2047 ] && [ -e "$long/mine" ] || { failed=$((failed + 1)); echo "FAIL: deleted a file of somebody else"; }
rm -r "$work/long"
TRIED=1 FLAGS= expect 1 "emerge [--pretend] [--verbose] [--color=n] [--nospinner] [--binpkg-respect-use=y] [--oneshot] [c/f]" use apply --json --use c/f new
says "emerge cannot install this"
expect 0 "" use apply --reset d/f glob loc
file_is "## c${nl}c/f loc -glob # why${nl}${nl}## d${nl}d/f VIDEO_CARDS: loc"
expect 0 "" use apply --reset c/f loc --use c/f glob
file_is "## c${nl}c/f glob # why${nl}${nl}## d${nl}d/f VIDEO_CARDS: loc"
expect 0 "" use apply --reset c/f glob
file_is "## d${nl}d/f VIDEO_CARDS: loc"
expect 0 "" use apply --reset c/f glob
expect 1 "" use apply --reset c/f
unset FLAGS
rm -r "$work/root/var/db/repos" "$work/root/var/db/pkg/c" "$work/root/etc/portage/package.use"

# files and depends as JSON
mkdir -p "$work/root/var/db/pkg/c/two-1.0-r1" "$work/root/var/db/pkg/c/two-2" "$work/root/var/db/pkg/c/two-more-1" "$work/root/var/db/pkg/c/-MERGING-two-3"
printf 'dir /usr\nobj /usr/a b -> c 0123456789abcdef0123456789abcdef 17\nsym /usr/l -> a b 17\nfif /run/f\n' > "$work/root/var/db/pkg/c/two-2/CONTENTS"
echo 4096 > "$work/root/var/db/pkg/c/two-2/SIZE"
echo "obj /more 0 1" | tee "$work/root/var/db/pkg/c/two-more-1/CONTENTS" > "$work/root/var/db/pkg/c/-MERGING-two-3/CONTENTS"
expect 0 "" files --json c/two
prints '  {"name": "c/two", "version": "2", "size": 4096, "files": ["/usr/a b -> c", "/usr/l", "/run/f"]}'
expect 1 "" files -j c/none
prints_nothing
for bad in two ../two "c/two c/x"; do expect 1 "" files -j $bad; done
rm -r "$work/root/var/db/pkg/c"
expect 0 "equery [--quiet] [--no-color] [depends] [c/two]" depends -j c/two
prints '  {"name": "x/one", "version": "1.2-r3"},
  {"name": "x/b-c", "version": "3"}'
expect 1 "equery [--quiet] [--no-color] [depends] [c/none]" depends -j c/none
prints_nothing
ALTPKG_DISTRO=arch expect 1 "" files -j a

# logs: the messages of ebuilds
mkdir -p "$work/root/var/log/portage/elog"
cat > "$work/root/var/log/portage/elog/summary.log" <<'LOG'
>>> Messages generated by process 1 on 2026-12-31 14:31:27 -00 for package a/old-2.44-r7:

WARN: pretend
Restart "all".
	LANG = x

LOG: postinst
ERROR: a/old-2::gentoo failed (x phase):
WARN: this is text

>>> Messages generated by process 1 on 2027-01-01 15:44:35 CET for package b/new-0:

ERROR: preinst
Collision

>>> Messages generated by process 1 on 2027-01-01 15:44:35 CET for package ../x-1:

QA: other
Bad
LOG
expect 0 "" logs
says "2026-12-31 14:31  a/old 2.44-r7"
says "  warning (pretend)"
says "    Restart"
says "    WARN: this is text"
expect 0 "" logs ne
count=$((count + 1)); [ "$(cat "$work/out")" = "2027-01-01 15:44  b/new 0${nl}  error (preinst)${nl}    Collision" ] || { failed=$((failed + 1)); echo "FAIL: messages"; cat "$work/out"; }
expect 0 "" logs --json
prints '  {"name": "b/new", "version": "0", "time": "2027-01-01 15:44", "messages": [
    {"level": "error", "phase": "preinst", "text": "Collision"}]},
  {"name": "a/old", "version": "2.44-r7", "time": "2026-12-31 14:31", "messages": [
    {"level": "warning", "phase": "pretend", "text": "Restart \"all\".\u000a\u0009LANG = x"},
    {"level": "log", "phase": "postinst", "text": "ERROR: a/old-2::gentoo failed (x phase):\u000aWARN: this is text"}]}'
expect 1 "" logs nope
says "No messages found"
rm -r "$work/root/var/log/portage"
expect 1 "" logs --json
prints_nothing
expect 1 "" logs a b
expect 1 "" logs builds -a
expect 1 "" logs show a/b-1 -j

# and those of builds
builds=$work/builds/portage
mkdir -p "$builds/a/fail-1-r2/temp" "$builds/a/stop-2/temp" "$builds/a/link-3/temp" "$builds/a/empty-4" "$work/secret/temp"
printf 'gcc \033[31mx\033[0m\n * ERROR: a/fail-1-r2::gentoo failed (compile phase):\n' > "$builds/a/fail-1-r2/temp/build.log"
printf 'ERROR: x\n failed (\n' > "$builds/a/stop-2/temp/build.log"
echo secret > "$work/secret/temp/build.log"
ln -s "$work/secret/temp/build.log" "$builds/a/link-3/temp/build.log"
ln -s "$work/secret" "$builds/a/dir-5"
touch -d @1000 "$builds/a/fail-1-r2/temp/build.log"
touch -d @2000 "$builds/a/stop-2/temp/build.log"
export TMPDIR_VAR="$work/builds"
TZ=UTC expect 0 "" logs builds
count=$((count + 1)); [ "$(cat "$work/out")" = "1970-01-01 00:16  failed        a/fail-1-r2${nl}1970-01-01 00:33  not finished  a/stop-2" ] || { failed=$((failed + 1)); echo "FAIL: builds"; cat "$work/out"; }
expect 0 "" logs builds --json
prints '  {"name": "a/stop", "version": "2", "time": 2000, "failed": false, "size": 19, "log": "ERROR: x\u000a failed (\u000a"},
  {"name": "a/fail", "version": "1-r2", "time": 1000, "failed": true, "size": 69, "log": "gcc \u001b[31mx\u001b[0m\u000a * ERROR: a/fail-1-r2::gentoo failed (compile phase):\u000a"}'
expect 0 "" logs show a/fail-1-r2
says "compile phase"
expect 1 "" logs show a/link-3
expect 1 "" logs show a/dir-5
expect 1 "" logs show ../a
i=0
while [ $i -lt 30000 ]; do echo "line $i of a long log"; i=$((i + 1)); done > "$builds/a/stop-2/temp/build.log"
expect 0 "" logs builds -j
count=$((count + 1)); [ "$(wc -c < "$work/out")" -lt 700000 ] && grep -q 'log": "line [0-9]* of' "$work/out" || { failed=$((failed + 1)); echo "FAIL: long log"; }
expect 0 "" logs show a/stop-2
says "line 0 of"
if [ "$(id -u)" != 0 ]; then
    chmod 000 "$builds/a/stop-2"
    expect 1 "" logs builds --json
    says "Only root may read"
    mv "$work/bin/sudo" "$work/sudo"
    printf '#!/bin/sh\necho "sudo $2 $3 $4" >> "$log"\n/bin/chmod 700 "%s"\nexec "$@"\n' "$builds/a/stop-2" > "$work/bin/sudo"
    chmod +x "$work/bin/sudo"
    expect 0 "sudo logs builds " logs builds
    says "a/stop-2"
    mv "$work/sudo" "$work/bin/sudo"
fi
rm -r "$work/builds" "$work/secret"
expect 1 "" logs builds
says "No logs of failed builds"
unset TMPDIR_VAR

# completion
offers() {  # <expected words> <words of the command line...>
    offered=$1
    shift
    expect 0 "" __complete "$@"
    count=$((count + 1))
    got=$(sort -u "$work/out" | tr '\n' ' ')
    [ "$got" = "${offered:+$offered }" ] && return
    failed=$((failed + 1))
    echo "FAIL: completion of '$*': expected '$offered', got '$got'"
}
mkdir -p "$work/root/var/db/repos/gentoo/app-misc/jq" "$work/root/var/db/repos/gentoo/app-misc/jnettop" \
    "$work/root/var/db/repos/gentoo/metadata/jx" "$work/root/var/db/repos/guru/games-fps/jq" \
    "$work/root/var/db/pkg/app-misc/jq-1.8-r1" "$work/root/var/db/pkg/app-misc/-MERGING-jz-1" \
    "$work/root/etc/portage/package.use"
echo "app-misc/jq x" > "$work/root/etc/portage/package.use/packages"
offers "update upgrade" up
offers "help history" h
offers "jnettop jq" install j
offers "app-misc/" install app
offers "app-misc/jnettop app-misc/jq" install -b app-misc/j
offers "jq" remove j
offers "app-misc/jq" upgrade app-misc/
offers "jq" history jq
offers "" install x -- j
offers "--bin --bin-only" install --b
offers "--all --json" history --
offers "guru" overlay sync gu
offers "" overlay enable gu
offers "app-misc/jq" use remove ""
offers "jnettop jq" use j
offers "flags" use fl
offers "jnettop jq" use flags j
offers "list" testing li
offers "builds" logs b
offers "gui.start_page=" settings set gui.st
offers "packages=auto packages=binary packages=source" settings set packages=
offers "games graphics" category g
offers "" nope x
ALTPKG_DISTRO=debian offers "help" h
ALTPKG_DISTRO=debian offers "--oneshot" install --o
rm -r "$work/root/var/db/repos" "$work/root/var/db/pkg/app-misc" "$work/root/etc/portage/package.use"
if command -v bash > /dev/null; then
    bashes() {  # <line> <expected>
        count=$((count + 1))
        got=$(PATH="$work/bash:$PATH" bash -c '. "$1"; compopt() { :; }; COMP_LINE=$2 COMP_POINT=${#2}; _altpkg; echo "${COMPREPLY[*]}"' _ "$here/../completions/altpkg.bash" "$1")
        [ "$got" = "$2" ] && return
        failed=$((failed + 1))
        echo "FAIL: bash completion of '$1': expected '$2', got '$got'"
    }
    mkdir "$work/bash"
    ln -s "$altpkg" "$work/bash/altpkg"
    bashes "altpkg up" "update upgrade"
    bashes "altpkg category ga" "games"
    bashes "altpkg settings set packages=b" "binary"
    bashes "altpkg owner /e" ""
    bashes "altpkg " "$("$altpkg" __complete "" | sort -u | tr '\n' ' ' | sed 's/ $//')"
fi
# The manual has all commands and options
count=$((count + 1))
for word in $("$altpkg" __complete ""); do
    grep -qE "^\.(B|BI|BR) \"?$word\b" "$here/../man/altpkg.1" || { failed=$((failed + 1)); echo "FAIL: no '$word' in the manual"; }
done
for word in $(sed -n '/^static const OptionName/,/^};/p' "$here/../altpkg.c" | grep -o '"[a-z-]*"' | tr -d '"'); do
    sed 's/\\//g' "$here/../man/altpkg.1" | grep -q -- "--$word\$" || { failed=$((failed + 1)); echo "FAIL: no '--$word' in the manual"; }
done

# categories
expect 0 "" category
says "multimedia"
expect 0 "" category --json
count=$((count + 1))
[ "$(cat "$work/out")" = '["games", "libraries", "internet", "multimedia", "graphics", "office", "development", "science", "desktop", "network", "system", "other"]' ] \
    || { failed=$((failed + 1)); echo "FAIL: names of categories"; cat "$work/out"; }
JSON=1 expect 0 "$eix [--category] [--regex] [^(games-.*)\$]" category --json games
says '"name": "games-fps/quake", "installed": ["1"]'
says '"available": null, "available_from": null, "repository": "guru", "homepage": null, "description": "A game", "testing": "2", "category": "games"}'
says '"description": "A shooter", "category": "games"}'
says_not "qtbase"
JSON=1 expect 1 "$eix [--category] [--regex] [^(media-gfx)\$]" category graphics
says "No matches found"
count=$((count + 1))
(cd "$work/cwd" && PATH=$work/bin JSON=1 exec "$altpkg" category other) > "$work/out" 2>&1
grep -qF '[--not] [--category] [--regex] [^(games-.*|.*-libs|' "$log" && [ "$(cat "$work/out")" = "odd/x - Odd" ] \
    || { failed=$((failed + 1)); echo "FAIL: category other"; cat "$log" "$work/out"; }
expect 1 "" category nope
says "Unknown category"
expect 1 "" category games libraries

# testing branch
keywords=$work/root/etc/portage/package.accept_keywords
same() {  # <wanted content>
    count=$((count + 1))
    printf '%s\n' "$1" | cmp - "$keywords/packages" && return
    failed=$((failed + 1))
    cat "$keywords/packages"
}
expect 0 "" testing apply games-fps/x
same "## games-fps${nl}games-fps/x ~amd64"
expect 0 "" testing apply games-rpg/y::guru games-fps/x
same "## games-fps${nl}games-fps/x ~amd64$nl${nl}## games-rpg${nl}games-rpg/y ~amd64"
mine="# mine$nl${nl}## my games$nl*/*::x ~amd64${nl}a/one   ~amd64 # why${nl}a/two${nl}a/three **$nl${nl}## dev-x  ${nl}dev-x/a ~amd64${nl}## next"
printf '%s' "$mine" > "$keywords/packages"  # without a newline at the end
chmod 640 "$keywords/packages"
expect 0 "" testing apply a/one a/two a/three dev-x/b
same "$(printf '%s' "$mine" | sed 's|^## dev-x.*|## a\
a/three ~amd64\
\
&|; s|^dev-x/a.*|&\
dev-x/b ~amd64|')"
count=$((count + 1))
[ "$(stat -c %a "$keywords/packages")$(ls -A "$keywords")" = 640packages ] || { failed=$((failed + 1)); echo "FAIL: mode or files"; }
ARCH_VAR=arm64 expect 0 "" testing apply dev-x/a
says_not "Error"
count=$((count + 1))
grep -qx "dev-x/a ~arm64" "$keywords/packages" || { failed=$((failed + 1)); echo "FAIL: keyword of another ARCH"; }
cp "$keywords/packages" "$work/before"
for bad in x a/b/c /b a/ -a/b a/-b ../b "a/b c" "a/b
c/d" 'a/*' '=a/b'; do expect 1 "" testing apply good/one "$bad"; done
expect 1 "" testing apply
ARCH_VAR= expect 1 "" testing apply a/b
count=$((count + 1))
cmp "$work/before" "$keywords/packages" || failed=$((failed + 1))
# package.accept_keywords may also be a file
rm -r "$keywords"
echo "a/b ~amd64" > "$keywords"
expect 0 "" testing apply c/d
count=$((count + 1))
printf 'a/b ~amd64\n\n## c\nc/d ~amd64\n' | cmp - "$keywords" || failed=$((failed + 1))
rm "$keywords"
pretend="emerge [--pretend] [--color=n] [--nospinner] [--autounmask=y] [--autounmask-write=n] [--oneshot]"
needs="[ebuild  N    ~] a/b-1.2-r3
${nl}The following keyword changes are necessary to proceed:
 (see \"package.accept_keywords\" in the portage(5) man page for more details)
# required by a/b (argument)
=a/b-1.2-r3 ~amd64
# required by a/b
=dev-c/lib-2d-1.0_p1:0::guru ~amd64
=a/b-2 ~amd64"
export EMERGE_FAILS=1  # as emerge does
export MERGES="[ebuild  N    ~] dev-c/lib-2d-1.0_p1:0::guru
[ebuild  N    ~] a/b-1.2-r3"
NEEDS=$needs expect 0 "" testing -j b
prints '  {"name": "a/b", "version": "1.2-r3", "keyword": "~amd64"},
  {"name": "dev-c/lib-2d", "version": "1.0_p1", "keyword": "~amd64"}'
NEEDS=$needs expect 0 "" testing -p b
says "dev-c/lib-2d ~amd64  (now 1.0_p1)"
NEEDS=$needs expect 1 "" testing b < /dev/null
says "Nothing was changed."
count=$((count + 1))
[ -e "$keywords" ] && { failed=$((failed + 1)); echo "FAIL: changed without asking"; }
NEEDS=$needs expect 0 "" testing -y b
same "## a${nl}a/b ~amd64$nl$nl## dev-c${nl}dev-c/lib-2d ~amd64"
for what in USE mask license; do
    NEEDS="$needs$nl${nl}The following $what changes are necessary to proceed:$nl>=x/y-1 abi_x86_32" expect 1 "" testing -j b
    says "abi_x86_32"
    says "Nothing was changed"
done
NEEDS="${needs%amd64}amd64$nl=x/live-9999 **" expect 1 "" testing -y b
says "no version for this kind of computer"
NEEDS='emerge: there are no ebuilds to satisfy "b".' expect 1 "" testing -j b
says "no ebuilds to satisfy"
unset EMERGE_FAILS
NEEDS="[ebuild  N     ] a/b-1" expect 0 "" testing b
says "Nothing to add"
NEEDS="[ebuild  N     ] a/b-1" expect 0 "" testing -j b
prints_nothing
expect 1 "" testing

# testing list and remove
expect 1 "" testing remove
expect 1 "" testing list a/b
rm -rf "$keywords"
expect 0 "" testing list -j
prints_nothing
expect 0 "" testing list
says "Nothing in"
expect 1 "" testing remove a/b
says "'a/b' is not in"
mkdir "$keywords"  # fails if it was created for nothing
mine="# mine
## overlay x
*/*::x ~amd64

## a
a/one ~amd64
a/two-d ~amd64 # why

## my b
b/one
=b/two-1.2-r1* **

## c
c/one ~amd64
# a note

## d
d/one ~amd64
>=d/two-1:0 ~amd64  ~arm64"
printf '%s\n' "$mine" > "$keywords/packages"
mkdir -p "$work/root/var/db/pkg/a/one-more-1" "$work/root/var/db/pkg/a/two-d-1.2-r3" "$work/root/var/db/pkg/b/two-3" \
    "$work/root/var/db/pkg/d/-MERGING-one-1" "$work/root/var/db/pkg/d/two-0_p1"
expect 0 "" testing list --json
prints '  {"name": "*/*::x", "keyword": "~amd64", "group": null, "installed": null},
  {"name": "a/one", "keyword": "~amd64", "group": "a", "installed": false},
  {"name": "a/two-d", "keyword": "~amd64", "group": "a", "installed": true},
  {"name": "b/one", "keyword": null, "group": "b", "installed": false},
  {"name": "=b/two-1.2-r1*", "keyword": "**", "group": "b", "installed": true},
  {"name": "c/one", "keyword": "~amd64", "group": "c", "installed": false},
  {"name": "d/one", "keyword": "~amd64", "group": "d", "installed": false},
  {"name": ">=d/two-1:0", "keyword": "~amd64  ~arm64", "group": "d", "installed": true}'
expect 0 "" testing list
says "a/one ~amd64  (not installed)"
expect 1 "" testing remove a/one a/two
expect 1 "" testing remove a/on
expect 1 "" testing remove "#"
expect 1 "" testing remove ""
same "$mine"  # all or nothing
expect 0 "" testing remove a/one
says "Nothing was uninstalled"
same "$(printf '%s' "$mine" | sed '/^a.one/d')"
expect 0 "" testing remove a/two-d b/one '=b/two-1.2-r1*' c/one d/one '>=d/two-1:0'
same "# mine
## overlay x
*/*::x ~amd64

## my b

## c
# a note"
expect 0 "" testing apply z/a
expect 0 "" testing remove z/a '*/*::x'
same "# mine
## overlay x

## my b

## c
# a note"
# USE flags
useflags=$work/root/etc/portage/package.use
same_use() {  # <wanted content>
    count=$((count + 1))
    printf '%s\n' "$1" | cmp - "$useflags/packages" && return
    failed=$((failed + 1))
    cat "$useflags/packages"
}
rm -rf "$keywords" "$useflags"
expect 0 "" use apply a/b::guru x -y A_b+c c/d abi_x86_32
same_use "## a${nl}a/b x -y A_b+c$nl${nl}## c${nl}c/d abi_x86_32"
expect 0 "" use apply a/b::guru y c/d abi_x86_32
same_use "## a${nl}a/b x A_b+c y$nl${nl}## c${nl}c/d abi_x86_32"
mine="## grub_platforms
a/grub -branding GRUB_PLATFORMS: -* efi-64
## all
*/* x
a/one foo # why
a/two  -foo  bar
a/two baz -qux # last
>=a/two-1 old"
printf '%s\n' "$mine" > "$useflags/packages"
expect 0 "" use apply a/grub themes a/one -foo a/two qux foo baz
same_use "## grub_platforms
a/grub -branding GRUB_PLATFORMS: -* efi-64
a/grub themes
## all
*/* x
a/one -foo # why
a/two  -foo  bar
a/two qux foo baz # last
>=a/two-1 old"
cp "$useflags/packages" "$work/before"
expect 1 "" use apply
expect 1 "" use apply a/b
for bad in "x y" "*" "-*" "--x" "X:" "a${nl}b" "#x"; do expect 1 "" use apply good/one x a/b "$bad"; done
for bad in a/b:: a/b::-x "a/b::x y" "a/b::x${nl}y"; do expect 1 "" use apply "$bad" x; done
expect 1 "" use remove a/one a/three
expect 1 "" use apply --remove a/one --testing a/one
count=$((count + 1))
cmp "$work/before" "$useflags/packages" || failed=$((failed + 1))  # all or nothing
# in the order of the categories and names, with the comments above them
printf '%s\n' "## b-c" "# for m" "b-c/m x" "" "# about d" "## d" "d/libB x" "# end" "" "## z" "z/z x" > "$useflags/packages"
expect 0 "" use apply b-c/a x b-c/n x b/x x d/libc x d/liba x dd/x x zz/x x
same_use "## b
b/x x

## b-c
b-c/a x
# for m
b-c/m x
b-c/n x

# about d
## d
d/liba x
d/libB x
# end
d/libc x

## dd
dd/x x

## z
z/z x

## zz
zz/x x"
cp "$work/before" "$useflags/packages"
# both files at once
expect 0 "" use apply --testing n/new::guru --use n/new::guru x
same "## n${nl}n/new ~amd64"
expect 0 "" use apply --remove --use a/two '>=a/two-1' --testing n/new
says_not "Error"
count=$((count + 1))
[ -s "$keywords/packages" ] && { failed=$((failed + 1)); echo "FAIL: keyword is still there"; }
same_use "## grub_platforms
a/grub -branding GRUB_PLATFORMS: -* efi-64
a/grub themes
## all
*/* x
a/one -foo # why

## n
n/new x"
# either both files or none
cp "$useflags/packages" "$work/before"
if [ "$(id -u)" != 0 ]; then  # root may write everywhere
    chmod 555 "$useflags"
    expect 1 "" use apply --testing n/new --use n/new y
    chmod 755 "$useflags"
    says "Cannot write"
    count=$((count + 1))
    [ ! -s "$keywords/packages" ] && cmp "$work/before" "$useflags/packages" && [ "$(ls -A "$keywords" "$useflags" | grep -c altpkg)" = 0 ] \
        || { failed=$((failed + 1)); echo "FAIL: only one file was written"; }
fi
# a later file that says the opposite
mkdir -p "$useflags/zz/inner"
printf 'n/new late -off VIDEO_CARDS: -* intel # -x\nn/other -x\n' > "$useflags/steam"
echo 'n/new -deep' > "$useflags/zz/inner/file"
echo 'n/new -x' | tee "$useflags/mine" "$useflags/zz/.hidden" > "$useflags/zz/old~"
expect 1 "" use apply n/new -late
says "package.use/steam says the opposite"
expect 1 "" use apply --testing n/new --use n/new off
expect 1 "" use apply n/new deep
says "package.use/zz/inner/file says the opposite"
expect 1 "" use apply n/new video_cards_amd
expect 1 "" use apply --json --use n/new deep
count=$((count + 1))
[ ! -s "$keywords/packages" ] && cmp "$work/before" "$useflags/packages" || { failed=$((failed + 1)); echo "FAIL: changed in spite of a later file"; }
expect 0 "" use apply n/new x late -off -deep video_cards_intel
NEEDS="The following USE changes are necessary to proceed:$nl>=n/new-1 deep$nl" MERGES='[ebuild  N     ] n/new-1::gentoo' expect 1 "" use -j n/new
says "package.use/zz/inner/file says the opposite"
rm -r "$useflags/steam" "$useflags/zz" "$useflags/mine"
cp "$work/before" "$useflags/packages"
mkdir -p "$work/root/var/db/pkg/a/one-1"
expect 0 "" use list --json
prints '  {"name": "a/grub", "use": "-branding GRUB_PLATFORMS: -* efi-64", "group": "a", "installed": false},
  {"name": "a/grub", "use": "themes", "group": "a", "installed": false},
  {"name": "*/*", "use": "x", "group": null, "installed": null},
  {"name": "a/one", "use": "-foo", "group": "a", "installed": true},
  {"name": "n/new", "use": "x", "group": "n", "installed": false}'
expect 0 "" use remove n/new a/grub
says "Nothing was uninstalled"
same_use "## grub_platforms
## all
*/* x
a/one -foo # why"
# what emerge asks for
unset MERGES
rm -r "$useflags" "$keywords"
needs="[binary   R    ] a/lib-1.2-r3-4:0/1::gentoo  USE=\"x*\"
[ebuild   R    ] a/use-2_p1:3::guru  USE=\"x* -y*\"
[binary  N     ] a/other-1-1::gentoo
[ebuild  N    ~] a/b-1.2-r3::guru

The following keyword changes are necessary to proceed:
 (see \"package.accept_keywords\" in the portage(5) man page for more details)
# required by a/b (argument)
=a/b-1.2-r3 ~amd64

The following USE changes are necessary to proceed:
 (see \"package.use\" in the portage(5) man page for more details)
# required by a/b-1.2-r3::guru
>=a/use-2_p1:3 x -y
# required by a/b-1.2-r3::guru
=a/use-1 z x"
export EMERGE_FAILS=1
NEEDS=$needs expect 0 "" use -j b
prints '  {"name": "a/b", "version": "1.2-r3", "repository": "guru", "keyword": "~amd64", "use": null, "rebuild": false, "source": "source"},
  {"name": "a/use", "version": "2_p1", "repository": "guru", "keyword": null, "use": "x -y z", "rebuild": true, "source": "source"},
  {"name": "a/lib", "version": "1.2-r3", "repository": "gentoo", "keyword": null, "use": null, "rebuild": true, "source": "binary"}'
NEEDS=$needs expect 0 "" use -p b
says "a/use x -y z"
says "a/use-2_p1  (built from source)"
says "a/lib-1.2-r3  (binary package)"
NEEDS=$needs expect 1 "" use b < /dev/null
says "Nothing was changed."
NEEDS=$needs expect 1 "" testing -y b
says "altpkg use"
count=$((count + 1))
[ -e "$keywords" ] || [ -e "$useflags" ] && { failed=$((failed + 1)); echo "FAIL: changed without asking"; }
NEEDS=$needs expect 0 "" use -y b c/d
says "Install with: altpkg install b c/d"
rm -r "$useflags" "$keywords"
NEEDS=$needs expect 0 "" use -y b
same "## a${nl}a/b ~amd64"
same_use "## a${nl}a/use x -y z"
for problem in "  The following REQUIRED_USE flag constraints are unsatisfied:" 'emerge: there are no ebuilds to satisfy "x/y".' \
    "section of the Gentoo Linux x86 Handbook (architecture is irrelevant):"; do
    PROBLEM=$problem NEEDS=$needs expect 1 "" use -y b
    says "emerge cannot install this"
done
NEEDS="$needs$nl${nl}The following license changes are necessary to proceed:$nl>=x/y-1 z" expect 1 "" use -y b
says ">=x/y-1 z"
unset EMERGE_FAILS
NEEDS="[ebuild   R    ] a/b-1" expect 0 "" use b
says "Nothing to add"
# the trial has the real configuration, the changes and the usual options
mkdir -p "$work/root/etc/portage/repos.conf"
echo "mine/x y" > "$useflags/mine"
export EMERGE_FAILS=1
MERGES="$needs$nl[binary  N     ] h/int-1.2-7::gentoo" HINT=flag NEEDS=$needs OPTS_VAR="--binpkg-respect-use=y" EMERGE_DEFAULT_OPTS="-v --binpkg-respect-use=y" \
    expect 0 "" use -p b
says "h/int flag"
says_not "h/other"
count=$((count + 1))
[ "$(cat "$log.opts")" = "-v --binpkg-respect-use=y" ] || { failed=$((failed + 1)); echo "FAIL: options of the trial"; }
count=$((count + 1))
[ "$(cat "$log.trial")" = "gnupg
make.conf
package.accept_keywords
package.use
repos.conf
package.use/mine
package.use/packages
package.use/zzzz-altpkg
a/use x -y z
h/int flag" ] || { failed=$((failed + 1)); echo "FAIL: trial"; cat "$log.trial"; }
# what only building needs is left out
MERGES="[ebuild  N    ~] a/b-1.2-r3::guru" NEEDS=$needs expect 0 "" use -j b
says_not "a/use"
# emerge can be right only in the trial
HINT=flag NEEDS='emerge: no' OPTS_VAR="--binpkg-respect-use=y" MERGES="[binary  N     ] h/int-1.2-7::gentoo" expect 0 "" use -j b
says '"name": "h/int", "version": "1.2", "repository": "gentoo", "keyword": null, "use": "flag"'
HINT="*" NEEDS=$needs expect 1 "" use -j b
says "emerge cannot install this"
unset EMERGE_FAILS
count=$((count + 1))
[ -z "$(ls "$TMPDIR")" ] || { failed=$((failed + 1)); echo "FAIL: trials are left"; }
# only 'yes' hides what emerge needs
respects() {  # <EMERGE_DEFAULT_OPTS> <what emerge gets>
    NEEDS= OPTS_VAR=$1 expect 0 "" use -j b
    count=$((count + 1))
    [ "$(cat "$log.opts")" = "$2" ] || { failed=$((failed + 1)); echo "FAIL: options '$1' became '$(cat "$log.opts")'"; }
}
respects "--jobs=4 --binpkg-respect-use=y --load-average=20" "--jobs=4 --load-average=20"
respects "--binpkg-respect-use y -k" "-k"
respects "--binpkg-respect-use --jobs=4" "--jobs=4"
respects "--jobs=4 --binpkg-respect-use=n" unset
respects "--binpkg-respect-use n" unset
respects "--binpkg-respect-user-patches=y" unset
respects "" unset

# what an installation would do
export MERGES='[ebuild  N    ~] a/new-1.2-r3:0/1::guru  USE="x [y]" 5 KiB
[binary     Ug   ] a/up-2-7:5::gentoo [1.9-r1:5::gentoo] USE="z" 1,024 KiB
[ebuild     UD   ] a/down-1::gentoo [2::gentoo]
[binary   Rg   ] a/again-3-r1-4::gentoo  USE="b"
[ebuild  NS    ] a/slot-4:4::gentoo [3:3::gentoo] USE=""
[blocks B      ] a/blocker ("a/blocker" is soft blocking a/new-1.2-r3)
Total: 5 packages'
expect 0 "emerge [--pretend] [--verbose] [--color=n] [--nospinner] [planned]" install -pj planned
prints '  {"name": "a/new", "version": "1.2-r3", "repository": "guru", "action": "new", "installed": null, "source": "source"},
  {"name": "a/up", "version": "2", "repository": "gentoo", "action": "update", "installed": "1.9-r1", "source": "binary"},
  {"name": "a/down", "version": "1", "repository": "gentoo", "action": "downgrade", "installed": "2", "source": "source"},
  {"name": "a/again", "version": "3-r1", "repository": "gentoo", "action": "reinstall", "installed": null, "source": "binary"},
  {"name": "a/slot", "version": "4", "repository": "gentoo", "action": "new", "installed": null, "source": "source"}'
expect 0 "emerge [--pretend] [--verbose] [--color=n] [--nospinner] [--getbinpkg] [--oneshot] [planned]" install -bpj1 planned
FAIL=emerge FAIL_CODE=1 expect 1 "emerge [--pretend] [--verbose] [--color=n] [--nospinner] [planned]" install -pj planned
says "emerge cannot install this"
says_not '"name"'
expect 1 "" install -j planned
says "only works together with '--pretend'"
ALTPKG_DISTRO=arch expect 1 "" install -pj planned
says "only supported on Gentoo"
unset MERGES
# only removes what is named, without the question of emerge but with ours about the entries
expect 0 "${R}emerge [--ask] [--verbose] [--depclean] [a] [b] [--ask=n]" remove a b -- --ask=n

# entries of removed packages
printf 'x/gone ~amd64\nx/gone-2 ~amd64\n~y/gone-1.2 ~amd64\na/one ~amd64\n' > "$keywords/packages"
printf 'x/gone a b\nx/gone c\nx/stays d\n' > "$useflags/packages"
removes() {  # <answer> <altpkg arguments...>
    answer=$1
    shift
    printf '%s\n' "$answer" > "$work/answer"
    expect 0 "$asked" "$@" < "$work/answer"
}
asked="${R}emerge [--ask] [--verbose] [--depclean] [one]"
removes y remove one
says_not "still there"  # it is still installed
asked="${R}emerge [--ask] [--verbose] [--depclean] [gone]"
removes n remove gone
says "x/gone ~amd64"
says "x/gone a b"
says "~y/gone-1.2 ~amd64"
says_not "gone-2"
says_not "stays"
says "They stay."
asked="${R}emerge [--ask=n] [--verbose] [--depclean] [x/gone]"
expect 0 "$asked" remove -y x/gone
says_not "still there"
asked="emerge [--pretend] [--verbose] [--depclean] [x/gone]"
expect 0 "$asked" remove -p x/gone
says_not "still there"
asked="${R}emerge [--ask] [--verbose] [--depclean] [x/gone]"
removes y remove x/gone
says "Removed."
same "x/gone-2 ~amd64${nl}~y/gone-1.2 ~amd64${nl}a/one ~amd64"
same_use "x/stays d"
FAIL=emerge expect 1 "$asked" remove x/gone
says_not "still there"
rm -r "$keywords" "$useflags" "$work/root/var/db/pkg/a/one-1"

mkdir -p "$keywords"
rm -r "$work/root/etc/portage" "$work/root/var/db/pkg/a" "$work/root/var/db/pkg/b" "$work/root/var/db/pkg/d"

# altpkg can still remove its own entries after it was removed
mkdir -p "$keywords"
echo 'gone/x ~amd64' > "$keywords/packages"
cp "$altpkg" "$work/gone"
echo y > "$work/answer"
real=$altpkg altpkg=$work/gone
GONE=$work/gone expect 0 "${R}emerge [--ask] [--verbose] [--depclean] [gone/x]" remove gone/x < "$work/answer"
altpkg=$real
says "Removed."
count=$((count + 1))
[ ! -e "$work/gone" ] && [ ! -s "$keywords/packages" ] || { failed=$((failed + 1)); echo "FAIL: the entry of altpkg is left"; }
rm -r "$work/root/etc/portage"

# settings
conf=$work/root/etc/altpkg/altpkg.conf gui=$work/root/etc/altpkg/gui/gui.conf
expect 0 "" settings
says "keep_kernels = 2  (1 to 20)"
says "gui.language = auto  (auto en pl)"
mkdir -p "$work/root/etc/altpkg"
cp "$(dirname "$0")/../data/altpkg.conf" "$conf"
cp "$work/out" "$work/defaults"
expect 0 "" settings  # the file we install has the defaults and no mistakes
count=$((count + 1))
cmp "$work/out" "$work/defaults" || failed=$((failed + 1))
count=$((count + 1))
for name in packages root_command clean_kernels keep_kernels cache_hours aur; do
    grep -q "^$name = " "$conf" || { failed=$((failed + 1)); echo "FAIL: $name is not in altpkg.conf"; }
done
printf '# mine\n\n packages=binary   # why\nkeep_kernels = 5\nkeep_kernels = 3\n;x\nnonsense\naur = maybe\nfoo = 1\ncache_hours = 721\nroot_command = doas' > "$conf"
expect 0 "" settings
says "packages = binary"
says "keep_kernels = 3 "
says "altpkg.conf, line 7: expected"
says "line 8: wrong value"
says "aur = yes"
says "line 9: unknown setting"
says "line 10: wrong value"
says "root_command = doas"
if [ "$(id -u)" != 0 ]; then  # root needs neither
    expect 1 "" install a
    says "'doas' not found"
fi
# the rest of a very long line is no setting
{ printf '# %01021dclean_kernels = yes\nkeep_kernels = 4\nx = 1\n' 0; } > "$work/long.conf"
mv "$conf" "$work/short.conf"; mv "$work/long.conf" "$conf"
expect 0 "" settings
says "clean_kernels = no"
says "keep_kernels = 4 "
says "line 3: unknown setting"
mv "$work/short.conf" "$conf"
cp "$conf" "$work/before"
for bad in packages packages= packages=x "packages=auto binary" keep_kernels=0 keep_kernels=21 keep_kernels=1x \
    keep_kernels=-1 keep_kernels=99999999999 =1 x=1 language=pl "aur=yes
x" gui.language=de; do
    expect 1 "" settings apply aur=no "$bad"
done
expect 1 "" settings set
expect 1 "" settings nope
expect 1 "" settings --json x
count=$((count + 1))
cmp "$conf" "$work/before" || failed=$((failed + 1))
mask=$(umask); umask 077
expect 0 "" settings apply packages=source keep_kernels=7 gui.language=pl gui.show_held=no
umask "$mask"
count=$((count + 1))
[ "$(stat -c %a "$work/root/etc/altpkg/gui")" = 755 ] || { failed=$((failed + 1)); echo "FAIL: only root can read the settings"; }
count=$((count + 1))
printf '# mine\n\n packages=source   # why\nkeep_kernels = 7\nkeep_kernels = 7\n;x\nnonsense\naur = maybe\nfoo = 1\ncache_hours = 721\nroot_command = doas\n' > "$work/wanted"
cmp "$conf" "$work/wanted" || failed=$((failed + 1))
count=$((count + 1))
printf 'show_held = no\nlanguage = pl\n' | cmp - "$gui" || failed=$((failed + 1))
count=$((count + 1))
[ "$(ls -A "$work/root/etc/altpkg" "$work/root/etc/altpkg/gui" | grep -c XXX)$(stat -c %a "$conf" "$gui" | tr -d '\n')" = 0644644 ] \
    || { failed=$((failed + 1)); echo "FAIL: files of the settings"; }
JSON=1 expect 0 "" settings --json
says '{"name": "packages", "value": "source", "default": "auto", "choices": ["auto", "binary", "source"]},'
says '{"name": "keep_kernels", "value": "7", "default": "2", "min": 1, "max": 20},'
says '{"name": "gui.language", "value": "pl", "default": "auto"'
# 'set' goes through sudo
printf 'root_command = sudo\n' > "$conf"
expect 0 "" settings set aur=no
count=$((count + 1))
printf 'root_command = sudo\naur = no\n' | cmp - "$conf" || failed=$((failed + 1))

printf 'packages = source\n' > "$conf"
expect 0 "${R}emerge [--ask] [--verbose] [--getbinpkg=n] [--usepkg=n] [a]" install a
expect 0 "${R}emerge [--ask] [--verbose] [--getbinpkg] [a]" install -b a
printf 'packages = binary\n' > "$conf"
expect 0 "${R}emerge [--ask] [--verbose] [--getbinpkg] [--update] [--deep] [--newuse] [@world]" upgrade
expect 0 "${R}emerge [--ask] [--verbose] [--getbinpkg=n] [--usepkg=n] [a]" install -s a
# the plan uses the same flags
JSON=1 NEWER='a/b\n' expect 0 "$updates" list -ju
says '"name": "a/b"'
rm -r "$work/root/etc/altpkg"

# configuration files
expect 1 "" config -p
says "No configuration files are waiting."
JSON=1 expect 1 "" config -j
says "[]"
mkdir -p "$work/root/etc/x y"
touch "$work/root/etc/._cfg0000_b" "$work/root/etc/x y/._cfg0001_a b" "$work/root/etc/._cfg0000_" "$work/root/etc/other"
expect 0 "" config --pretend
says "$work/root/etc/b"
says "$work/root/etc/x y/a b"
JSON=1 expect 0 "" config -j
prints "  {\"file\": \"$work/root/etc/b\", \"update\": \"$work/root/etc/._cfg0000_b\"},
  {\"file\": \"$work/root/etc/x y/a b\", \"update\": \"$work/root/etc/x y/._cfg0001_a b\"}"
PROTECT=/nope expect 1 "" config -p
expect 0 "${R}dispatch-conf" config
FAIL=dispatch-conf expect 1 "${R}dispatch-conf" config
expect 1 "" config a
expect 1 "" config -y

# clean: du and find are fake too, nothing is ever deleted
export FAKE=$work/fake
mkdir -p "$FAKE/portage/a" "$FAKE/binpkgs"
preview="du [-sh] [$FAKE/portage/]${nl}eclean-dist [--deep] [--pretend]${nl}eclean-pkg [--deep] [--pretend]"
cleaned="${R}find [$FAKE/portage/] [-xdev] [-mindepth] [1] [-delete]$nl${R}eclean-dist [--deep]$nl${R}eclean-pkg [--deep]"
expect 0 "$preview" clean -p
PGREP=0 expect 0 "$preview" clean -p
expect 0 "$preview$nl${R}eclean-kernel [--num] [2] [--pretend]" clean -pk
expect 0 "$cleaned" clean -y
expect 0 "$cleaned$nl${R}eclean-kernel [--num] [2]" clean -y --kernels
mkdir -p "$work/root/etc/altpkg"
printf 'clean_kernels = yes\nkeep_kernels = 4\n' > "$work/root/etc/altpkg/altpkg.conf"
expect 0 "$cleaned$nl${R}eclean-kernel [--num] [4]" clean -y
expect 0 "$cleaned" clean -y --no-kernels
rm -r "$work/root/etc/altpkg"
expect 0 "$cleaned" clean -yK
expect 1 "$preview" clean < /dev/null
says "Nothing was deleted"
echo n > "$work/no"; echo y > "$work/yes"; echo > "$work/enter"
expect 1 "$preview" clean < "$work/no"
expect 1 "$preview" clean < "$work/enter"
says "=== 3/3 Binary packages ==="
says "Delete everything listed above?"
PACKAGES=">>> Your packages directory was already clean."
export PACKAGES
confirmed="$preview$nl${R}du [-sh] [$FAKE/portage/]$nl$cleaned"
expect 0 "$confirmed" clean < "$work/yes"
says "1/3 Build files: freed 8,0K"
says "2/3 Source archives: freed 5.3 M (files: 18)"
says "3/3 Binary packages: nothing to delete"
says_not "a.tar.gz"
PACKAGES=" [  328.3 M ] Total space from 134 files were freed in the packages directory
 [    1.0 K ] 2 invalid binpkgs were removed from the packages directory"
expect 0 "$confirmed" clean < "$work/yes"
says "3/3 Binary packages: freed 328.3 M (files: 134), freed 1.0 K (invalid files: 2)"
expect 0 "$cleaned" clean -y  # without a preview it shows the files
says "a.tar.gz"
unset PACKAGES
rmdir "$FAKE/portage/a"
expect 0 "${preview#*"$nl"}$nl${cleaned#*"$nl"}" clean < "$work/yes"
says "Nothing to delete."
says "1/3 Build files: nothing to delete"
mkdir "$FAKE/portage/a"
PGREP=0 expect 1 "" clean -y
says "process 7 python emerge -a x-p --deep"
PGREP=0 PROCS="7 python emerge --pretend @world
8 python emerge a" expect 1 "" clean -y
says "process 8"
says "emerge is running"
PGREP=0 expect 1 "" clean < "$work/yes"
PGREP=3 expect 1 "" clean -y
# previews do not use the files
PGREP=0 PROCS="7 python emerge --pretend --color=n @world
8 python emerge -vp a" expect 0 "$cleaned" clean -y
TMPDIR_VAR= expect 1 "" clean -y
TMPDIR_VAR=relative expect 1 "" clean -y
FAIL=eclean-dist expect 1 "du [-sh] [$FAKE/portage/]${nl}eclean-dist [--deep] [--pretend]" clean < "$work/yes"
rmdir "$FAKE/portage/a" "$FAKE/portage" "$FAKE/binpkgs"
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
expect 0 "${R}apt [install] [--only-upgrade] [a] [b]" upgrade a b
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
expect 0 "apt [list] [--upgradable]" list -u
expect 0 "dpkg [-L] [a]" files a
expect 0 "dpkg [-S] [/bin/ls]" owner /bin/ls
MERGED=1 expect 0 "dpkg [-S] [/usr/bin/ls]" owner /bin/ls
expect 0 "apt-cache [rdepends] [--installed] [a]" depends a
expect 0 "apt-get [clean] [--simulate]" clean -p
expect 0 "${R}apt-get [clean]" clean -y
expect 1 "apt-get [clean] [--simulate]" clean < "$work/no"
expect 1 "" clean -k
says "only supported on Gentoo"
expect 1 "" config
says "not supported on Debian"
expect 1 "" overlay list
says "only supported on Gentoo"
expect 1 "" install -b a
says "only supported on Gentoo"
FAIL=apt FAIL_CODE=100 expect 100 "${R}apt [install] [a]" install a

export JSON=1
query='dpkg-query [-W] [-f] [${db:Status-Status}\t${Package}\t${Version}\t${Homepage}\t${Section}\t${binary:Summary}\n]'
show="apt-cache [show] [--no-all-versions]"
ab='"homepage": "https://ab", "description":'
zz='  {"name": "zz", "installed": [], "installed_from": null, "available": "9", "available_from": null, "repository": null, "homepage": null, "description": "Long zz"}'
expect 0 "apt-cache [search] [a]$nl$show [zz] [ab]$nl$query" search -j a
prints "$zz,
  {\"name\": \"ab\", \"installed\": [\"1.0\"], \"installed_from\": null, \"available\": \"1.1\", \"available_from\": null, \"repository\": null, $ab \"Long ab\"}"
expect 0 "apt-cache [search] [--names-only] [^a\+\$]$nl$show [zz] [ab]$nl$query" search -je a+
expect 0 "$query$nl$show [ab] [local]" list -j
prints "  {\"name\": \"ab\", \"installed\": [\"1.0\"], \"installed_from\": null, \"available\": \"1.1\", \"available_from\": null, \"repository\": null, $ab \"Short ab\", \"category\": \"games\"},
  {\"name\": \"local\", \"installed\": [\"3\"], \"installed_from\": null, \"available\": null, \"available_from\": null, \"repository\": null, \"homepage\": null, \"description\": \"Not in apt\"}"
expect 0 "$query$nl$show [ab] [local]" list -j --upgradable
prints "  {\"name\": \"ab\", \"installed\": [\"1.0\"], \"installed_from\": null, \"available\": \"1.1\", \"available_from\": null, \"repository\": null, $ab \"Short ab\", \"category\": \"games\"}"
expect 0 "$query [*a*]$nl$show [ab] [local]" search -ij a
expect 0 "$show [ab]$nl$query" info -j ab
expect 0 "apt-cache [dumpavail]$nl$query" category games
says "ab [installed] - The ab"
says "zz - "
expect 1 "apt-cache [dumpavail]$nl$query" category -j office
expect 1 "" testing a
says "only supported on Gentoo"
expect 0 "apt-cache [search] [many]${nl}apt-cache [dumpavail]$nl$show [local]$nl$query" search -j many
says '"name": "zz", "installed": [], "installed_from": null, "available": "9", "available_from": null'
says '"name": "p199", "installed": [], "installed_from": null, "available": "199", "available_from": null'
says '"name": "local", "installed": ["3"], "installed_from": null, "available": "3", "available_from": null'
count=$((count + 1))
[ "$(grep -c '"name"' "$work/out")" = 202 ] || { echo "FAIL: not 202 packages"; failed=$((failed + 1)); }
expect 1 "" search -ijd a
FAIL=apt-cache FAIL_CODE=100 expect 100 "$show [a]$nl$query" info -j a
says "[]"
unset JSON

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
expect 0 "${R}pacman [-S] [aur]" upgrade aur
says "partial upgrades"
expect 1 "" upgrade aur b
says "'b' is not installed"
expect 0 "pacman [-Su] [--print] [--print-format] [%n %v]" upgrade -p
expect 0 "pacman [-Ss] [a]" search a
expect 0 'pacman [-Ss] [^g\+\+$]' search -e g++
expect 0 "pacman [-Qs] [a]" search -i a
expect 0 "pacman [-Si] [a]" info a
expect 0 "pacman [-Qi] [aur]" info aur
expect 0 "pacman [-Q]" list
expect 0 "pacman [-Qu]" list -u
expect 0 "pacman [-Ql] [a]" files a
expect 0 "pacman [-Qo] [/bin/ls]" owner /bin/ls
expect 0 "pactree [--reverse] [--depth] [1] [a]" depends a
expect 0 "" config -p
says "/etc/a$nl/etc/b.conf"
JSON=1 expect 0 "" config -j
prints '  {"file": "/etc/a", "update": "/etc/a.pacsave"},
  {"file": "/etc/b.conf", "update": "/etc/b.conf.pacnew"}'
expect 0 "${R}pacdiff" config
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
export JSON=1
ab='  {"name": "ab", "installed": ["1-1"], "installed_from": "pacman", "available": "2-1", "available_from": "pacman", "repository": "core", "homepage": null, "description": "The ab"}'
zz='  {"name": "zz", "installed": [], "installed_from": null, "available": "9-1", "available_from": "pacman", "repository": "extra", "homepage": null, "description": "The zz"}'
expect 0 "pacman [-Ss] [--color] [never] [a]${nl}pacman [-Q]" search -j a
prints "$ab,$nl$zz"
expect 0 "pacman [-Ss] [--color] [never] [^zz\$]${nl}pacman [-Q]" search -je zz
prints "$zz"
expect 0 "pacman [-Qs] [--color] [never] [a]${nl}pacman [-Qi] [--color] [never] [ab]${nl}pacman [-Sl]" \
    search -ij a
says '"repository": "core", "homepage": "https://ab"'
expect 0 "pacman [-Qi] [--color] [never]${nl}pacman [-Sl]" list -j
prints '  {"name": "ab", "installed": ["1-1"], "installed_from": "pacman", "available": "2-1", "available_from": "pacman", "repository": "core", "homepage": "https://ab", "description": "The ab"},
  {"name": "local", "installed": ["3-1"], "installed_from": "aur", "available": null, "available_from": null, "repository": null, "homepage": null, "description": null}'
expect 0 "pacman [-Qu] [--color] [never]${nl}pacman [-Qi] [--color] [never] [ab] [local]${nl}pacman [-Sl]" list -ju
prints '  {"name": "ab", "installed": ["1-1"], "installed_from": "pacman", "available": "2-1", "available_from": "pacman", "repository": "core", "homepage": "https://ab", "description": "The ab"},
  {"name": "local", "installed": ["3-1"], "installed_from": "aur", "available": "4-1", "available_from": "aur", "repository": null, "homepage": null, "description": null}'
NOTHING=1 expect 1 "pacman [-Qu] [--color] [never]" list -ju
says "[]"
expect 0 "pacman [-Qu] [--color] [never]${nl}pacman [-Qi] [--color] [never] [ab] [local] [held]${nl}pacman [-Sl]" list -jua
says '"name": "held", "installed": ["1-1"], "installed_from": "aur", "available": "2-1"'
says '"held": true, "held_by": []}'
expect 0 "pacman [-Si] [--color] [never] [zz]${nl}pacman [-Q]" info -j zz
prints '  {"name": "zz", "installed": [], "installed_from": null, "available": "9-1", "available_from": "pacman", "repository": "extra", "homepage": "https://zz", "description": "The long zz"}'
expect 0 "pacman [-Qi] [--color] [never] [aur]${nl}pacman [-Sl]" info -j aur
unset JSON
cp "$work/stub" "$work/bin/yay"
if [ -n "$R" ]; then
    expect 1 "" category games
    says "not supported on Arch"
    expect 1 "" news
    expect 0 "yay [-S] [a]" install a
    mkdir -p "$work/root/etc/altpkg"
    echo "aur = no" > "$work/root/etc/altpkg/altpkg.conf"
    expect 0 "${R}pacman [-S] [a]" install a
    rm -r "$work/root/etc/altpkg"
    expect 0 "yay [-Syu]" upgrade
    expect 0 "yay [-Ss] [a]" search a
    NOTHING=1 expect 1 "" search a
    says "No matches found"
    expect 0 "" search -e a
    says "this one"
    grep -q "not this" "$work/out" && { echo "FAIL: inexact match"; failed=$((failed + 1)); }
    expect 1 "" search -e b
    JSON=1 expect 0 "yay [-Ss] [--color] [never] [zz]${nl}pacman [-Q]" search -je zz
    JSON=1 expect 0 "yay [-Si] [--color] [never] [zz]${nl}pacman [-Q]" info -j zz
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
