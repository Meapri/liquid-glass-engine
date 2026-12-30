. /tmp/e2e/lib.sh
start back window stripes
start glass glass light
hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true, attribution = false })' >/dev/null
say glass prepare; say glass activate; expect_event glass "active 2" "active without the attribution hooks"
snap; expect "attribution reports degraded" "$([[ ${S[attribution]} == degraded ]]; echo $((!$?)))"
sleep 1; echo "settled, 3 seconds"; delta sleep 3
expect "zero idle" "D[d1] == 0 && D[finish] == 0 && D[frames] == 0"
echo "own text"; delta say glass text
expect "own text cannot be told apart and rebuilds" "D[d1] == 3"
cycle; echo "gap damage"; delta say back "damage 652 420 10 25 00ffff"
expect "gap damage still rebuilds nothing" "D[d1] == 0 && D[finish] == 0"
echo "damage behind card 2"; delta say back "damage 300 300 20 20 00ffff"
expect "damage behind a card rebuilds that card" "D[d1] == 1"
hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true })' >/dev/null; say glass text; cycle
snap; expect "strict again" "$([[ ${S[attribution]} == strict ]]; echo $((!$?)))"
delta say glass text; expect "own text is free again" "D[d1] == 0"
finish
