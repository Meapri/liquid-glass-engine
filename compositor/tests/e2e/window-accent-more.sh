. /tmp/e2e/lib.sh
# Window accents together with everything else: glass of the shell above them, animations, a natively blurred window, two bars at once.
hyprctl eval 'hl.config({ decoration = { rounding = 14, rounding_power = 2.8 }, animations = { enabled = true } })
for _, class in ipairs({ "chromium", "plain", "veiled" }) do hl.window_rule({ name = class, match = { class = "^" .. class .. "$" }, float = true, size = { 1120, 690 }, move = { 80, 56 } }) end
hl.window_rule({ name = "dim", match = { class = "^veiled$" }, opacity = 0.8 })' >/dev/null
rules() { hyprctl repl "local ok, err = hl.plugin.lumen_glass.set_window_rules({ $1 }) return tostring(ok) .. ' ' .. tostring(err)" | tr -d '"'; }
settle() { local last=-1 i; for i in $(seq 40); do sleep .1; snap; (( ${S[window_accent_draws]} == last && ${S[timers]} == 0 )) && break; last=${S[window_accent_draws]}; done; }
afresh() { hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true, attribution = false })' >/dev/null; sleep .1; hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true })' >/dev/null; say back "pattern aurora" .4; settle; } # every pyramid from scratch
bars='{ match = "chromium|veiled", exclude_fullscreen = false, regions = { { edge = "top", size = 84 }, { edge = "left", size = 200, inset = 8, profile = "clear_liquid" } } }'
start back window aurora
expect "rules" "$([[ $(rules "$bars") == true* ]]; echo $((!$?)))"
APP_SUB=1 start chrome window browser-dark chromium; settle; sleep .5; snap
expect "two bars on one window, after its animation" "${S[window_accent_islands]} == 2"
start glass glass light; say glass prepare; say glass activate; expect_event glass "active 2" "the shell gets its glass above them"; settle; sleep .5
echo "a bar draws below the shell"; delta say chrome "damage 500 20 90 12 ff9f0a" .5
expect "that is news for the shell's glass, not for the bar's own" "D[d1] >= 1 && D[d1] <= 3"
settle; shot stacked-cached; afresh; say chrome "damage 500 20 90 12 ff9f0a" .5; settle; shot stacked-full
echo "the page draws below the shell's sheet"; delta say chrome "damage 300 200 60 60 00ffff" .5
expect "only the sheet is rebuilt" "D[d1] == 1"
delta sleep 1; expect "zero idle" "D[frames] == 0 && D[frames_requested] == 0 && D[wakeups] == 0 && D[d1] == 0"
echo "the shell draws"; delta say glass text; expect "no news for the window" "D[d1] == 0 && D[d2] == 0"
say glass clear .4
hyprctl dispatch 'hl.dsp.focus({ window = "class:chromium" })' >/dev/null
hyprctl dispatch 'hl.dsp.window.fullscreen({ mode = "fullscreen" })' >/dev/null; sleep .9; settle; snap
expect "a rule may keep its glass in fullscreen" "${S[window_accent_islands]} == 2"; shot fullscreen
hyprctl dispatch 'hl.dsp.window.fullscreen({ mode = "fullscreen" })' >/dev/null; sleep .8
echo "closing, with a picture that fades out"
hyprctl dispatch 'hl.dsp.window.close({ window = "class:chromium" })' >/dev/null; sleep .06; shot closing; sleep .8; snap
expect "nothing is left of it" "${S[window_accent_islands]} == 0 && ${S[pool_leases]} == 0"
echo "a window at 0.8 with native blur"
start veiled window browser-light veiled; settle; sleep .4; shot veiled; snap; expect "has glass" "${S[window_accent_islands]} == 2"
rules '{ match = "veiled", regions = { { edge = "top", size = 84, mode = "alpha" } } }' >/dev/null; settle; shot alpha
echo "ten windows open and close"
for i in 1 2 3 4 5; do APP_SUB=1 start w$i window browser-dark chromium; done; rules "$bars" >/dev/null; settle; delta say w5 "damage 500 20 90 12 ff9f0a" .3; echo "    islands ${S[window_accent_islands]}, pool ${S[pool_bytes]} of ${S[pool_limit]}"
expect "the topmost ones have glass, and it stays" "${S[window_accent_islands]} >= 4 && D[d1] == 0"
expect "never more than half of the pool" "${S[pool_bytes]} <= ${S[pool_limit]} / 2"
for i in 1 2 3 4 5; do say w$i quit .1; done; say veiled quit .8; snap
expect "nothing left" "${S[window_accent_islands]} == 0 && ${S[pool_leases]} == 0"
start last window browser-light chromium; settle
hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = false })' >/dev/null; sleep .4; snap
expect "off means off" "${S[window_accent_islands]} == 0 && ${S[pool_bytes]} == 0"
hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true })' >/dev/null; settle; snap
expect "and on brings it back" "${S[window_accent_islands]} == 2"
expect "no failed fill, no plate, no GL error" "${S[coverage_failures]} + ${S[fill_failures]} + ${S[plates]} + ${S[gl_errors]} == 0"
hyprctl plugin unload ~/.local/lib/lumen-glass.so >/dev/null; sleep .5
expect "the plugin can go while its glass is on screen" "$(kill -0 $HPID 2>/dev/null; echo $((!$?)))"; shot unloaded
finish
