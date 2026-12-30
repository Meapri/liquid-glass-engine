. /tmp/e2e/lib.sh
start back window stripes
start glass glass light
say glass prepare; say glass activate; expect_event glass "active 2" "activate is applied with its commit"
hyprctl eval 'local t = { surfaceContainer = "#f3f3fc", rim = "#f4f3f9", caustic = "#d0d0e5", sigma = { .017, .016, .01 }, guard = .393 } hl.plugin.lumen_glass.set_palette({ revision = "77", light = t, dark = t and { surfaceContainer = "#191b21", rim = "#f4f3f9", caustic = "#d0d0e5", sigma = { .017, .016, .01 }, guard = .0863 } })' >/dev/null
say glass "revision 77"; say glass activate; expect_event glass "active" "known palette revision accepted"
say glass "revision 78"; say glass activate; expect_event glass "reason 3" "unknown palette revision rejected as unavailable"
say glass "revision none"
echo "handshake errors"
say glass wrong-size; expect_event glass "reason 2" "size that does not match the commit is invalid"
say glass garbage; expect_event glass "reason 2" "37 byte card array is invalid"
delta say glass activate-bare; expect_event glass "active" "replace with an otherwise empty commit, no frame marker"
snap; expect "that commit was counted as plain" "${S[plain_commits]} > 0"
echo "popup of the layer"
snap; surfaces=${S[active_surfaces]}
say glass popup-open .6; expect_event glass "active 2" "popup takes ownership of its own card"
snap; expect "popup is a second surface with a fourth card" "${S[active_surfaces]} == 2 && ${S[active_cards]} == 4 && ${S[plates]} == 0"
shot popup
cycle; delta sleep 1; expect "popup settles" "D[frames] == 0"
echo "parent text below the popup"; delta say glass text
expect "parent text never rebuilds the parent" "D[d1] <= 1"
say glass popup-close; snap; expect "popup gone" "${S[active_surfaces]} == 1 && ${S[active_cards]} == 3"
echo "disable and enable from Lua"
hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = false })' >/dev/null; sleep .3
expect_event glass "revoked reason 5" "disable revokes with revoked_config" 3
expect_event glass "global removed" "disable withdraws the global" 3
say glass prepare; expect_event glass "reason 3" "a prepare while disabled is refused"
hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true })' >/dev/null; sleep .3
expect_event glass "global added" "enable publishes it again" 3
say glass prepare; say glass activate; expect_event glass "active" "the new binding works"
echo "over budget"
hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true, budget_mib = 1 })' >/dev/null
say glass prepare; expect_event glass "reason 4" "a list beyond the budget is refused as over_budget"
snap; expect "pool respects the lowered limit" "${S[pool_bytes]} <= 1048576 && ${S[gl_errors]} == 0"
finish
