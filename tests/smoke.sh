#!/bin/sh
# Runs altpkg against the real package manager. Installs and removes packages,
# so use it only in a throwaway Debian or Arch container, as root.
# Usage: ALTPKG_SMOKE=1 tests/smoke.sh path/to/altpkg

[ "$ALTPKG_SMOKE" = 1 ] || { echo "Set ALTPKG_SMOKE=1 to change this system."; exit 1; }
altpkg=$(realpath "$1") || exit 1
out=$(mktemp) || exit 1
trap 'rm -f "$out"' EXIT
failed=0

# check <exit code> <text in output, or ""> <altpkg arguments...>
check() {
    code=$1 text=$2
    shift 2
    "$altpkg" "$@" > "$out" 2>&1 < /dev/null
    got=$?
    if [ "$got" = "$code" ] && { [ -z "$text" ] || grep -qF -- "$text" "$out"; }; then
        echo "ok: $*"
    else
        failed=$((failed + 1))
        echo "FAIL: $* (exit code $got, expected $code and '$text')"
        tail -n 20 "$out"
    fi
}
# json <jq condition on the array> <altpkg arguments...>; needs jq
json() {
    condition=$1
    shift
    if "$altpkg" "$@" --json > "$out" 2> /dev/null < /dev/null && jq -e "$condition" "$out" > /dev/null; then
        echo "ok: $* --json"
    else
        failed=$((failed + 1))
        echo "FAIL: $* --json is not: $condition"
        head -n 20 "$out"
    fi
}
present() { [ -x /usr/bin/jq ] || { failed=$((failed + 1)); echo "FAIL: jq is missing"; }; }
absent() { [ -x /usr/bin/jq ] && { failed=$((failed + 1)); echo "FAIL: jq is still there"; }; }

# upgradable <number>: the JSON list has that many packages
upgradable() {
    got=$("$altpkg" list --upgradable --json 2> /dev/null | grep -c '"name"')
    if [ "$got" = "$1" ]; then
        echo "ok: list --upgradable --json ($got)"
    else
        failed=$((failed + 1))
        echo "FAIL: list --upgradable --json: $got packages, expected $1"
    fi
}

if command -v pacman > /dev/null; then
    lib=oniguruma nopkg=1
    check 0 "partial upgrades" update
    upgradable "$(pacman -Qu | grep -vcF '[ignored]')"
    check 0 "" upgrade -y
    upgradable 0
    check 0 "" install -y pacman-contrib
else
    lib=libjq1 nopkg=100
    check 0 "" update
    upgradable "$(apt list --upgradable 2> /dev/null | grep -c /)"
    check 0 "" upgrade -y
fi
check 0 "" upgrade -p
check 0 "jq" install -p jq
absent
check 1 "" install jq    # no answer to the prompt
absent
check 0 "" install -y jq
present
check 0 "" upgrade -y jq
check $nopkg "zzznope" upgrade jq zzznope
check 0 "jq" search jq
check 0 "jq" search -e jq
check 0 "jq" search -i jq
check 1 "" search zzznope
check 1 "" search -i zzznope
check 0 "jq" info jq
check 0 "jq" list
full='.installed[0] != null and .available == .installed[0] and .description != null and (.homepage | startswith("http"))'
json "length == 1 and .[0].name == \"jq\" and (.[0] | $full)" info jq
json "any(.[]; .name == \"jq\" and $full)" list
json "any(.[]; .name == \"jq\" and $full)" search -i jq
json 'any(.[]; .name == "jq" and .installed[0] != null and .available == .installed[0])' search jq
json 'length == 1 and .[0].name == "jq"' search -e jq
json 'length == 1 and .[0].installed == [] and .[0].available != null and .[0].description != null' info nano
json 'length > 5000' search .
if command -v pacman > /dev/null; then
    json '.[0].installed_from == "pacman" and .[0].available_from == "pacman"' info jq
    check 0 "arch" distro
else
    json '.[0].installed_from == null and .[0].available_from == null' info jq
    check 0 "debian" distro
fi
check 1 "[]" search --json zzznope
check 0 "/usr/bin/jq" files jq
check 0 "jq" owner /usr/bin/jq
check 0 "coreutils" owner /bin/ls
check 0 "coreutils" owner /usr/bin/ls
check 0 "jq" depends $lib
check 0 "$lib" purge -p jq
present
check 0 "" purge -y jq
absent
check 1 "" files $lib
check 0 "" install -y1 jq
present
check 0 "" purge -y      # jq is an orphan now
absent
check 0 "" purge -y
check 0 "" clean -p
check 1 "Nothing was deleted" clean    # no answer to the prompt
check 0 "" clean -y
check $nopkg "" install -y zzznope

echo "$failed failed"
[ "$failed" = 0 ]
