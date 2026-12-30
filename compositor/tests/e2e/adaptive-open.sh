. /tmp/e2e/adaptive-lib.sh
# A panel as a shell opens it: unmapped, asks, and draws its first frame after the answer. That one has to be right.
until_shown() { local i; for i in $(seq 40); do spoken glass | grep -q active && break; sleep .05; done; sleep .5; }
panel() { export GLASS_LATE=1; start glass glass $1; unset GLASS_LATE; until_shown; } # `static` opens as the other scenes do
reopen() { say glass unmap .3; say glass remap .1; until_shown; }
asks() { [[ $(tail -n 3 $O/glass.log | cut -d' ' -f1 | tr '\n' ' ') == "tone prepared active " ]]; echo $((!$?)); } # the last opening
right() { expect "$1: told before the answer, once, and nothing flips" "$(asks) && $(is $2) && D[looked_ahead] == 1 && D[adaptive_flips] == 0 && $(tones glass | wc -l) == $3"; }

echo "an empty screen, as a session starts with"; theme light; delta panel light
expect "says nothing about what comes: not looked at" "D[looked_ahead] == 0"; close
echo "dark theme over a white window"; theme dark; hyprctl dispatch 'hl.dsp.cursor.move({ x = 1279, y = 799 })' >/dev/null
start back window white
static light want-light
delta panel dark; right "first opening" light 1; expect "it is white" "$(tone 3) > 900"
rest "open"; say glass blank .4; look got-light; say glass blank .3; expect "exactly the light glass" "$(same got-light want-light 0)"
delta reopen; right "second opening" light 2
say glass unmap .3; say back "pattern black" .4; delta bash -c "echo remap >&${fd_glass}; sleep .8"; right "over black by now" dark 3
delta say back "pattern white" .8; expect "while it is open a new backdrop still fades" "D[adaptive_flips] == 1 && $(is light) && D[frames] >= 8 && D[looked_ahead] == 0"
say glass clear .3; delta say glass activate .6; expect "its cards went and came back: as the client was told, without a flip" "D[adaptive_flips] == 0 && $(is light) && $(tones glass | wc -l) == 4"
echo "after five quiet seconds, when the compositor has dropped its work buffers"
say glass unmap 6.5; delta bash -c "echo remap >&${fd_glass}; sleep .8"; right "opening" light 5
echo "black above, white below: it looks where the cards are"
say glass unmap .3; say back "pattern split" .4; delta bash -c "echo remap >&${fd_glass}; sleep .8"; right "opening" dark 6; expect "black" "$(tone 3) < 60"
for turn in 1 2 3 6; do
    say glass unmap .3; hyprctl eval "hl.monitor({ output = '', mode = '1920x1200@60', position = '0x0', scale = 1.5, transform = $turn })" >/dev/null; sleep .8
    delta bash -c "echo remap >&${fd_glass}; sleep .8"; expect "monitor turned, transform $turn: told dark, no flip" "$(asks) && $(is dark) && $(tone 3) < 200 && D[looked_ahead] == 1 && D[adaptive_flips] == 0"
done
say glass unmap .3; hyprctl eval "hl.monitor({ output = '', mode = '1920x1200@60', position = '0x0', scale = 1.5, transform = 0 })" >/dev/null; sleep .8
echo "it looked at another picture: a black one, and now it is gray"
say glass unmap .3; say back "pattern black" .4; theme light
delta bash -c "echo remap >&${fd_glass}; echo 'pattern gray' >&${fd_back}; sleep .8"; expect "the theme decides after all" "$(is light) && D[adaptive_flips] <= 1"
say glass unmap .3; theme dark
echo "gray: the theme decides"
say back "pattern gray" .4; delta bash -c "echo remap >&${fd_glass}; sleep .8"; expect "told dark before the answer" "$(asks) && $(is dark) && $(tone 3) > 450 && $(tone 3) < 550 && D[adaptive_flips] == 0"
close
echo "a client of version 1"; say back "pattern white" .4; export GLASS_V1=1; delta panel dark; unset GLASS_V1
expect "is neither told nor looked at" "D[looked_ahead] == 0 && D[luma_reads] == 0 && $(tones glass | wc -l) == 0"; close
echo "light theme over a black window"; theme light; say back "pattern black" .4
static dark want-dark
delta panel light; right "first opening" dark 1; rest "open"; say glass blank .4; look got-dark; expect "exactly the dark glass" "$(same got-dark want-dark 0)"; close
snap; expect "no failure" "${S[plates]} + ${S[coverage_failures]} + ${S[fill_failures]} + ${S[gl_errors]} == 0"
finish
