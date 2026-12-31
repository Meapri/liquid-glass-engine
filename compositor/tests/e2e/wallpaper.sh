. /tmp/e2e/lib.sh
# The shade over the wallpaper: as deep as the wallpaper asks for, there from its first frame, and still.
shade() { snap; expect "$1" "${S[wallpaper_shade]#*=} == $2"; } # LABEL THOUSANDTHS
like() { shot $2; local p=($(python3 /tmp/e2e/imgtool.py pixel $O/$2.png 900 600)); expect "$1" "${p[1]:--9} >= $3 - 1 && ${p[1]:--9} <= $3 + 1"; } # LABEL NAME GRAY
start back paper white
shade "white has a deep one" 346; like "and shows it" white 167
echo "settled"; delta sleep 2
expect "zero idle" "D[frames] == 0 && D[frames_requested] == 0 && D[luma_reads] == 0 && D[wakeups] == 0"
echo "things on it"; delta bash -c "echo 'damage 300 300 20 20 00ffff' >&${fd_back}; sleep .5"
shade "a small change leaves it" 346; expect "once and for all" "${S[wallpaper_shades]} == 1"
start glass glass light; say glass prepare; say glass activate; expect_event glass "active" "glass on it"
shade "glass leaves it" 346; expect "once and for all" "${S[wallpaper_shades]} == 1 && ${S[active_surfaces]} == 1"; say glass clear
sleep 1; say back "pattern gray" .5
shade "gray has none" 0; like "and is itself" gray 128
sleep 1; say back "pattern black" .5; shade "nor has black" 0
sleep 1; say back "pattern gray" .1; say back "pattern white" 1.4
shade "two in a row: the last one counts" 346; snap; expect "and the timer rests" "${S[timers]} == 0"
sleep 1; say back "pattern black" .5; start over window white; say back "pattern white" 1.2 # hidden: nothing of it is drawn
shade "a new one below a window is known all the same" 346; like "the window has none" window 255
echo quit >&${fd_over}; sleep .5; like "and it is there when the window goes" again 167
hyprctl eval 'hl.plugin.lumen_glass.configure{ enabled = true, wallpaper_shade = false }' > /dev/null; sleep .4
shade "Lua turns it off" 0; like "at once" off 255
hyprctl eval 'hl.plugin.lumen_glass.configure{ enabled = true }' > /dev/null; sleep .4; like "and on" on 167
hyprctl eval 'hl.plugin.lumen_glass.configure{ enabled = false }' > /dev/null; sleep .4; like "no engine, no shade" disabled 255
snap; expect "no GL error" "${S[gl_errors]} + ${S[fill_failures]} == 0"
finish
