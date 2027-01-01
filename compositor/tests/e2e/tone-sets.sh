. /tmp/e2e/adaptive-lib.sh
# A menu belongs to its bar: `tone_follows` gives it the tone of the bar wherever its own backdrop lets the ink be read.
sets() { hyprctl eval "hl.plugin.lumen_glass.configure({ enabled = true, wallpaper_shade = false, tone_follows = { $1 } })" >/dev/null; sleep .4; }
of() { tones $1 | tail -1 | awk '{ print $2 }'; }
menu() { export GLASS_NS=menu; start menu glass dark; unset GLASS_NS; say menu blank; say menu prepare; say menu activate .6; expect_event menu "active 2" "the menu is there"; }
both() { [[ "$(of glass) $(of menu)" == "$1 $1" ]]; echo $((!$?)); }
theme dark; hyprctl dispatch 'hl.dsp.cursor.move({ x = 1279, y = 799 })' >/dev/null
sets ''; start back paper white; export GLASS_OVER=1; open dark; unset GLASS_OVER
expect "over white the bar is light" "$(is light)"
say back "pattern pale" 1.6; expect "and over pale gray it stays so" "$(is light)"
menu; expect "alone, the menu over pale gray has white ink" "$([[ $(of menu) == dark ]]; echo $((!$?)))"
delta sets '["menu"] = "lumen-e2e"'; expect "as one set it is as the bar, turned once" "$(both light) && D[adaptive_flips] == 1"
rest "one set"
say menu quit .4; rm /tmp/menu.in; menu; expect "opened anew it is so from the start" "$(both light)"
delta say back "pattern black" 1.8; expect "over black both turn, each once" "$(both dark) && D[adaptive_flips] == 2"
delta say back "pattern white" 1.8; expect "and back" "$(both light) && D[adaptive_flips] == 2"
say back "pattern pale" 1.6; expect "pale gray: both stay" "$(both light)"
delta sets ''; expect "taken apart, the menu has white ink again" "$([[ "$(of glass) $(of menu)" == "light dark" ]]; echo $((!$?))) && D[adaptive_flips] == 1"
sets '["menu"] = "nobody"'; expect "nobody to follow: white ink" "$([[ $(of menu) == dark ]]; echo $((!$?)))"
sets '["menu"] = "lumen-e2e", ["lumen-e2e"] = "menu"'; expect "two that follow each other settle" "$([[ $(of glass) == $(of menu) ]]; echo $((!$?)))"; rest "in a circle"
say glass quit .5; say menu text; snap; expect "the bar may go first" "${S[active_surfaces]} == 1 && ${S[gl_errors]} + ${S[rejected]} + ${S[plates]} + ${S[fill_failures]} == 0"
finish
