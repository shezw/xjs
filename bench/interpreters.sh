#!/bin/sh
# XJS Engine
# bench/interpreters.sh    2026-12-30
#  ______     __  __     ______     ______     __     __
# /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
# \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
#  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
#   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com

# Two CLI interpreters on a target that has no Python or Node.js.
set -eu
export LC_ALL=C XJS_DISABLE_JIT=1
if [ "$#" -ne 3 ]; then
    echo "Usage: $0 XJS QJS CASE_DIR" >&2
    exit 2
fi
xjs=$1
qjs=$2
cases=$3
runs=${XJS_BENCH_RUNS:-7}
case "$runs" in ''|*[!0-9]*|0*) echo "Expected a positive XJS_BENCH_RUNS" >&2; exit 2 ;; esac
"$xjs" --build-info >&2
work=$(mktemp -d "${TMPDIR:-/tmp}/xjs-interpreters.XXXXXX")
cleanup() {
    rm -f "$work/qjs.mjs" "$work/out" "$work/result" "$work/expected" "$work/xjs" "$work/qjs"
    rmdir "$work"
}
trap cleanup EXIT
trap 'exit 1' INT TERM HUP

sample() {
    if [ "$1" = xjs ]; then
        "$xjs" --no-jit bench-file "$src" > "$work/out"
        marker=XJS_EXEC_MS
    else
        "$qjs" --module "$work/qjs.mjs" > "$work/out"
        marker=ENGINE_MS
    fi
    ms=$(awk -F= -v k="$marker" '
        $1==k && NF==2 && $2 ~ /^[0-9]+([.][0-9]+)?$/ { if ($2+0<=0) exit 1; print $2; n++ }
        END { if (n!=1) exit 1 }
    ' "$work/out")
    sed "/^$marker=/d" "$work/out" > "$work/result"
    if [ ! -s "$work/result" ]; then
        echo "$name $1 produced no output" >&2
        exit 1
    fi
    if [ ! -e "$work/expected" ]; then
        mv "$work/result" "$work/expected"
    elif ! cmp -s "$work/expected" "$work/result"; then
        echo "$name $1 result mismatch on run $i" >&2
        cat "$work/expected" "$work/result" >&2
        exit 1
    fi
    echo "$ms" >> "$work/$1"
    if [ "${XJS_BENCH_SAMPLES:-0}" = 1 ]; then
        printf 'sample\t%s\t%d\t%s\t%s\n' "$name" "$i" "$1" "$ms" >&2
    fi
}

median() {
    sort -n "$1" | awk -v n="$runs" '
        { x[NR]=$1 }
        END {
            if (NR!=n) exit 1
            printf "%.12f\n", (x[int((n+1)/2)] + x[int((n+2)/2)]) / 2
        }'
}

printf 'case\txjs_ms\tqjs_ms\tqjs_over_xjs\toutput\n'
for src in "$cases"/*.js; do
    test -f "$src" || { echo "Missing JS cases in $cases" >&2; exit 1; }
    name=${src##*/}
    name=${name%.js}
    {
        echo "import * as os from 'os';"
        echo 'const __t0 = os.now();'
        cat "$src"
        echo
        if grep -q 'const __done =' "$src"; then echo 'await __done;'; fi
        echo 'const __t1 = os.now();'
        echo 'console.log("ENGINE_MS=" + (__t1 - __t0));'
    } > "$work/qjs.mjs"
    rm -f "$work/expected"
    : > "$work/xjs"
    : > "$work/qjs"
    i=1
    while [ "$i" -le "$runs" ]; do
        if [ $((i % 2)) = 1 ]; then
            sample xjs
            sample qjs
        else
            sample qjs
            sample xjs
        fi
        i=$((i + 1))
    done
    x=$(median "$work/xjs")
    q=$(median "$work/qjs")
    awk -v name="$name" -v x="$x" -v q="$q" 'BEGIN {
        if (x<=0 || q<=0) exit 1
        printf "%s\t%.3f\t%.3f\t%.4f\t", name,x,q,q/x
    }'
    cat "$work/expected"
done
