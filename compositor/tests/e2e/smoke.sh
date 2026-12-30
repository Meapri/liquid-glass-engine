. /tmp/e2e/lib.sh
hyprctl plugin list
hyprctl repl 'return tostring(hl.plugin.lumen_glass and hl.plugin.lumen_glass.ready())'
start back window stripes
start glass glass light
say glass prepare
say glass activate
sleep .5
cat $O/glass.log
snap; for k in "${!S[@]}"; do echo "$k=${S[$k]}"; done | sort | tr '\n' ' '; echo
shot smoke
grep -i "lumen" $O/hyprland.log | head
finish
