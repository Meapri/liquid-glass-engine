. /tmp/e2e/lib.sh
SCENE=veil VEIL=1
start back window stripes
[ "$VEIL" ] && { start veil window text veil; hyprctl clients | grep -A3 "at:" | head -4; }
start glass glass light
say glass prepare; say glass activate; expect_event glass "active 2" "active"
RANDOM=7
for round in 1 2 3; do
    for i in $(seq 12); do
        x=$((RANDOM % 1200)); y=$((RANDOM % 740)); w=$((RANDOM % 90 + 4)); h=$((RANDOM % 60 + 4))
        printf -v c %06x $((RANDOM * 512 + RANDOM))
        say back "damage $x $y $w $h $c" .03
        (( i % 4 == 0 )) && say glass text .03
        [ "$VEIL" ] && (( i % 3 == 0 )) && say veil "damage $((x % 400)) $((y % 200)) 40 30 $c" .03
        (( i == 8 )) && say glass "move 3 $((660 + RANDOM % 200)) $((130 + RANDOM % 200))" .05
    done
    sleep .3; shot $SCENE-$round-cached
    # forget every pyramid and repaint the whole output
    snap; before=${S[d1]}
    hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true, attribution = false }) hl.plugin.lumen_glass.configure({ enabled = true })' >/dev/null
    hyprctl dispatch 'hl.dsp.force_renderer_reload()' >/dev/null; sleep .6
    snap; expect "round $round: everything was rebuilt" "${S[d1]} >= before + 3"
    shot $SCENE-$round-full
done
expect "no failure" "${S[plates]} + ${S[coverage_failures]} + ${S[fill_failures]} + ${S[gl_errors]} == 0"
finish
