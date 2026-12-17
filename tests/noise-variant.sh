#!/usr/bin/env bash
# Regression test: --noise, GLITCH_NOISE and GLITCH_VARIANT get the noise set and the
# variant image they name, whatever else is in the variant directory and in whatever
# order the directory lists it. Offline: it runs glitch --once in throwaway homes.
#
# usage: tests/noise-variant.sh [path/to/glitch]
set -u

BIN=$(realpath "${1:-./glitch}")
HERE=$(cd "$(dirname "$0")" && pwd)
PNG="$HERE/../demo.png"
RUNS=8 # each case repeats: the variant pick is random
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

pass=0 fail=0

# A home with three variant images; NET_IMAGES=0 lets any of them be picked, NET_IMAGES=1
# only those named after a noise set (spiral, hourshape). spiral draws with "@o",
# hourshape with "H8" and lattice with "-|": no glyph in common. A frame now and then
# draws no glyphs at all (1 to 3 in 100); it counts as no evidence either way.
mkhome() {
    local h="$T/$1"
    mkdir -p "$h/.config/glitch/variants"
    printf 'NET_IMAGES=%s\nFAST=1\nNET_STATS=0\nWOLF=0\nCA=off\nDOTS=0\n' "$2" \
        >"$h/.config/glitch/glitch.config"
    for v in spiral hourshape photo; do cp "$PNG" "$h/.config/glitch/variants/$v.png"; done
}

# run HOME "ENV=... ..." "ARGS ..." -> sets GLYPHS (the field's glyph set, sorted) and
# IMAGE (the variant image the palette came from, or none)
run() {
    local out
    # shellcheck disable=SC2086 # ENV and ARGS are lists of plain words
    out=$(env -i PATH="$PATH" HOME="$T/$1" TERM=xterm-256color COLUMNS=100 GLITCH_DEBUG=1 \
        $2 "$BIN" --once $3 2>"$T/err") || { GLYPHS="(exit $?)"; IMAGE=; return; }
    GLYPHS=$(printf '%s\n' "$out" | sed 's/\x1b\[[0-9;?]*[A-Za-z]//g' | cut -c1-14 |
        tr -d ' \n' | grep -o . | sort -u | tr -d '\n')
    IMAGE=$(sed -n 's#.*palette: sampling .*/variants/\([a-z]*\)\.png.*#\1#p' "$T/err" | head -1)
    IMAGE=${IMAGE:-none}
}

# glyphs_in GLYPHS SET: every glyph drawn is from SET ("*" takes any; none drawn passes)
glyphs_in() {
    [ "$2" = '*' ] && return 0
    [[ -z ${1//[$2]/} ]]
}

# check NAME HOME ENV ARGS WANT_GLYPHS WANT_IMAGE ("*" matches anything)
check() {
    local name=$1 home=$2 envs=$3 args=$4 want_g=$5 want_i=$6 i drawn=0
    for ((i = 0; i < RUNS; ++i)); do
        run "$home" "$envs" "$args"
        [ -n "$GLYPHS" ] && drawn=$((drawn + 1))
        # shellcheck disable=SC2053 # the wanted image may be the pattern "*"
        if ! glyphs_in "$GLYPHS" "$want_g" || [[ $IMAGE != $want_i ]]; then
            echo "FAIL $name ($home): got glyphs '$GLYPHS' image '$IMAGE'," \
                "want '$want_g' '$want_i' (run $((i + 1)))"
            fail=$((fail + 1))
            return
        fi
    done
    if [ "$want_g" != '*' ] && [ "$drawn" -eq 0 ]; then
        echo "FAIL $name ($home): no glyphs drawn in $RUNS runs"
        fail=$((fail + 1))
        return
    fi
    pass=$((pass + 1))
}

mkhome any 0
mkhome named 1

for h in any named; do
    if [ "$h" = named ]; then lattice_img=none; else lattice_img='*'; fi
    check "--noise lattice" $h "" "--noise lattice" '-|' "$lattice_img"
    check "GLITCH_NOISE=lattice" $h "GLITCH_NOISE=lattice" "" '-|' "$lattice_img"
    check "--noise spiral" $h "" "--noise spiral" '@o' spiral
    check "GLITCH_VARIANT=hourshape" $h "GLITCH_VARIANT=hourshape" "" 'H8' hourshape
    check "GLITCH_VARIANT=hourshape GLITCH_NOISE=spiral" $h \
        "GLITCH_VARIANT=hourshape GLITCH_NOISE=spiral" "" 'H8' hourshape
    check "GLITCH_VARIANT=spiral GLITCH_NOISE=hourshape" $h \
        "GLITCH_VARIANT=spiral GLITCH_NOISE=hourshape" "" '@o' spiral
    check "--noise lattice over GLITCH_VARIANT=hourshape" $h \
        "GLITCH_VARIANT=hourshape" "--noise lattice" '-|' "$lattice_img"
    check "GLITCH_VARIANT=nosuch" $h "GLITCH_VARIANT=nosuch" "" '*' '*'
done

# with nothing asked for, the picked image and the noise set agree
for ((i = 0; i < RUNS * 2; ++i)); do
    run named "" ""
    case "$IMAGE" in
        spiral) glyphs_in "$GLYPHS" '@o' ;;
        hourshape) glyphs_in "$GLYPHS" 'H8' ;;
        photo) true ;; # downloads are named img-<hash>.png: any PNG may be picked
        *) false ;;
    esac || {
        echo "FAIL random pick (named): image '$IMAGE' with glyphs '$GLYPHS'"
        fail=$((fail + 1))
        break
    }
done
[ "$i" -eq $((RUNS * 2)) ] && pass=$((pass + 1))

echo "noise-variant: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
