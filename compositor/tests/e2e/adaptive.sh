. /tmp/e2e/adaptive-lib.sh
echo "dark theme over a white window"; theme dark
hyprctl dispatch 'hl.dsp.cursor.move({ x = 1279, y = 799 })' >/dev/null
start back window white
static light want-light
delta open dark
expect "one flip" "D[adaptive_flips] == 1 && D[luma_reads] >= 1"
expect "client hears light, above 900" "$(is light) && $(tone 3) > 900 && $(tones glass | wc -l) == 1"
expect "a fade of about 220 ms, and only finishes" "D[frames] >= 8 && D[frames] <= 24 && D[d2] <= 6"
rest "light"; look got-light
expect "dark glass became exactly the light glass" "$(same got-light want-light 0)"
expect "GPU errors, plates, failures: none" "${S[gl_errors]} + ${S[plates]} + ${S[coverage_failures]} + ${S[fill_failures]} == 0"

echo "the window turns black under the open panel"
delta say back "pattern black" .8
expect "one change is enough once it stays, and flips once" "D[adaptive_flips] == 1 && $(is dark) && $(tone 3) < 100 && $(tones glass | wc -l) == 2"
expect "the fade itself builds no pyramid" "D[d2] == 3 && D[frames] >= 8 && D[frames] <= 24"
rest "dark"
echo "nearly as bright as paper: between the thresholds it stays as it is"
delta say back "pattern pale" .6; expect "no flip" "D[adaptive_flips] == 0 && D[luma_reads] >= 1 && $(tones glass | wc -l) == 2"
rest "pale"
echo "a stripe of white passes: black, white, black within 100 ms"
say back "pattern black" .4
delta bash -c "echo 'pattern white' >&${fd_back}; sleep .05; echo 'pattern black' >&${fd_back}; sleep .6"
expect "no strobe" "D[adaptive_flips] == 0 && $(tones glass | wc -l) == 2"
echo "pointer sweep"; delta bash -c 'for i in $(seq 30); do hyprctl dispatch "hl.dsp.cursor.move({ x = $((i * 40)), y = 790 })" >/dev/null; done; sleep .3'
hyprctl dispatch 'hl.dsp.cursor.move({ x = 1279, y = 799 })' >/dev/null; sleep .3
echo "clear and activate again: fresh, and told again"
say glass clear; snap; expect "nothing left" "${S[pool_leases]} == 0"
say glass prepare; say glass activate .6; expect "first capture tells the tone once more" "$(tones glass | wc -l) == 3 && $(is dark)"
close

echo "light theme over a black window"; theme light
static dark want-dark
delta open light
expect "client hears dark, below 100" "$(is dark) && $(tone 3) < 100 && $(tones glass | wc -l) == 1 && D[adaptive_flips] == 0"
rest "dark"; look got-dark
expect "light glass became exactly the dark glass" "$(same got-dark want-dark 0)"
close
snap; expect "no failure" "${S[plates]} + ${S[coverage_failures]} + ${S[fill_failures]} + ${S[gl_errors]} == 0"
finish
