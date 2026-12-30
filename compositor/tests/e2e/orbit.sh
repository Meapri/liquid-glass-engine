. /tmp/e2e/lib.sh
# A headless output draws its cursor in software, so the image itself is new input for glass it
# comes near (about 57 x 60 px). The cards leave the top edge and the corners of the screen free for it:
# the sheet reads 166 pt around it.
to() { hyprctl dispatch "hl.dsp.cursor.move({ x = $1, y = $2 })" >/dev/null; sleep "${3:-.25}"; }
start back window black
start glass glass dark
say glass prepare; say glass activate; expect_event glass "active 2" "active"
say glass "move 1 40 84"; say glass "move 2 240 215"; say glass "move 3 900 380"
say glass blank; to 2 2; sleep .5; snap; expect "the pointer is followed" "${S[light_events]} > 0"
for lap in 1 2; do
    for p in "2 2 tl" "1262 2 tr" "1262 780 br" "2 780 bl"; do set -- $p
        echo "lap $lap, pointer to $3"; delta to $1 $2
        [ $lap = 1 ] && [ $3 = tl ] && continue # already there
        expect "$3 turns the light and builds no pyramid" "D[d1] == 0 && D[d2] == 0 && D[finish] == 3 && D[frames] == 1 && D[plates] == 0"
    done
done
echo "pointer at rest, 3 seconds"; delta sleep 3
expect "zero idle" "D[d1] == 0 && D[d2] == 0 && D[finish] == 0 && D[frames] == 0 && D[frames_requested] == 0 && D[luma_reads] == 0 && ${S[timers]} == 0 && D[wakeups] == 0"
echo "one pixel aside"; delta to 3 780
expect "a move of the light below half a point repaints nothing" "D[light_turns] == 0 && D[frames_requested] == 0"
echo "sweep of 60 moves"; delta bash -c 'for i in $(seq 60); do hyprctl dispatch "hl.dsp.cursor.move({ x = $((i * 21)), y = 2 })" >/dev/null; done; sleep .3'
expect "a sweep repaints once a frame at most, and only finishes" "D[d1] == 0 && D[d2] == 0 && D[finish] > 0 && D[finish] <= 3 * D[frames] && D[luma_reads] == 0 && D[wakeups] == 0 && D[frames_requested] <= D[frames] + 1"
for p in "2 2 tl" "1262 2 tr" "1262 780 br" "2 780 bl"; do set -- $p; to $1 $2; shot orbit-$3; done
to 2 2; shot orbit-tl-again
expect "the same pointer gives the same pixels" "$(python3 /tmp/e2e/imgtool.py same $O/orbit-tl.png $O/orbit-tl-again.png >/dev/null; echo $((!$?)))"
expect "another corner lights the rim differently" "$(python3 /tmp/e2e/imgtool.py same $O/orbit-tl.png $O/orbit-tr.png >/dev/null; echo $?)"
# A popup above the sheet reads the sheet's rim through its own pyramid.
say glass popup-open .6; to 1262 2; echo "with glass above glass"; delta to 1262 780
expect "a turned card below does not rebuild the glass above" "D[d1] == 0 && D[d2] == 0 && D[finish] >= 4"
say glass popup-close
say glass clear; snap; before=${S[light_events]}; to 600 300; to 2 2; snap
expect "nobody listens without cards" "${S[light_events]} == before"
expect "no failure" "${S[plates]} + ${S[coverage_failures]} + ${S[fill_failures]} + ${S[gl_errors]} == 0"
finish
