. /tmp/e2e/lib.sh
THEME=light
echo $THEME > ~/.local/state/system-theme; hyprctl reload >/dev/null; sleep .8
start back window stripes
start glass glass $THEME
say glass prepare; say glass activate; expect_event glass "active 2" "active"
snap; expect "plugin follows system-theme" "$([[ ${S[mode]} == $THEME ]]; echo $((!$?)))"
for p in stripes text white black; do
    say back "pattern $p" .4; shot $THEME-$p
    say glass blank .3; shot $THEME-$p-bare; say glass blank .3
done
snap; expect "no plate, no failure" "${S[plates]} + ${S[coverage_failures]} + ${S[fill_failures]} + ${S[gl_errors]} == 0"
finish
