. /tmp/e2e/lib.sh
# A panel changes its cards and is gone before a frame has shown them. The picture that fades out has the glass there was, not a plate.
hyprctl eval 'hl.config({ animations = { enabled = true } }) hl.curve("line", { type = "bezier", points = { {0, 0}, {1, 1} } }) for _, l in ipairs({ "layersOut", "fadeLayersOut" }) do hl.animation({ leaf = l, enabled = true, speed = 20, bezier = "line", style = l == "layersOut" and "fade" or nil }) end' >/dev/null
start back window stripes; nobody
last() { # NAME LINE: what it does last. A frame has just begun, so the next one is 16 ms away
    rm -f /tmp/glass.in; start glass glass light; say glass blank; say glass prepare; say glass activate .6; snap; local replays=${S[replays]}
    delta bash -c "echo text >&${fd_glass}; sleep .004; printf '$2quit\n' >&${fd_glass}; sleep .35"; shot $1
    expect "$1: the picture that fades out has glass" "${S[replays]} > replays && D[plates] == 0 && D[fill_failures] + D[coverage_failures] + D[gl_errors] == 0"
    sleep 2.3; snap; expect "$1: and nothing is left of it" "${S[bindings]} == 0 && ${S[pool_leases]} == 0 && ${S[pool_bytes]} == 0"
}
last still ''
for n in 1 2; do last resized-$n 'size 2 60 110 640 480 22\n'; last moved-$n 'move 2 200 210\n'; done
finish
