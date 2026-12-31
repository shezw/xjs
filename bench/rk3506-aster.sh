#!/bin/sh
# XJS Engine
# bench/rk3506-aster.sh    2026-12-29
#  ______     __  __     ______     ______     __     __
# /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
# \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
#  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
#   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com

# Run on the board. The benchmark tree supplies apps/ and rk_timer.
# Arguments: benchmark root, directory of new binaries, optional old XJS.
set -eu
export LC_ALL=C
export XJS_DISABLE_JIT=${XJS_DISABLE_JIT:-1}
case "$XJS_DISABLE_JIT" in
    1) stress_modes="qjs xjs" ;;
    0) stress_modes="qjs xjs interp" ;;
    *) echo "XJS_DISABLE_JIT must be 0 or 1" >&2; exit 2 ;;
esac
root=${1:?Specify the fixture directory containing rk_timer and apps/}
bin=${2:-.}
old=${3:-}
work=$(mktemp -d "${TMPDIR:-$PWD}/xjs-rk.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' INT TERM HUP
mkdir "$work/empty" "$work/watch"
echo '<!doctype html><html><head><title>Empty</title></head><body></body></html>' > "$work/empty/index.html"
echo '<!doctype html><body><script>let x=0;for(;;){x=(x+1)&65535}</script></body>' > "$work/watch/index.html"

run_view() {
    exe="$bin/aster_$1"
    case "$1" in
        old) exe=$old ;;
        interp) exe="$bin/aster_xjs" ;;
    esac
    (
        if [ "$1" = interp ]; then export XJS_DISABLE_JIT=1; fi
        shift
        ASTER_ACC2D_PROF=1 "$root/rk_timer" "$exe" --headless --budget-mib unlimited \
            --latency-report --backend roman "$@"
    ) > "$work/run.log" 2>&1 || { tail -15 "$work/run.log"; exit 1; }
    grep -q '^status=ok exceptions=0 ' "$work/run.log" || { tail -15 "$work/run.log"; exit 1; }
}

pixels() {
    for mode in qjs xjs; do
        run_view "$mode" --frames 1 --viewport "$2" --app "$root/apps/$3" --dump "$work/$mode.argb"
        echo "$1 $mode"
        grep -E '^(latency |status=|WALL_MS=)' "$work/run.log" | cut -c1-120
        test "$(wc -c < "$work/$mode.argb")" -eq "$(( ${2%x*} * ${2#*x} * 4 ))"
        sha256sum "$work/$mode.argb"
    done
    cmp "$work/qjs.argb" "$work/xjs.argb"
    echo "$1 byte-identical"
}

startup_only=${XJS_STARTUP_ONLY:-0}
case "$startup_only" in
    0)
        pixels coffee 800x480 coffee-machine/dist/react
        pixels kiosk 1024x600 chinese-kiosk/dist/react
        pixels music-hd 1280x720 music-player/dist/react-hd
        ;;
    1) ;;
    *) echo "XJS_STARTUP_ONLY must be 0 or 1" >&2; exit 2 ;;
esac

# Each sample starts a new process. Subtract the two frames' graphics work.
echo 'round engine page wall_ms graphics_ms js_dom_ms status exceptions heap_peak first_ms'
for i in 1 2 3 4 5 6 7 8 9; do
    modes="qjs ${old:+old} new"
    if [ $((i%2)) -eq 0 ]; then modes="new ${old:+old} qjs"; fi
    for page in empty svg; do
        app="$work/empty"
        if [ "$page" = svg ]; then app="$root/apps/svg-icons"; fi
        for mode in $modes; do
            engine=$mode
            if [ "$mode" = new ]; then engine=xjs; fi
            run_view "$engine" --frames 2 --viewport 800x600 --app "$app"
            awk -v r="$i" -v m="$mode" -v t="$page" '
                /^WALL_MS=/ {split($1,a,"="); w=a[2]}
                /\[PROF:view\]/ {
                    for(i=1;i<=NF;i++) if($i~/^(prepare|render)=/) {
                        split($i,a,"="); p+=a[2]+0; n++
                    }
                }
                /^latency / {
                    for(i=1;i<=NF;i++) if($i~/^first_frame_ms=/) {
                        split($i,a,"="); first=a[2]+0
                    }
                }
                /^status=/ {st=$1" "$2; heap=$6}
                END {
                    if(n<2 || n%2 || w<=p || st=="" || first<=0) exit 1
                    printf "%s %s %s %.2f %.2f %.2f %s %s %.2f\n",r,m,t,w,p,w-p,st,heap,first
                }' "$work/run.log" >> "$work/startup"
        done
    done
done
cat "$work/startup"
sort -k6,6n "$work/startup" | awk '{
    k=$2" "$3; if(++n[k]==5) {
        print "median",k,$6,"ms"; if($2=="new" && $6>200) bad=1
    }
} END {exit bad}'
if [ "$startup_only" = 1 ]; then exit 0; fi

for i in 1 2 3 4 5; do
    for mode in $stress_modes; do
        run_view "$mode" --frames 2 --viewport 800x480 --app "$root/apps/js-dom-stress"
        grep -Eq '^KERNEL_MS=[0-9]+ acc=367937728$' "$work/run.log"
        printf 'stress %s %s ' "$i" "$mode"
        grep '^KERNEL_MS=' "$work/run.log"
    done
done

for ms in 120 0; do
    echo "execution_limit_ms=$ms"
    "$root/rk_timer" timeout 5 "$bin/aster_document" --app "$work/watch" --memory-limit 8M \
        --execution-limit-ms "$ms" --run-ms 10 > "$work/watchdog" 2>&1 || :
    grep -q '"status":"limit exceeded"' "$work/watchdog"
    grep -E '^\{"kind":"(exception|result)"|^WALL_MS=' "$work/watchdog" | cut -c1-200
done
"$bin/aster_document" --app "$root/apps/js-dom-stress" --memory-limit 8M --run-ms 10 > "$work/stress" 2>&1
grep -q '"status":"ok","exceptions":0' "$work/stress"
grep -E '^\{"kind":"(result|console)"' "$work/stress" | cut -c1-190
