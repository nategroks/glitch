#!/usr/bin/env bash
# Regression test: an unknown option, a stray argument, or a missing or invalid value stops
# glitch with a message and exit status 2, before it fetches or draws anything; good
# command lines still run. Offline: TERM=dumb and a throwaway home.
#
# usage: tests/options.sh [path/to/glitch]
set -u

BIN=$(realpath "${1:-./glitch}")
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/home/.config/glitch"
printf 'NET_IMAGES=0\nFAST=1\nNET_STATS=0\n' >"$T/home/.config/glitch/glitch.config"

pass=0 fail=0

# expect RC STDERR_PATTERN ARGS... (STDERR_PATTERN "" wants stderr empty)
expect() {
    local want_rc=$1 want_err=$2 rc
    shift 2
    env -i PATH="$PATH" HOME="$T/home" TERM=dumb "$BIN" "$@" >"$T/out" 2>"$T/err"
    rc=$?
    local why=
    [ "$rc" -eq "$want_rc" ] || why="exit $rc, want $want_rc"
    if [ -n "$want_err" ]; then
        grep -q -- "$want_err" "$T/err" || why="$why; stderr lacks '$want_err'"
    elif [ -s "$T/err" ]; then
        why="$why; stderr not empty: $(head -1 "$T/err")"
    fi
    # a usage error writes nothing to standard output
    if [ "$want_rc" -eq 2 ] && [ -s "$T/out" ]; then why="$why; stdout not empty"; fi
    if [ -n "$why" ]; then
        echo "FAIL glitch $*: ${why#; }"
        fail=$((fail + 1))
    else
        pass=$((pass + 1))
    fi
}

# bad command lines
expect 2 "unknown option '--bogus'" --bogus
expect 2 "unknown option '--bogus'" --once --bogus
expect 2 "unknown option '-x'" -x
expect 2 "unexpected argument 'foo'" foo
expect 2 "unexpected argument '-'" -
expect 2 "unexpected argument 'entropy'" --once entropy
for opt in --speed --duration --shape --noise --char --ca --image-url; do
    expect 2 "missing value for option '$opt'" --once "$opt"
done
for v in abc 0 -1 12x '' 4294968; do
    expect 2 "--speed takes milliseconds" --speed "$v" --once
done
for v in abc -5 1e3 '' 99999999999999999999; do
    expect 2 "--duration takes milliseconds" --duration "$v" --once
done
expect 2 "unknown option '--bogus'" --fetch-only --bogus # checked before fetching
grep -q 'fetched' "$T/out" && { echo "FAIL --fetch-only --bogus fetched"; fail=$((fail + 1)); }
expect 2 "Try 'glitch --help'" --bogus

# good command lines
expect 0 "" --once
expect 0 "" --speed 1 --duration 0 --once
expect 0 "" --speed 4294967 --duration 5 --once
expect 0 "" --shape whatever --once
expect 0 "" --char -h --once # -h is --char's value
expect 0 "" --ca life --noise lattice --no-wolf --fast --no-net-stats --once
expect 0 "" --image-url https://127.0.0.1:9/x.png --fast --once
expect 0 "" --fetch-only
expect 0 "" --bogus --help # --help wins wherever it is
expect 0 "" -h
expect 0 "" gen-pass 20
grep -q 'Usage: glitch' <(env -i PATH="$PATH" HOME="$T/home" "$BIN" --nope --help) ||
    { echo "FAIL --nope --help printed no usage"; fail=$((fail + 1)); }

echo "options: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
