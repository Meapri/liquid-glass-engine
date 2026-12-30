. /tmp/e2e/adaptive-lib.sh
echo "gray window"
start back window gray
hyprctl dispatch 'hl.dsp.cursor.move({ x = 1279, y = 799 })' >/dev/null
for t in light dark; do
    theme $t; delta open $t
    expect "$t theme: no flip, the tone is told" "D[adaptive_flips] == 0 && $(is $t) && $(tone 3) > 450 && $(tone 3) < 550 && $(tones glass | wc -l) == 1"
    [ $t = light ] && { rest "gray"; close; }
done
echo "theme change over gray"; delta sync light; expect "there the theme decides, with a fade" "D[adaptive_flips] == 1 && $(is light) && D[d2] == 0 && D[luma_reads] == 0"
rest "after the theme"; close
echo "vivid colors count as bright as they look"
vivid() { say back "pattern $2" .5; theme $1; delta open $1; expect "$2 under the $1 theme: $3, $4 to $5" "$(is $3) && $(tone 3) >= $4 && $(tone 3) <= $5"; close; }
vivid light red light 451 471; vivid dark red dark 451 471 # in between: the theme decides
vivid dark orange light 644 664; vivid light blue dark 259 279

echo "a client of version 1, light ink, over white"; theme dark; say back "pattern white" .5
static dark want-v1
export GLASS_V1=1; delta open dark; unset GLASS_V1; look got-v1
expect "hears nothing, stays connected" "$([ -z "$(tones glass)" ] && kill -0 $pid_glass; echo $((!$?)))"
expect "its glass keeps to its ink, unmeasured" "D[luma_reads] == 0 && D[adaptive_flips] == 0 && D[wakeups] == 0 && $(same got-v1 want-v1 0)"
say glass text; expect_event glass "active 2" "and still works"
close
echo "turned off and on under an open panel"
open dark; before=$(tones glass | wc -l)
hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true, adaptive = false })' >/dev/null; sleep .4; look off
expect "off: static glass again" "$(same off want-v1 0)"; delta say back "pattern black" .4; expect "off: unmeasured" "D[luma_reads] == 0 && D[d2] == 3"
say back "pattern white" .3; hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true })' >/dev/null; sleep .6
expect "on: measured and told afresh" "$(is light) && $(tones glass | wc -l) == before + 1"; rest "on"
snap; expect "no failure" "${S[plates]} + ${S[coverage_failures]} + ${S[fill_failures]} + ${S[gl_errors]} == 0"
finish
