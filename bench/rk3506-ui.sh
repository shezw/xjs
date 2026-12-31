#!/bin/sh
# XJS Engine
# bench/rk3506-ui.sh    2026-12-29
#  ______     __  __     ______     ______     __     __
# /\  ___\   /\ \_\ \   /\  ___\   /\___  \   /\ \  _ \ \
# \ \___  \  \ \  __ \  \ \  __\   \/_/  /__  \ \ \/ ".\ \
#  \/\_____\  \ \_\ \_\  \ \_____\   /\_____\  \ \__/".~\_\
#   \/_____/   \/_/\/_/   \/_____/   \/_____/   \/_/   \/_/.com
# @link    : https://github.com/shezw/xjs
# @author  : shezw
# @email   : hello@shezw.com

# Run from a writable location on the device with the same Aster build flags.
# A fifth argument adds a previous XJS build to the rotation.
set -eu
if [ "$#" -lt 4 ] || [ "$#" -gt 5 ]; then
    echo "Usage: $0 raf|react|vue PAGE_DIR XJS_VIEWER QJS_VIEWER [OLD_XJS_VIEWER]" >&2
    exit 2
fi
export LC_ALL=C
export XJS_DISABLE_JIT=${XJS_DISABLE_JIT:-1}
case "$XJS_DISABLE_JIT" in
    1) control= ;;
    0) control=interp ;;
    *) echo "XJS_DISABLE_JIT must be 0 or 1" >&2; exit 2 ;;
esac
page=$1
case $page in
    raf) size=800x480 ;;
    react) size=1024x600 ;;
    vue) size=1280x720 ;;
    *) echo "Expected raf, react or vue" >&2; exit 2 ;;
esac
case $2 in /*) src=$2 ;; *) src=$PWD/$2 ;; esac
xjs=$3
qjs=$4
if [ "$#" = 5 ]; then control=base; old=$5; fi
ms=${XJS_UI_MS:-5000}
max_busy=${XJS_UI_MAX_BUSY:-0}
retry_idle=${XJS_UI_RETRY_IDLE:-0}
stages=${XJS_UI_STAGES:-0}
case $stages in 0|1) ;; *) echo "XJS_UI_STAGES must be 0 or 1" >&2; exit 2 ;; esac
probe=${XJS_UI_PROBE:-0}
max_external=${XJS_UI_MAX_EXTERNAL:-0}
case $probe in 0|1) ;; *) echo "XJS_UI_PROBE must be 0 or 1" >&2; exit 2 ;; esac
if [ "$probe" = 1 ] && [ "$stages" = 0 ]; then
    unset ASTER_ACC2D_PROF
else
    export ASTER_ACC2D_PROF=1
fi
for pct in "$max_busy" "$retry_idle" "$max_external"; do
    case $pct in *[!0-9]*) exit 2 ;; esac
    [ "$pct" -le 100 ] || exit 2
done
if [ "$retry_idle" -gt "$max_busy" ] && [ "$retry_idle" -gt "$max_external" ]; then
    echo "Set a CPU limit at least as high as XJS_UI_RETRY_IDLE" >&2
    exit 2
fi
if [ "$max_external" -gt 0 ] && [ ! -r /proc/$$/stat ]; then
    echo "XJS_UI_MAX_EXTERNAL requires Linux child CPU counters" >&2
    exit 2
fi
if [ "$((max_busy + max_external))" -gt 0 ] && [ ! -r /proc/stat ]; then
    echo "CPU limits require Linux CPU statistics" >&2
    exit 2
fi
case ${XJS_UI_ALL:-0} in
    0) rounds=${XJS_UI_ROUNDS:-6} ;;
    1)
        [ "$#" = 5 ] || { echo "XJS_UI_ALL=1 requires OLD_XJS_VIEWER" >&2; exit 2; }
        [ "$XJS_DISABLE_JIT" = 0 ] || { echo "XJS_UI_ALL=1 requires XJS_DISABLE_JIT=0" >&2; exit 2; }
        control="base interp"
        rounds=${XJS_UI_ROUNDS:-8}
        ;;
    *) exit 2 ;;
esac
for n in "$ms" "$rounds"; do
    case $n in *[!0-9]*) exit 2 ;; esac
    [ "$n" -gt 0 ] || exit 2
done
work=$(mktemp -d "${TMPDIR:-/tmp}/xjs-ui-run.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' INT TERM HUP
mkdir "$work/page"
# Keep the original page and its sidecars untouched. Share large read-only fonts.
for file in "$src"/*; do
    case $file in
        *.astbc|*.jsb|*.pbt) continue ;;
        *.otf) ln -s "$file" "$work/page/" ;;
        *) [ -f "$file" ] || exit 2; cp -L "$file" "$work/page/" ;;
    esac
done
view() {
    (
        case $1 in
            xjs) exe=$xjs ;;
            qjs) exe=$qjs ;;
            base) exe=$old ;;
            interp) exe=$xjs; export XJS_DISABLE_JIT=1 ;;
        esac
        shift
        "$exe" --headless --backend roman --viewport "$size" --budget-mib unlimited \
            --app "$work/page" --latency-report "$@"
    ) > "$work/log" 2>&1 || { tail -12 "$work/log" >&2; exit 1; }
    grep -q '^status=ok exceptions=0 ' "$work/log" || { tail -12 "$work/log" >&2; exit 1; }
}
# Compare the first Kiosk frame or exactly 20 completed animation ticks.
if [ "$page" = raf ]; then
    sed 's/^  requestAnimationFrame(tick);/  if(frame<20) requestAnimationFrame(tick);/' \
        "$src/index.html" > "$work/page/index.html"
    grep -q 'if(frame<20)' "$work/page/index.html"
fi
for mode in qjs xjs $control; do
    if [ "$page" = raf ]; then
        view "$mode" --run-ms 3600 --dump "$work/frame"
        grep -q '^ANIM_STAT frames=20 ' "$work/log"
        [ "$(grep -c '^ANIM_STAT ' "$work/log")" = 1 ]
    else
        view "$mode" --frames 1 --dump "$work/frame"
    fi
    [ "$(wc -c < "$work/frame")" -eq "$(( ${size%x*} * ${size#*x} * 4 ))" ]
    sha=$(sha256sum "$work/frame")
    rm "$work/frame"
    printf 'pixel %s %s %s\n' "$page" "$mode" "${sha%% *}" >&2
    if [ "$mode" = qjs ]; then expected=$sha; fi
    [ "$sha" = "$expected" ] || exit 1
done
cp -L "$src/index.html" "$work/page/index.html"

# Record aggregate CPU usage across all cores. A second workload can slow
# down every engine on the board even at the same CPU frequency.
cpu_sample() {
    if [ -r /proc/stat ]; then
        awk 'NR==1 && $1=="cpu" {
            printf "%.0f %.0f ", $2+$3+$4+$7+$8+$9, $5+$6
            exit
        }' /proc/stat
        cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq 2>/dev/null || echo -
    else
        echo '- - -'
    fi
}

# After a busy sample, let other jobs finish before starting the next viewer.
# When enabled, require two quiet samples and stop after four minutes.
wait_to_retry() {
    if [ "$retry_idle" -eq 0 ]; then sleep 2; return; fi
    quiet=0
    elapsed=0
    prev=$(cpu_sample)
    while [ "$elapsed" -lt 240 ]; do
        sleep 2
        elapsed=$((elapsed+2))
        current=$(cpu_sample)
        if awk -v a="$prev" -v b="$current" -v max="$retry_idle" 'BEGIN {
            split(a,start); split(b,stop)
            used=stop[1]-start[1]; idle=stop[2]-start[2]
            exit !(used>=0 && idle>=0 && used+idle>0 && 100*used<=max*(used+idle))
        }'; then
            quiet=$((quiet+1))
            if [ "$quiet" -ge 2 ]; then
                echo "retry after ${elapsed}s" >&2
                return
            fi
        else
            quiet=0
        fi
        prev=$current
    done
    echo "No quiet interval in ${elapsed}s" >&2
    exit 1
}

# In /proc/PID/stat, cutime and cstime count waited-for child CPU ticks.
# Drop the PID and parenthesized name first, including any embedded spaces.
viewer_ticks() {
    awk '{sub(/^.*\) /,"");print $14+$15}' /proc/$$/stat
}

# Optional on shared Linux targets. Always keep the rejected row and retry
# the same engine in its scheduled position, independently of frame time.
measure() {
    before=$(cpu_sample)
    child=0
    if [ "$max_external" -gt 0 ]; then start_ticks=$(viewer_ticks); fi
    view "$mode" --run-ms "$ms"
    if [ "$max_external" -gt 0 ]; then
        child=$(( $(viewer_ticks) - start_ticks ))
        [ "$child" -gt 0 ] || { echo "Missing viewer CPU time" >&2; exit 2; }
    fi
    after=$(cpu_sample)
    awk -v p="$page" -v e="$mode" -v r="$i" -v ms="$ms" -v before="$before" -v after="$after" -v stages="$stages" \
        -v probe="$probe" -v child="$child" -v other="$max_external" '
        probe && /^GAP / {
            gaps++
            if ($2!=gaps || $4<=0) bad=1
            if (gaps<=60) { js+=$8; render+=$6 }
            from=$3-$4
            if (from>=5000 && from<7000 && $4>carousel) { carousel=$4; cj=$8 }
            if (from>=7000 && from<9000 && $4>orders) { orders=$4; oj=$8 }
        }
        probe && /^WINDOW / { windows++; if ($2!=gaps || $3!=0) bad=1 }
        /^\[PROF:view\]/ {
            n++
            # Align stage means with the FPS window. The launch paint is excluded.
            if(stages && n>1) {
                for(k=2;k<=NF;k++) if($k ~ /^(update|prepare|render)=[0-9]+(\.[0-9]+)?ms$/) {
                    split($k,a,"=")
                    elapsed[a[1]]+=a[2]+0
                    count_ms[a[1]]++
                }
            }
        }
        /^(latency |status=|ANIM_STAT )/ {
            for(i=1;i<=NF;i++) {split($i,a,"="); f[a[1]]=a[2]}
            if ($1=="ANIM_STAT") {
                count=f["frames"]+0
                total=f["js_total_ms"]+0
                if(count!=last+20 || total<prev) bad=1
                if(count>0) tick[count]=total/count
                batch=(total-prev)/20
                if(batch>worst) worst=batch
                last=count; prev=total
            }
        }
        END {
            t=f["first_frame_ms"]+0
            if(probe) {
                if(windows!=1 || gaps<1 || f["frames"]!=gaps+1) exit 1
                n=gaps+1
            }
            if(bad || t<=0 || t>=ms || n<2 || (p=="raf" && !(40 in tick))) exit 1
            split(before,start); split(after,stop)
            busy=stop[1]-start[1]
            idle=stop[2]-start[2]
            load=(busy>=0 && idle>=0 && busy+idle>0 ? sprintf("%.2f",100*busy/(busy+idle)) : "-")
            printf "%s %s %d %.2f %d %.5f %s %s %d %s %s %d %d %s %s %s",p,e,r,t,n,(n-1)*1000/(ms-t),
                (40 in tick ? tick[40] : "-"),(60 in tick ? tick[60] : "-"),last,
                (last ? tick[last] : "-"),(last ? worst : "-"),f["heap_peak"],ms,load,start[3],stop[3]
            if(other) {
                if(busy+idle<=0) exit 1
                printf " %.4f",100*(busy-child)/(busy+idle)
            }
            if(probe) {
                take=(gaps<60 ? gaps : 60)
                printf " %d %.4f %.4f %s %s",take,js/take,render/take,
                    (carousel && p!="raf" ? sprintf("%.4f",cj) : "-"),
                    (orders && p!="raf" ? sprintf("%.4f",oj) : "-")
            }
            if(stages) {
                if(count_ms["update"]!=n-1 || count_ms["prepare"]!=n-1 || count_ms["render"]!=n-1) exit 1
                printf " %.4f %.4f %.4f",elapsed["update"]/(n-1),elapsed["prepare"]/(n-1),elapsed["render"]/(n-1)
            }
            printf "\n"
        }' "$work/log"
}

header='page engine round first_ms paints fps js40_ms js60_ms ticks mean_ms worst20_ms heap_peak window_ms cpu_busy_pct khz_start khz_end'
if [ "$max_external" -gt 0 ]; then header="$header other_busy_pct"; fi
if [ "$probe" = 1 ]; then header="$header intervals js_ms view_render_ms carousel_js_ms orders_js_ms"; fi
if [ "$stages" = 1 ]; then header="$header update_ms prepare_ms render_ms"; fi
echo "$header"
i=1
while [ "$i" -le "$rounds" ]; do
    if [ -z "$control" ]; then
        case $((i%2)) in
            1) order="xjs qjs" ;; 0) order="qjs xjs" ;;
        esac
    elif [ "$control" = "base interp" ]; then
        # Each engine occupies every position once and follows each
        # other engine once in a four-round block.
        case $((i%4)) in
            1) order="base xjs qjs interp" ;; 2) order="interp qjs xjs base" ;;
            3) order="xjs interp base qjs" ;; 0) order="qjs base interp xjs" ;;
        esac
    else
        case $((i%6)) in
            1) order="$control xjs qjs" ;; 2) order="qjs xjs $control" ;;
            3) order="xjs qjs $control" ;; 4) order="$control qjs xjs" ;;
            5) order="qjs $control xjs" ;; 0) order="xjs $control qjs" ;;
        esac
    fi
    for mode in $order; do
        attempts=0
        while :; do
            measure > "$work/row"
            if awk -v max="$max_busy" -v ext="$max_external" '
                NR==1 {
                    if (max && ($14=="-" || $14+0>max)) exit 1
                    if (ext && ($17+0 < -1 || $17+0>ext)) exit 1
                }' "$work/row"; then
                cat "$work/row"
                break
            fi
            printf 'busy %s\n' "$(cat "$work/row")" >&2
            attempts=$((attempts+1))
            if [ "$attempts" -ge 12 ]; then
                echo "CPU sample unavailable or above the configured limit" >&2
                exit 1
            fi
            wait_to_retry
        done
    done
    i=$((i+1))
done
