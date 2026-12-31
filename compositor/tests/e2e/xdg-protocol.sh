. /tmp/e2e/lib.sh
# hardware cursor (see headless_cursor.cpp)
# A window and its popup that ask for glass themselves (lumen_glass_v1 on an xdg_toplevel and an xdg_popup), and a rule
# for a window whose bar is transparent. guest.py compares the pictures.
. /tmp/e2e/guest-lib.sh
start back window aurora

echo "A. a window with a header bar and a sidebar"
start app window app guest; expect_event app "active 1" "a window gets its glass with its first frame" 3
tell app blank
expect "two cards, on screen" "${S[window_surfaces]} == 1 && ${S[active_cards]} == 2 && ${S[pool_leases]} == 2 && ${S[plates]} == 0"
shot glass
delta sleep 3; expect "3 seconds of nothing" "$quiet"
delta sweep; expect "a sweep turns the light and rebuilds nothing" "D[d1] == 0 && D[d2] == 0 && D[light_turns] > 10 && D[gl_errors] == 0"
hyprctl dispatch 'hl.dsp.cursor.move({ x = 640, y = 780 })' >/dev/null; sleep .2
typing app; delta typing app # the first of them repaint older buffers
expect "the content may draw as it likes" "D[d1] == 0 && D[finish] == 0 && D[frames] > 0"
say app "style 0"; delta say back "damage 100 300 60 60 ffff00" .4; expect "a new backdrop rebuilds the card above it once" "D[d1] == 1 && D[d2] == 1"
tell back "pattern aurora"; shot glass
expect_event app "active" "no tone was sent" ; expect "a window follows its own theme" "$(tones app | wc -l) == 0"
for s in 1 2; do tell app "style $s"; shot style-$s; done; tell app "style 0"
check "light ink and dark ink are two kinds of glass" within style-1 style-2 $side $header
check "neutral glass is that of the light system" same glass style-2
hyprctl dispatch 'hl.dsp.window.move({ x = 40, y = 20, relative = true, window = "class:guest" })' >/dev/null; settle
hyprctl dispatch 'hl.dsp.window.move({ x = -40, y = -20, relative = true, window = "class:guest" })' >/dev/null; settle; shot moved
check "moved there and back" same glass moved
configure "enabled = false"; expect_event app "revoked reason 5" "off revokes it"; blur false; sleep .4; shot raw; blur true
configure "enabled = true"; sleep .2; tell app "side 180"; shot again
check "glass on the cards, and not one pixel elsewhere" cards glass raw $side $header
check "back as it was" same glass again

echo "B. its context menu"
tell app menu-open; expect_event app "active" "a popup of a window gets glass"
expect "a card more" "${S[window_surfaces]} == 2 && ${S[active_cards]} == 3 && ${S[pool_leases]} == 3"; shot menu
delta sleep 1; expect "zero idle" "$quiet"
tell app menu-close; expect "dismissed, and its memory with it" "${S[window_surfaces]} == 1 && ${S[pool_leases]} == 2"; shot dismissed
check "nothing is left of it on the screen" same glass dismissed
check "it was glass, and stayed where it is" within menu glass 590,515,322,258
say app menu-open .5; say app menu-drop .3; expect_event app "revoked reason 6" "a surface that lost its role loses its glass"; snap
expect "and its memory" "${S[window_surfaces]} == 1 && ${S[pool_leases]} == 2"

echo "C. the sidebar moves"
tell back "pattern red"; shot follow-180
say app sweep .3; for i in 1 2 3 4 5 6; do shot follow-$i; sleep .07; done; say app stop .3
tell app "side 260"; shot follow-260
check "the glass is exactly as wide in every frame" follow follow-180 follow-1 follow-2 follow-3 follow-4 follow-5 follow-6 follow-260
delta say app "side 260" .3; expect "the same cards again cost nothing new" "D[d1] == 0"
say back "pattern aurora" .3; say app "side 0" .4; settle
expect "collapsed: no card, no memory" "${S[active_cards]} == 0 && ${S[pool_leases]} == 0"; shot collapsed
configure "enabled = false"; sleep .3; shot collapsed-raw; configure "enabled = true"; sleep .2
check "and nothing to see" same collapsed collapsed-raw

echo "D. rules and fullscreen"
expect "a rule for the same window" "$([[ $(rules '{ match = "guest", regions = { { edge = "top", size = 84 } } }') == true* ]]; echo $((!$?)))"
settle; expect "applies while it has no glass object in use" "${S[window_accent_islands]} == 1"
tell app "side 180"; expect "but the protocol comes first" "${S[window_accent_islands]} == 0 && ${S[active_cards]} == 2"; shot ruled
check "with the same picture" same glass ruled
say app "side 0" .3; settle; expect "even while its sidebar is away" "${S[window_accent_islands]} == 0 && ${S[active_cards]} == 0"
say app "side 180" .3; rules "" >/dev/null; settle
hyprctl dispatch 'hl.dsp.focus({ window = "class:guest" })' >/dev/null
plates=${S[plates]}; full; settle; expect "fullscreen: no glass, no plate, no memory" "${S[pool_leases]} == 0 && ${S[plates]} == $plates"; shot fullscreen
delta sleep 1; expect "zero idle" "$quiet"
configure "enabled = false"; sleep .3; shot fullscreen-raw; configure "enabled = true"; sleep .2; say app "side 180" .3
check "the window alone" same fullscreen fullscreen-raw
full; settle; shot windowed; expect "and it is back" "${S[pool_leases]} == 2"
check "as before" same glass windowed

echo "E. a rule for a window whose bar is transparent"
say app quit .3; start fox window alphabar firefox; blur false; sleep .4; shot fox-raw; blur true
rules '{ match = "firefox", regions = { { edge = "top", size = 84, mode = "alpha" } } }' >/dev/null; settle; shot fox-glass
expect "glass below it" "${S[window_accent_islands]} == 1 && ${S[pool_leases]} == 1"; draws=${S[window_accent_draws]}
check "only below its bar" cards fox-glass fox-raw 80,56,1120,84
delta sleep 1; expect "zero idle" "$quiet"
typing fox; delta typing fox; expect "the page draws for free" "D[d1] == 0 && D[finish] == 0"
tell fox "pattern clearbar"; shot fox-clear
tell fox "pattern alphabar"; shot fox-glass
check "the bar as it is, on real glass" over fox-glass fox-clear
expect "nothing is laid over the window" "${S[window_accent_draws]} == $draws && ${S[plates]} == $plates"
delta sweep; expect "its light turns, too" "D[d1] == 0 && D[light_turns] > 10"
say fox quit .5; snap; expect "nothing is left" "${S[pool_leases]} == 0"
expect "no failed fill, no GL error" "${S[coverage_failures]} + ${S[fill_failures]} + ${S[gl_errors]} == 0"
finish
