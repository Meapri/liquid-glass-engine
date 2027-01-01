. /tmp/e2e/lib.sh
# Out of a lock the windows grow as pictures of themselves (reveal.hpp). The glass of a rule is in the picture from the first frame on.
hyprctl eval 'hl.config({ decoration = { rounding = 14, rounding_power = 2.8 } })
for _, class in ipairs({ "firefox", "chromium" }) do hl.window_rule({ name = class, match = { class = "^" .. class .. "$" }, float = true, size = { 1120, 690 }, move = { 80, 56 } }) end' >/dev/null
rules() { hyprctl repl "local ok, err = hl.plugin.lumen_glass.set_window_rules({ $1 }) return tostring(ok) .. ' ' .. tostring(err)" | tr -d '"'; }
settle() { local last= i; for i in $(seq 40); do sleep .1; snap; [[ "${S[finish]} ${S[window_accent_draws]} ${S[timers]}" == "$last" ]] && break; last="${S[finish]} ${S[window_accent_draws]} ${S[timers]}"; done; }
ms() { echo $(( ${EPOCHREALTIME/./} / 1000 )); }
# How far the bar of a window that still grows is from its picture at rest, each point where it is by now: 0 to 255
apart() { python3 - "$1" "$2" <<'P'
import sys
exec(open("/tmp/e2e/contrast.py").read().split("inks = {")[0])
(w, h, n, a), (_, _, _, b) = (png(f"/tmp/out/{name}.png") for name in sys.argv[1:])
page = [x for x in range(w) if min(a[950][x * n:x * n + 3]) > 250]  # its white page, 1680 pixels wide in the end
scale = (page[-1] + 1 - page[0]) / 1680
off = [abs(a[round(600 + (y - 600) * scale)][round(960 + (x - 960) * scale) * n + k] - b[y][x * n + k]) for y in range(92, 202, 3) for x in range(150, 1770, 3) for k in range(3)]
print(round(sum(off) / len(off)), round(scale * 1000))
P
}
unlock() { # NAME DRAWN: what counts the glass of this window
    local i before began first=
    settle; shot $1-rest
    rm -f /tmp/lock.in; start lock lock gray; expect_event lock locked "$1: locked"; sleep .3; snap
    expect "$1: a locked screen keeps no glass of it" "${S[window_accent_islands]} == 0 && ${S[pool_leases]} == 0"
    [ -z "$3" ] || say back "$3" .2
    snap; before=${S[$2]}; began=$(ms); echo open >&$fd_lock
    for i in $(seq 40); do snap; (( ${S[window_accent_islands]} == 1 && ${S[$2]} > before + 2 )) && { first=$(( $(ms) - began )); break; }; sleep .01; done
    echo "    glass drawn after ${first:-never} ms"
    expect "$1: it grows with its glass" "${first:-9999} < 400"
    settle; sleep .3; shot $1-open
}
midway() { # NAME: a picture from the way. Its last part is slow: the window is almost there
    start lock lock gray; sleep .3; echo open >&$fd_lock; sleep .2; shot $1-midway; settle; sleep .3
    local off size; read -r off size <<< "$(apart $1-midway $1-open)"; echo "    at $size/1000 of its size the bar is $off of 255 from how it ends"
    expect "$1: and looks as it will in the end" "${size:-9999} < 1000 && ${off:-255} < 8"
}
start back window text
start fox window alphabar firefox
rules '{ match = "^firefox$", regions = { { edge = "top", size = 84, radius = 0, mode = "alpha" } } }' >/dev/null
unlock alpha finish "pattern aurora"; rm -f /tmp/lock.in; midway alpha
say fox quit .3
start chrome window browser-light chromium
rules '{ match = "^chromium$", regions = { { edge = "top", size = 84, mode = "chroma_key" } } }' >/dev/null
unlock keyed window_accent_draws; rm -f /tmp/lock.in; midway keyed
delta sleep 1; expect "zero idle" "D[frames] == 0 && D[frames_requested] == 0 && D[wakeups] == 0 && D[finish] == 0 && ${S[timers]} == 0"
expect "no failed fill, no plate, no GL error" "${S[coverage_failures]} + ${S[fill_failures]} + ${S[plates]} + ${S[gl_errors]} == 0"
finish
