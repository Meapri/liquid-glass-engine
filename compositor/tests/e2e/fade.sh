. /tmp/e2e/lib.sh
hyprctl eval 'hl.config({ animations = { enabled = true } }) hl.curve("line", { type = "bezier", points = { {0, 0}, {1, 1} } }) for _, l in ipairs({ "layersOut", "fadeLayersOut" }) do hl.animation({ leaf = l, enabled = true, speed = 20, bezier = "line", style = l == "layersOut" and "fade" or nil }) end' 
start back window stripes
start glass glass light
say glass prepare; say glass activate .8; expect_event glass "active 2" "active"
snap; before=${S[replays]}
# Hyprland fades a destroyed layer only, never one that attached a null buffer
kill $pid_glass; sleep .3; shot fade-close; sleep 2.5; shot fade-after
snap; echo "    replays $(( ${S[replays]} - before )), plates ${S[plates]}"
expect "the close snapshot replays the cached glass" "${S[replays]} > before && ${S[plates]} == 0"
expect "nothing leased after the fade" "${S[pool_leases]} == 0"
delta sleep 1; expect "settled" "D[frames] == 0"
finish
