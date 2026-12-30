. /tmp/e2e/lib.sh
# A panel pops in from 0.95 to 1 in 15 commits, a frame apart, and out again. It reads to the edges of the
# screen, where its tile is cut: every size shares one, which is filled once and composed 15 times.
start back window stripes
start glass glass light
say glass prepare; say glass activate; expect_event glass "active 2" "active"
pop() { # from step, to step
    local i; for i in $(seq $1 $3 $2); do
        awk -v t=$i 'BEGIN { z = .95 + .05 * t / 14; printf "size 2 %f %f %f %f %f\n", 640 - 500 * z, 430 - 350 * z, 1000 * z, 700 * z, 22 * z }' >&${fd_glass}; sleep .025
    done; sleep .3
}
echo "first open"; delta pop 0 14 1; echo "    allocations ${D[allocations]}"
expect "an allocation for each new tile size at most, not each frame" "D[allocations] >= 1 && D[allocations] <= 6 && D[finish] >= 15 && D[evictions] == 0"
echo "close"; delta pop 14 0 -1; expect "no allocation" "D[allocations] == 0"
for n in 2 3; do echo "open $n"; delta pop 0 14 1; expect "no allocation" "D[allocations] == 0 && D[finish] >= 15"; pop 14 0 -1; done
echo "backdrop changes under the settled panel"; pop 0 14 1
delta bash -c "for i in \$(seq 15); do echo \"damage \$((200 + i * 40)) 300 60 60 00ff\$((i + 10))\" >&${fd_back}; sleep .03; done; sleep .3"
expect "rebuilt in place" "D[d1] >= 5 && D[allocations] == 0"
snap; echo "    pool ${S[pool_bytes]}, peak ${S[pool_peak]} of ${S[pool_limit]}"
expect "within budget, no failure" "${S[pool_peak]} <= ${S[pool_limit]} && ${S[pool_bytes]} <= 16777216 && ${S[plates]} + ${S[coverage_failures]} + ${S[fill_failures]} + ${S[gl_errors]} == 0"
finish
