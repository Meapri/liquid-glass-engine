. /tmp/e2e/adaptive-lib.sh
# The slider: one number changes all glass at once, on panels and on windows, without a reload and without capturing anything again.
tint() { hyprctl repl "local ok, err = hl.plugin.lumen_glass.configure({ glass_tint = $1 }) return tostring(ok) .. ' ' .. tostring(err)" | tr -d '"'; }
taken() { [[ $(tint $1) == true* ]]; echo $((!$?)); }
slide() { tint $1 >/dev/null; sleep .4; }
drag() { local i; for i in $(seq 0 5 100); do tint $((i / 100)).$(printf %02d $((i % 100))) >/dev/null; done; sleep .4; }
only_finish="D[d1] == 0 && D[d2] == 0 && D[finish] > 0 && D[luma_reads] == 0 && D[adaptive_flips] == 0 && D[allocations] == 0 && D[evictions] == 0 && D[gl_errors] == 0"
hyprctl eval 'hl.window_rule({ name = "chromium", match = { class = "^chromium$" }, float = true, size = { 420, 200 }, move = { 840, 590 } })' >/dev/null
hyprctl repl 'return hl.plugin.lumen_glass.set_window_rules({ { match = "^chromium$", regions = { { edge = "top", size = 84, radius = 12, profile = "balanced_optical", mode = "chroma_key", tolerance = 0.085, strength = 0.88 } } } })' >/dev/null
start back window aurora; APP_SUB=1 start chrome window browser-light chromium
open light; sleep .6; snap; expect "in the middle to begin with" "$([[ ${S[glass_tint]} == 0.5 ]]; echo $((!$?)))"
look t50-cached; tone=$(is light)
for t in 0 1; do
    delta slide $t.0; expect "$t: drawn again, nothing captured or measured" "$only_finish"
    snap; expect "$t: said in stats, and nothing else has changed" "$([[ ${S[glass_tint]} == $t.0 && ${S[enabled]} == true && ${S[adaptive]} == true && ${S[window_rules]} == 1 && ${S[window_accent_islands]} == 1 ]]; echo $((!$?)))"
    look t$t-cached; expect "$t: another look" "1 - $(same t$t-cached t50-cached 2)"
done
delta slide 1.0; expect "the same value again draws nothing" "D[frames] == 0 && D[finish] == 0"
delta drag; expect "a drag of 21 steps" "$only_finish && ${S[plates]} == 0"
slide 0.5; look back; expect "and back to the very same picture" "$(same back t50-cached 0)"
for v in -0.1 1.01 0/0 "'0.5'"; do expect "$v is refused" "$([[ $(tint $v) == nil*glass_tint* ]]; echo $((!$?)))"; done
snap; expect "and changes nothing" "$([[ ${S[glass_tint]} == 0.5 ]]; echo $((!$?))) && $(is light) == $tone"
rest "after all that"
echo "the panel over the glass of the window"
hyprctl dispatch 'hl.dsp.window.move({ x = 820, y = 60, window = "class:chromium" })' >/dev/null; sleep .5
delta slide 0.0; expect "what lies over other glass shows it as it is now" "D[d1] > 0 && D[gl_errors] == 0 && D[plates] == 0"; look over-cached
cycle; close; open light; sleep .6; look over-full
hyprctl dispatch 'hl.dsp.window.move({ x = 840, y = 590, window = "class:chromium" })' >/dev/null; sleep .5
# glass made afresh at this tint is the glass that got there
slide 0.5; close; open light; sleep .6; look t50-full
for t in 0 1; do slide $t.0; close; open light; sleep .6; look t$t-full; done
hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true })' >/dev/null; sleep .3; snap
expect "a whole configuration without one means the middle" "$([[ ${S[glass_tint]} == 0.5 ]]; echo $((!$?)))"
snap; expect "no failure" "${S[plates]} + ${S[coverage_failures]} + ${S[fill_failures]} + ${S[gl_errors]} == 0"
finish
