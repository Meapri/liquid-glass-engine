#!/usr/bin/env bash
# all.sh OUTDIR [SCENE...]   every scene in its own sandbox, $JOBS of them at the same time: they wait for fixed times and must not starve
here=$(dirname "$(realpath "$0")"); out=$1; shift; jobs=${JOBS:-$(( ($(nproc) + 1) / 2 ))}
[ $# = 0 ] && set -- window-accent xdg-protocol xdg-protocol-more adaptive adaptive-theme adaptive-open tone-sets window-accent-more window-accent-unlock lifecycle unload \
    cache wallpaper handshake degraded visual-light visual-dark coherence-plain coherence-veil fade replay orbit rim-light rim-dark scale tint
bad=0
for s in "$@"; do
    while (( $(jobs -rp | wc -l) >= jobs )); do wait -n; done
    mkdir -p "$out/$s"; { bash "$here/run.sh" "$out/$s" "$s.sh" > "$out/$s/result.txt" 2>&1; echo $? > "$out/$s/code"; } &
done; wait
for s in "$@"; do [ "$(cat "$out/$s/code")" = 0 ] || bad=1; echo "== $s"; cat "$out/$s/result.txt"; done
# cached glass must equal glass rebuilt from scratch, to the pixel
for s in "$@"; do for f in "$out/$s"/*-cached.png; do [ -e "$f" ] || continue; printf '%s/%s: ' "$s" "$(basename "$f")"; python3 "$here/imgtool.py" same "$f" "${f/-cached/-full}" || bad=1; done; done
exit $bad
