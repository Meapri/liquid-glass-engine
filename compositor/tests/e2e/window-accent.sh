. /tmp/e2e/lib.sh
# hardware cursor (see headless_cursor.cpp)
# Glass on the bars of applications that know nothing of it, over a vivid wallpaper: accent.py compares the pictures.
hyprctl eval 'hl.config({ cursor = { no_hardware_cursors = 0 }, decoration = { rounding = 14, rounding_power = 2.8 } })
for _, class in ipairs({ "chromium", "org.kde.dolphin", "t3code", "plain" }) do hl.window_rule({ name = class, match = { class = "^" .. class .. "$" }, float = true, size = { 1120, 690 }, move = { 80, 56 } }) end' >/dev/null
chrome='{ match = "^(google-chrome|chromium|brave-browser|vivaldi-stable)$", exclude_fullscreen = true, regions = { { edge = "top", size = 84, inset = 0, radius = 12, profile = "balanced_optical", mode = "chroma_key", tolerance = 0.085, strength = 0.88 } } }'
side='{ match = "^(org.kde.dolphin|t3code)$", regions = { { edge = "left", size = 220, radius = 12 } } }'
rules() { hyprctl repl "local ok, err = hl.plugin.lumen_glass.set_window_rules({ $1 }) return tostring(ok) .. ' ' .. tostring(err)" | tr -d '"'; }
# until the glass is there and its tone has settled
settle() { local last=-1 i; for i in $(seq 40); do sleep .1; snap; (( ${S[window_accent_draws]} == last && ${S[timers]} == 0 )) && break; last=${S[window_accent_draws]}; done; }
accent() { python3 /tmp/e2e/accent.py "$@"; local code=$?; expect "$1 $2" "$((!code))"; }
quiet="D[d1] == 0 && D[d2] == 0 && D[finish] == 0 && D[frames] == 0 && D[frames_requested] == 0 && D[wakeups] == 0 && D[gl_errors] == 0"
theme() { echo $1 > ~/.local/state/system-theme; hyprctl eval 'require("config.lumenglass").sync()' >/dev/null; sleep .3; }
hyprctl dispatch 'hl.dsp.cursor.move({ x = 640, y = 780 })' >/dev/null

start back window aurora
echo "no rules"; snap
expect "nothing of it runs without rules" "${S[window_rules]} == 0 && ${S[window_accent_islands]} == 0 && ${S[pool_bytes]} == 0"
expect "a bad rule is refused with a reason" "$([[ $(rules '{ match = "(", regions = { { edge = "top", size = 84 } } }') == nil*match* ]]; echo $((!$?)))"

APP_SUB=1 start chrome window browser-light chromium # the page is in a subsurface, as in the real one
start files window sidebar-dark org.kde.dolphin
hyprctl dispatch 'hl.dsp.window.close({ window = "class:org.kde.dolphin" })' >/dev/null; sleep .3
for t in light dark; do say chrome "pattern browser-$t" .4; shot chrome-$t-before; done
delta sleep 1; expect "and no frame either" "$quiet"
say chrome "pattern browser-light" .4

echo "A. a browser"
expect "the rules are accepted" "$([[ $(rules "$chrome, $side") == true* ]]; echo $((!$?)))"
settle; snap; expect "one island, drawn" "${S[window_accent_islands]} == 1 && ${S[window_accent_draws]} > 0 && ${S[window_rules]} == 2"
shot chrome-light-after; accent chrome light
say chrome "pattern browser-dark" .4; settle; shot chrome-dark-after; accent chrome dark
theme dark; settle; shot chrome-dark-night; accent same chrome-dark-night chrome-dark-after # the bar's own color decides, not the system's
theme light; settle

echo "C. static for 3 seconds"; delta sleep 3; expect "zero idle" "$quiet && ${S[timers]} == 0"
echo "a pointer over the bar"
sweep() { local i; for i in $(seq 60); do hyprctl dispatch "hl.dsp.cursor.move({ x = $((90 + i * 18)), y = $((60 + i % 8 * 9)) })" >/dev/null; sleep .012; done; sleep .2; }
glasses=${S[window_accent_glasses]}; delta sweep
expect "a sweep turns the light and rebuilds nothing" "D[d1] == 0 && D[d2] == 0 && D[light_turns] > 10 && D[gl_errors] == 0 && ${S[window_accent_glasses]} > $glasses"
expect "and finishes only rims" "D[finish_pixels] < D[finish] * 1680 * 126 * 6 / 10"
delta sleep 2; expect "zero idle again" "$quiet"
echo "own drawing"; delta bash -c "for i in 1 2 3 4 5 6; do echo \"damage 200 60 60 9 e8eae\$i\" >&${fd_chrome}; sleep .06; done; sleep .3"
expect "the bar may draw as it likes" "D[d1] == 0 && D[d2] == 0 && D[frames] > 0"
delta bash -c "for i in 1 2 3 4 5 6; do echo \"damage 300 400 300 90 0000f\$i\" >&${fd_chrome}; sleep .06; done; sleep .3"
expect "so may the page, and the bar is not even drawn again" "D[d1] == 0 && D[d2] == 0 && D[finish] == 0"
echo "a new backdrop"; delta say back "damage 700 20 60 80 ffff00" .4; expect "rebuilds the glass once" "D[d1] == 1 && D[d2] == 1"
settle; shot backdrop-cached
rules "" >/dev/null; sleep .2; rules "$chrome, $side" >/dev/null; settle; shot backdrop-full
say chrome "pattern browser-dark" .3; say back "pattern aurora" .4; settle

echo "fullscreen"
hyprctl dispatch 'hl.dsp.focus({ window = "class:chromium" })' >/dev/null
full() { hyprctl dispatch 'hl.dsp.window.fullscreen({ mode = "fullscreen" })' >/dev/null; sleep .6; }
full; settle; snap; expect "no island in fullscreen" "${S[window_accent_islands]} == 0 && ${S[pool_leases]} == 0"; shot fullscreen-with
rules "" >/dev/null; sleep .4; shot fullscreen-without; accent same fullscreen-with fullscreen-without; full
rules "$chrome, $side" >/dev/null; settle; snap; expect "and one again afterwards" "${S[window_accent_islands]} == 1"
say chrome quit .5; snap; expect "a closed window leaves nothing" "${S[window_accent_islands]} == 0 && ${S[pool_leases]} == 0"

echo "B. a file manager"
rules "" >/dev/null
start side window sidebar-dark org.kde.dolphin; sleep .3
for t in dark light; do say side "pattern sidebar-$t" .4; shot sidebar-$t-before; done
rules "$chrome, $side" >/dev/null
say side "pattern sidebar-dark" .4; settle; shot sidebar-dark-after; accent sidebar dark
say side "pattern sidebar-light" .4; settle; shot sidebar-light-after; accent sidebar light
delta sleep 2; expect "zero idle" "$quiet"
echo "moved, resized and covered"
hyprctl dispatch 'hl.dsp.focus({ window = "class:org.kde.dolphin" })' >/dev/null
hyprctl dispatch 'hl.dsp.window.move({ x = 40, y = 30, relative = true })' >/dev/null; settle; shot moved-cached
rules "" >/dev/null; sleep .2; rules "$chrome, $side" >/dev/null; settle; shot moved-full
snap; expect "no failed fill, no plate, no GL error" "${S[coverage_failures]} + ${S[fill_failures]} + ${S[plates]} + ${S[gl_errors]} == 0"
echo "    pool peak ${S[pool_peak]} of ${S[pool_limit]} bytes"
start cover window browser-light plain; say side quit .5; snap; expect "a window without a rule has no accent" "${S[window_accent_islands]} == 0 && ${S[window_rules]} == 2"
say cover quit
rules "" >/dev/null; snap; expect "without rules nothing is left" "${S[pool_bytes]} == 0 && ${S[window_accent_islands]} == 0"
finish
