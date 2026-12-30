. /tmp/e2e/lib.sh
THEME=light
echo $THEME > ~/.local/state/system-theme; hyprctl reload >/dev/null; sleep .8
# The static look of one theme over every backdrop: contrast.py measures the ink of that theme.
hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true, adaptive = false })' >/dev/null
start back window stripes
start glass glass $THEME
say glass prepare; say glass activate; expect_event glass "active 2" "active"
snap; expect "plugin follows system-theme" "$([[ ${S[mode]} == $THEME ]]; echo $((!$?)))"
for p in stripes text white black; do
    say back "pattern $p" .4; shot $THEME-$p
    say glass blank .3; shot $THEME-$p-bare; say glass blank .3
done
snap; expect "static glass measures nothing" "${S[luma_reads]} == 0 && ${S[adaptive_flips]} == 0 && ${S[wakeups]} == 0"; [ "$(tones glass)" ] && expect "and says nothing" 0
expect "no plate, no failure" "${S[plates]} + ${S[coverage_failures]} + ${S[fill_failures]} + ${S[gl_errors]} == 0"
finish
