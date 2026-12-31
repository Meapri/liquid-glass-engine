. /tmp/e2e/lib.sh
# hardware cursor (see headless_cursor.cpp)
# Glass of applications together with everything else: a full pool, glass of the shell above it, two monitors, animations, sudden ends.
. /tmp/e2e/guest-lib.sh
start back window aurora; start app window app guest; tell app blank; for x in 641 640; do hyprctl dispatch "hl.dsp.cursor.move({ x = $x, y = 780 })" >/dev/null; done; settle; shot glass # the light comes from the pointer

echo "A. too little memory for everybody"
configure "enabled = true, budget_mib = 5"; start glass glass light; say glass prepare; say glass activate; expect_event glass "active 2" "the shell gets all of its glass"; settle
echo "    ${S[window_denied]} window without, ${S[pool_bytes]} of ${S[pool_limit]} bytes"
expect "at the cost of the window, which stays readable" "${S[window_denied]} == 1 && ${S[plates]} > 0 && ${S[pool_bytes]} <= ${S[pool_limit]}"; shot denied
delta sleep 1; expect "zero idle" "$quiet"
say app "side 220" .3; expect_event app "rejected .* reason 4" "a window asks for more and is refused"
say glass clear .4; settle; tell app "side 180"; expect "the shell is gone: the window has its glass again" "${S[window_denied]} == 0"
say glass quit .3; settle; shot recovered; configure "enabled = true, budget_mib = 32"
check "as before" same glass recovered


worn=${S[plates]}
echo "B. below the shell"
start shell glass light; say shell prepare; say shell activate; expect_event shell "active 2" "the shell has glass above the window's"; settle
delta say back "damage 100 60 20 12 ffff00" .4; expect "a change below both goes through both" "D[d1] >= 2 && D[d1] <= 5"
settle; shot stacked-cached; hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true, attribution = false })' >/dev/null; sleep .1
hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true })' >/dev/null; say back "damage 100 60 20 12 ffff00" .4; settle; shot stacked-full
typing app; delta say app "damage 300 640 60 40 00ffff" .4; expect "the content of the window is news for the shell only" "D[d1] <= 1 && ${S[window_denied]} == 0"
delta say shell text; expect "and that of the shell for nobody" "D[d1] == 0"
delta sleep 1; expect "zero idle" "$quiet"
say shell quit .4; tell app "side 180"; tell back "pattern aurora"; shot alone; check "alone again" same glass alone

echo "C. sizes and places"
hyprctl dispatch 'hl.dsp.window.resize({ x = -200, y = -90, relative = true, window = "class:guest" })' >/dev/null; settle; shot smaller
hyprctl dispatch 'hl.dsp.window.resize({ x = 200, y = 90, relative = true, window = "class:guest" })' >/dev/null; settle
hyprctl dispatch 'hl.dsp.window.move({ x = 80, y = 56, window = "class:guest" })' >/dev/null; settle; shot resized; check "resized there and back" same glass resized
hyprctl eval 'hl.monitor({ output = "", mode = "1920x1200@60", position = "auto", scale = 1.5 })' >/dev/null; hyprctl output create headless >/dev/null; sleep 1
before=${S[pool_leases]}; hyprctl dispatch 'hl.dsp.window.move({ x = 700, y = 56, window = "class:guest" })' >/dev/null; settle
echo "    $(hyprctl monitors | grep -c ^Monitor) monitors, ${S[pool_leases]} pyramids, before $before"
expect "across two monitors its header has glass on both" "${S[pool_leases]} == 3 && ${S[plates]} == $worn"
delta sleep 1; expect "zero idle" "$quiet"
hyprctl dispatch 'hl.dsp.window.move({ x = 80, y = 56, window = "class:guest" })' >/dev/null; settle; expect "and back on one" "${S[pool_leases]} == 2"
hyprctl output remove "$(hyprctl monitors | sed -n 's/^Monitor \([^ ]*\).*/\1/p' | tail -1)" >/dev/null; sleep .6; settle; shot single; check "one monitor again" same glass single

echo "D. comes and goes with animations"
hyprctl eval 'hl.config({ animations = { enabled = true } }) ' >/dev/null; tell back "pattern red"
hyprctl dispatch 'hl.dsp.window.resize({ x = 100, y = 40, relative = true, window = "class:guest" })' >/dev/null; for i in 1 2 3 4; do shot grow-$i; done; settle; shot grow-5
check "the glass fits while the window grows" follow grow-1 grow-2 grow-3 grow-4 grow-5
say back "pattern aurora" .3; hyprctl eval 'hl.window_rule({ name = "veil", match = { class = "^guest$" }, opacity = 0.8 })' >/dev/null; sleep .8; settle; shot veiled
expect "half transparent as its window" "${S[pool_leases]} == 2"
say app menu-open .5; hyprctl dispatch 'hl.dsp.window.close({ window = "class:guest" })' >/dev/null; sleep .06; shot closing; sleep 1; snap
expect "a closed window leaves nothing, nor does its menu" "${S[pool_leases]} == 0 && ${S[active_surfaces]} == 0 && ${S[bindings]} == 0"
start two window app guest; settle; say two menu-open .4; kill -9 "$(pgrep -x client | tail -1)"; sleep 1; snap
expect "nor one that was killed" "${S[pool_leases]} == 0 && ${S[bindings]} == 0"
expect "no failed fill, no GL error" "${S[coverage_failures]} + ${S[fill_failures]} + ${S[gl_errors]} == 0"
start three window app guest; settle; say three menu-open .4; hyprctl plugin unload ~/.local/lib/lumen-glass.so >/dev/null; sleep .5
expect "the plugin can go while its glass is on screen" "$(kill -0 $HPID 2>/dev/null; echo $((!$?)))"; shot unloaded
expect_event three "revoked" "and says so" 3
finish
