. /tmp/e2e/lib.sh
# hardware cursor (see headless_cursor.cpp)
# A turned light composes only the rim again. After many turns the screen must equal one that is
# built from scratch (all.sh compares the shots), over every buffer of the swapchain.
THEME=light
to() { hyprctl dispatch "hl.dsp.cursor.move({ x = $1, y = $2 })" >/dev/null; sleep "${3:-.03}"; }
echo $THEME > ~/.local/state/system-theme; hyprctl reload >/dev/null; sleep .8
hyprctl eval 'hl.config({ cursor = { no_hardware_cursors = 0 } })' >/dev/null # auto draws it in software here
start back window stripes
start glass glass $THEME
say glass prepare; say glass activate; expect_event glass "active 2" "active"
say glass "size 2 140 80 1000 700 22"; say glass "size 3 1165 300 100 40 20"; to 1270 790 .5
sheet=$((1500 * 1050)); all=$((sheet + 1800 * 63 + 150 * 60))
for round in 1 2 3; do
    echo "round $round, 24 moves over the sheet"
    delta bash -c 'for i in $(seq 24); do hyprctl dispatch "hl.dsp.cursor.move({ x = $((150 + i * 40)), y = $((90 + (i * 197 + '$round' * 90) % 680)) })" >/dev/null; sleep .03; done; sleep .3'
    [ $round = 1 ] && expect "a turned light shades rims only" "D[d1] == 0 && D[light_turns] > 0 && D[frames] > 0 && D[finish_pixels] < D[frames] * all / 4"
    echo "    $((D[finish_pixels] / (D[frames] ? D[frames] : 1))) of $all glass pixels a frame"
    say glass text .03; to $((200 * round)) 60; to $((300 * round)) 400; to 1270 $((250 * round)); sleep .3
    shot $THEME-$round-cached
    snap; before=${S[d1]}
    hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true, attribution = false }) hl.plugin.lumen_glass.configure({ enabled = true })' >/dev/null
    hyprctl dispatch 'hl.dsp.force_renderer_reload()' >/dev/null; sleep .6
    snap; expect "round $round: everything was rebuilt" "${S[d1]} >= before + 3"
    shot $THEME-$round-full
done
expect "no failure" "${S[plates]} + ${S[coverage_failures]} + ${S[fill_failures]} + ${S[gl_errors]} == 0"
finish
