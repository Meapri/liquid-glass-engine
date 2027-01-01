#!/usr/bin/env bash
# all.sh OUTDIR [SCENE...]   every scene in its own sandbox, at the same time
here=$(dirname "$(realpath "$0")"); out=$1; shift
if [ $# = 0 ]; then # in two waves: the scenes wait for fixed times and must not starve
    bash "$0" "$out" cache wallpaper handshake unload degraded visual-light visual-dark coherence-plain coherence-veil fade orbit; a=$?
    bash "$0" "$out" rim-light rim-dark scale adaptive adaptive-theme adaptive-open tone-sets tint window-accent window-accent-more window-accent-unlock xdg-protocol xdg-protocol-more; exit $((a | $?))
fi
for s in "$@"; do mkdir -p "$out/$s"; bash "$here/run.sh" "$out/$s" "$s.sh" > "$out/$s/result.txt" 2>&1 & p[${#p[@]}]=$!; done
bad=0; i=0; for s in "$@"; do wait "${p[i++]}" || bad=1; echo "== $s"; cat "$out/$s/result.txt"; done
# cached glass must equal glass rebuilt from scratch, to the pixel
for s in "$@"; do for f in "$out/$s"/*-cached.png; do [ -e "$f" ] || continue; printf '%s: ' "$(basename "$f")"; python3 "$here/imgtool.py" same "$f" "${f/-cached/-full}" || bad=1; done; done
exit $bad
