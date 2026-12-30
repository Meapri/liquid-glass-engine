# Sourced by adaptive.sh and adaptive-theme.sh.
. /tmp/e2e/lib.sh
# Glass follows what is behind it. The client binds version 2 and hears of it, one with version 1 does not and keeps its glass.
theme() { echo $1 > ~/.local/state/system-theme; hyprctl reload >/dev/null; sleep .8; }
sync() { echo $1 > ~/.local/state/system-theme; hyprctl eval 'require("config.lumenglass").sync()' >/dev/null; sleep .3; } # without a reload, which repaints everything
open() { start glass glass $1; say glass blank; say glass prepare; say glass activate "${2:-.6}"; expect_event glass "active 2" "active, $1 ink on $1 glass"; }
close() { say glass quit .3; wait $pid_glass 2>/dev/null; rm /tmp/glass.in; }
tone() { tones glass | tail -1 | awk '{ print $'$1' }'; } # 2: light or dark, 3: luminance in 1000ths
is() { [[ $(tone 2) == "$1" ]]; echo $((!$?)); }
same() { python3 /tmp/e2e/imgtool.py same $O/$1.png $O/$2.png "$3" >/dev/null; echo $((!$?)); }
look() { hyprctl dispatch 'hl.dsp.cursor.move({ x = 1279, y = 300 })' >/dev/null; hyprctl dispatch 'hl.dsp.cursor.move({ x = 1279, y = 799 })' >/dev/null; sleep .3; shot $1; } # always under the same light
static() { # the look of one theme without any adapting, for comparison
    hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true, adaptive = false })' >/dev/null
    local was=$(cat ~/.local/state/system-theme); sync $1; open $1; look $2; close; sync $was; hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true })' >/dev/null; }
rest() { sleep .5; delta sleep 2
    expect "$1: at rest there is no frame, readback, timer or wakeup" "D[frames] == 0 && D[frames_requested] == 0 && D[finish] == 0 && D[d2] == 0 && D[luma_reads] == 0 && D[wakeups] == 0 && ${S[timers]} == 0"; }
