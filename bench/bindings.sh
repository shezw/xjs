#!/bin/sh
# XJS Engine
# bench/bindings.sh    2026-12-30
#  ______     __  __     ______     ______     __     __
# /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
# \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
#  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
#   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com

# The two executables export the same API symbols. Run in separate processes.
set -eu
if [ "$#" -ne 2 ]; then
    echo "Usage: $0 BINDINGS_XJS BINDINGS_QJS" >&2
    exit 2
fi
export XJS_DISABLE_JIT=1 LC_ALL=C
tmp=$(mktemp -d "${TMPDIR:-/tmp}/xjs-bindings.XXXXXX")
trap 'rm -f "$tmp/xjs" "$tmp/qjs"; rmdir "$tmp"' EXIT
trap 'exit 1' INT TERM HUP
"$1" > "$tmp/xjs"
"$2" > "$tmp/qjs"
awk '
    NF!=3 || $2 !~ /^[0-9]+$/ || $2<=0 { bad=1; exit 1 }
    FILENAME==ARGV[1] { names[++n]=$1; x[n]=$2; check[n]=$3; next }
    {
        ++m
        if ($1!=names[m] || $3!=check[m]) {
            print "Binding result mismatch", $1, check[m], $3 > "/dev/stderr"
            bad=1; exit 1
        }
        q[m]=$2
    }
    END {
        if (bad || n==0 || n!=m) exit 1
        printf "%-16s %10s %10s %9s\n", "case", "XJS ms", "QJS ms", "QJS/XJS"
        for (i=1; i<=n; ++i)
            printf "%-16s %10.3f %10.3f %8.2fx\n", names[i], x[i]/1e6, q[i]/1e6, q[i]/x[i]
    }
' "$tmp/xjs" "$tmp/qjs"
