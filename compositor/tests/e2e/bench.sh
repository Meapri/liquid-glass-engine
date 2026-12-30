. /tmp/e2e/lib.sh
# hardware cursor (see headless_cursor.cpp)
# Not a test: what whole compositor frames cost. LIB=other.so NO_AUDIT="--setenv X 1" bash run.sh OUTDIR bench.sh
hyprctl eval 'hl.config({ cursor = { no_hardware_cursors = 0 } })' >/dev/null
start back window stripes
start glass glass light
say glass prepare; say glass activate; expect_event glass "active 2" "active"
sheet() { awk -v t=$1 'BEGIN { z = .95 + .05 * t / 14; printf "size 2 %f %f %f %f %f\n", 640 - 500 * z, 430 - 350 * z, 1000 * z, 700 * z, 22 * z }' >&${fd_glass}; }
say glass "size 3 1165 300 100 40 20"; sheet 14; sleep .8
gpu() { cat /proc/$HPID/fdinfo/* 2>/dev/null | awk '/^drm-client-id/ { c = $2 } /^drm-cycles-rcs/ { v[c] = $2 } END { for (c in v) s += v[c]; printf "%d", s }'; }
cpu() { awk '{ print $14 + $15 }' /proc/$HPID/stat; }
measure() { # name command...
    local name=$1 g c; shift; g=$(gpu); c=$(cpu); delta "$@" >/dev/null; sleep .1; g=$(( $(gpu) - g )); c=$(( $(cpu) - c ))
    awk -v n="$name" -v g=$g -v c=$c -v f=${D[frames]} -v p=${D[finish_pixels]} -v a=${D[allocations]} -v d=${D[d1]} \
        'BEGIN { printf "BENCH %-9s frames %3d  gpu %7.1f us/frame  cpu %5.2f ms/frame  glass %8.0f px/frame  rebuilds %3d  allocations %d\n", n, f, g / 19.2 / f, c * 10 / f, p / f, d, a }'
}
export fd_back fd_glass
sweep() { local i; for i in $(seq 120); do hyprctl dispatch "hl.dsp.cursor.move({ x = $((150 + (i % 60) * 16)), y = $((30 + (i * 53) % 730)) })" >/dev/null; sleep .012; done; sleep .2; }
pop() { local n i; for n in 1 2 3; do for i in $(seq 0 14); do sheet $i; sleep .025; done; sleep .1; done; }
dirty() { local i; for i in $(seq 45); do echo "damage $((200 + i * 15)) 300 60 60 00ff$((i + 10))" >&${fd_back}; sleep .025; done; sleep .2; }
sweep; measure sweep sweep; measure open pop; measure backdrop dirty
snap; echo "peak pool ${S[pool_peak]}, gl_errors ${S[gl_errors]}"
finish
