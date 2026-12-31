# Sourced by the xdg-protocol scenes after lib.sh. Windows of 1120 x 690 points, guest.py compares their pictures.
hyprctl eval 'hl.config({ cursor = { no_hardware_cursors = 0 }, decoration = { rounding = 14, rounding_power = 2.8 } })
for _, class in ipairs({ "guest", "firefox" }) do hl.window_rule({ name = class, match = { class = "^" .. class .. "$" }, float = true, size = { 1120, 690 }, move = { 80, 56 } }) end' >/dev/null
rules() { hyprctl repl "local ok, err = hl.plugin.lumen_glass.set_window_rules({ $1 }) return tostring(ok) .. ' ' .. tostring(err)" | tr -d '"'; }
configure() { hyprctl eval "hl.plugin.lumen_glass.configure({ $1 })" >/dev/null; }
check() { local name=$1 code; shift; python3 /tmp/e2e/guest.py "$@"; code=$?; expect "$name" "$code == 0"; }
settle() { local last=-1 i; for i in $(seq 40); do sleep .1; snap; (( ${S[finish]} == last && ${S[timers]} == 0 )) && break; last=${S[finish]}; done; }
tell() { # CLIENT COMMAND: until a frame with glass shows it, however busy the machine is
    snap; local before=${S[frames]} i; say "$1" "$2" .1
    for i in $(seq 60); do snap; (( ${S[frames]} > before )) && break; sleep .05; done; settle
}
full() { hyprctl dispatch 'hl.dsp.window.fullscreen({ mode = "fullscreen" })' >/dev/null; sleep .5; }
typing() { # CLIENT: its content draws six times, each in a frame of its own
    local i k before; for i in 1 2 3 4 5 6; do
        snap; before=${S[frames]}; say $1 "damage 400 400 300 90 0000f$i" .03
        for k in $(seq 40); do snap; (( ${S[frames]} > before )) && break; sleep .02; done
    done
}
sweep() { local i; for i in $(seq 60); do hyprctl dispatch "hl.dsp.cursor.move({ x = $((90 + i * 18)), y = $((60 + i % 8 * 9)) })" >/dev/null; sleep .012; done; sleep .2; }
quiet="D[frames] == 0 && D[frames_requested] == 0 && D[wakeups] == 0 && D[finish] == 0 && D[d1] == 0 && S[timers] == 0"
blur() { hyprctl eval "hl.config({ decoration = { blur = { enabled = $1 } } })" >/dev/null; } # Hyprland's own: it would show in the corners of a picture without glass
side=80,102,180,644 header=80,56,1120,46
hyprctl dispatch 'hl.dsp.cursor.move({ x = 640, y = 780 })' >/dev/null
