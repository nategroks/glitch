#!/usr/bin/env bash
# Regression test: COLOR_CONFIG names the palette glitch uses, even with an image to sample,
# and glitch writes to no palette file then; without it, glitch takes the palette from the
# image and keeps it in ~/.config/glitch/color.config. Offline, in throwaway homes.
#
# usage: tests/palette.sh [path/to/glitch]
set -u

BIN=$(realpath "${1:-./glitch}")
HERE=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

pass=0 fail=0
ok() { pass=$((pass + 1)); }
bad() { echo "FAIL $*"; fail=$((fail + 1)); }

# a home with one variant image; glitch.config gets the extra lines given
mkhome() {
    local h="$T/$1"
    shift
    mkdir -p "$h/.config/glitch/variants"
    cp "$HERE/../demo.png" "$h/.config/glitch/variants/spiral.png"
    printf 'NET_IMAGES=1\nFAST=1\nNET_STATS=0\nWOLF=0\n' >"$h/.config/glitch/glitch.config"
    for line in "$@"; do printf '%s\n' "$line" >>"$h/.config/glitch/glitch.config"; done
}

# run HOME -> OUT (the frame), ERR (stderr), RC
run() {
    OUT=$(env -i PATH="$PATH" HOME="$T/$1" TERM=xterm-256color GLITCH_DEBUG=1 \
        "$BIN" --once 2>"$T/err")
    RC=$?
    ERR=$(cat "$T/err")
}

palette='BG1=#112233
BG2=#223344
BG3=#334455
BG4=#445566
FG_DIS=#aabbcc'
printf '%s\n' "$palette" >"$T/mine.config"

# 1. COLOR_CONFIG names a file: its palette, no sampling, nothing written
mkhome own "COLOR_CONFIG=$T/mine.config"
run own
[ "$RC" -eq 0 ] && ok || bad "own palette: exit $RC"
# every background drawn is one of BG1..BG4 (rows take them in a random order)
bgs=$(printf '%s' "$OUT" | grep -o '48;2;[0-9;]*m' | sort -u)
others=$(printf '%s\n' "$bgs" | grep -v -x -e '48;2;17;34;51m' -e '48;2;34;51;68m' \
    -e '48;2;51;68;85m' -e '48;2;68;85;102m')
[ -n "$bgs" ] && [ -z "$others" ] && ok ||
    bad "own palette: backgrounds drawn '$(echo $bgs)' are not all from the file"
[[ $ERR != *'palette: sampling'* ]] && ok || bad "own palette: sampled the image anyway"
[ "$(cat "$T/mine.config")" = "$palette" ] && ok || bad "own palette: the file was changed"
[ ! -e "$T/own/.config/glitch/color.config" ] && ok || bad "own palette: wrote the default color.config"

# 2. COLOR_CONFIG names the default path: hand edits survive an image
mkhome edited "COLOR_CONFIG=$T/edited/.config/glitch/color.config"
printf '%s\n' "$palette" >"$T/edited/.config/glitch/color.config"
run edited
[ "$(cat "$T/edited/.config/glitch/color.config")" = "$palette" ] && ok ||
    bad "edited default: hand edits overwritten"

# 3. COLOR_CONFIG names a missing file: one warning, the image's palette, nothing written
mkhome missing "COLOR_CONFIG=$T/missing.config"
run missing
[ "$RC" -eq 0 ] && ok || bad "missing palette: exit $RC"
[[ $ERR == *"COLOR_CONFIG: cannot read $T/missing.config"* ]] && ok ||
    bad "missing palette: no warning"
[[ $ERR == *'palette: sampling'* ]] && ok || bad "missing palette: no fallback to the image"
[ ! -e "$T/missing.config" ] && [ ! -e "$T/missing/.config/glitch/color.config" ] && ok ||
    bad "missing palette: wrote a palette file"

# 4. no COLOR_CONFIG: the image's palette, kept in the default color.config
mkhome sampled
run sampled
[[ $ERR == *'palette: sampling'* ]] && ok || bad "sampled: did not sample the image"
grep -q '^# Auto-generated from .*spiral.png' "$T/sampled/.config/glitch/color.config" 2>/dev/null &&
    ok || bad "sampled: default color.config not written"

echo "palette: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
