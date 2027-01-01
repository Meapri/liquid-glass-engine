. /tmp/e2e/lib.sh
start back window stripes
start glass glass light
expect_event glass "glass global added" "global published after configure" 9
say glass prepare; expect_event glass "prepared 1" "prepare is answered with prepared"
say glass activate; expect_event glass "active 2" "activate is applied with its commit"
snap; expect "strict damage attribution" "$([[ ${S[attribution]} == strict ]]; echo $((!$?)))"
expect "3 cards on 1 surface" "${S[active_cards]} == 3 && ${S[active_surfaces]} == 1"
expect "native blur suppressed for the owner (rule asks for blur)" "${S[blur_suppressed]} > 0"
sleep 1

echo "settled, 3 seconds"; delta sleep 3
expect "zero idle" "D[d1] == 0 && D[d2] == 0 && D[finish] == 0 && D[frames] == 0 && D[frames_requested] == 0 && D[luma_reads] == 0 && ${S[timers]} == 0 && D[wakeups] == 0"

echo "own text repaint"; delta say glass text
expect "foreground text alone rebuilds nothing" "D[d1] == 0 && D[d2] == 0 && D[finish] > 0 && D[cache_hits] > 0 && D[luma_reads] == 0"
echo "own text repaint, 10 times"; delta bash -c "for i in 1 2 3 4 5 6 7 8 9 10; do echo text >&${fd_glass}; sleep .06; done; sleep .3"
expect "still nothing after ten" "D[d1] == 0 && D[d2] == 0"

echo "window damage behind card 2"; cycle; delta say back "damage 300 300 20 20 00ffff"
# the sheet reads 166 pt around it (0.35 of its height and the blur), under the bar and the capsule: both are composed again on top
expect "one rebuild of one card" "D[d1] == 1 && D[d2] == 1 && D[finish] == 3"
echo "window damage between the cards, outside every read margin"; cycle; delta say back "damage 780 300 10 25 00ffff"
expect "gap damage rebuilds nothing, finishes nothing" "D[d1] == 0 && D[d2] == 0 && D[finish] == 0"
echo "window damage far away"; cycle; delta say back "damage 1000 700 40 40 00ffff"
expect "far damage does nothing" "D[d1] == 0 && D[finish] == 0"
echo "window damage in the read margin outside card 3 (4 px past its edge)"; cycle; delta say back "damage 902 160 3 3 00ffff"
expect "margin damage rebuilds that card" "D[d1] == 1 && D[finish] == 1"
echo "text after damage (older swapchain buffers)"; delta say glass text
expect "repair only" "D[d1] == 0"

echo "palette change"
delta hyprctl eval 'local t = { surfaceContainer = "#f3f3fc", rim = "#f4f3f9", caustic = "#d0d0e5", sigma = { .017, .016, .01 }, guard = .393 } hl.plugin.lumen_glass.set_palette({ revision = "77", mode = "light", light = t, dark = { surfaceContainer = "#191b21", rim = "#f4f3f9", caustic = "#d0d0e5", sigma = { .017, .016, .01 }, guard = .0863 } })'
sleep .3; snap
expect "palette change only refinishes" "D[d1] == 0 && D[allocations] == 0"
expect "finish ran" "$(hyprctl repl 'return hl.plugin.lumen_glass.stats().finish' | tail -1) > 0"

echo "per-card invAlpha pure fade (0.25 -> 0.50 -> 0.75 -> 1.00)"
delta bash -c "for a in 0.25 0.50 0.75 1.00; do echo \"alpha 2 \$a\" >&${fd_glass}; sleep .15; done; sleep .3"
expect "pure per-card fade rebuilds 0 D1/D2 and only finishes" "D[d1] == 0 && D[d2] == 0 && D[finish] >= 4 && D[cache_hits] >= 4 && D[plates] == 0"
echo "settled after pure fade, 2 seconds"; delta sleep 2
expect "zero idle after pure fade" "D[d1] == 0 && D[d2] == 0 && D[finish] == 0 && D[frames] == 0 && D[frames_requested] == 0"

echo "move card 3"; cycle; delta say glass "move 3 690 150"
expect "moving one card rebuilds one card" "D[d1] >= 1 && D[d1] <= 2"
expect "no failed fill, no plate, no GL error so far" "${S[coverage_failures]} + ${S[fill_failures]} + ${S[plates]} + ${S[gl_errors]} == 0"
nobody; say glass clear; snap; expect "clear returns ownership" "${S[active_surfaces]} == 0 && ${S[pool_leases]} == 0 && ${S[pool_bytes]} == 0"
delta say back "damage 300 300 20 20 ff00ff"; expect "nothing runs without cards" "D[frames] == 0"
say glass prepare; say glass activate; expect_event glass "active" "ownership can be taken again"
say glass unmap; expect_event glass "revoked reason 6" "unmap revokes with revoked_surface"
snap; echo "    pool peak ${S[pool_peak]} of ${S[pool_limit]} bytes, evictions ${S[evictions]}"
finish
