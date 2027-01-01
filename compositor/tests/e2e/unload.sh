. /tmp/e2e/lib.sh
start back window stripes
start glass glass light
say glass prepare; say glass activate; expect_event glass "active 2" "active before the first unload"
for round in 1 2 3; do
    echo "round $round"
    [ $round = 2 ] && (for i in $(seq 40); do echo text; echo activate; sleep .02; done >&${fd_glass}) & # busy client
    sleep .2
    echo off > ~/.local/state/lumen-glass; hyprctl reload >/dev/null; sleep 1.2
    expect "plugin is unloaded" "$(hyprctl plugin list | grep -c lumen-glass) == 0"
    expect "its code left the compositor" "$(grep -c 'lib/lumen-glass\.so' /proc/$HPID/maps) == 0" # else the next load is the old one
    expect "compositor survived" "$(kill -0 $HPID 2>/dev/null; echo $((!$?)))"
    grep -q "revoked reason 5" <(tail -90 $O/glass.log) && expect "client got revoked" 1 || expect "client got revoked" 0
    say glass prepare; expect_event glass "reason 3" "the inert object refuses politely"
    [ $round = 3 ] && { say glass destroy-glass; say glass text; } # destroyed while nobody is loaded
    rm ~/.local/state/lumen-glass; hyprctl reload >/dev/null; sleep 1.4
    expect "plugin is back" "$(hyprctl plugin list | grep -c lumen-glass) > 0"
    say glass prepare; say glass activate; expect_event glass "active" "client rebinds and is active again"
done
expect "same client connection all along" "$(grep -c disconnected $O/glass.log) == 0"
hyprctl plugin unload "$plugin"; sleep .5
expect_event glass "global removed" "manual unload withdraws the global" 3
kill $pid_glass; sleep .3 # client dies while its resources are inert
hyprctl plugin load "$plugin"; sleep 1
for rules in no some; do
[ $rules = some ] && nobody; rm -f /tmp/late.in
start late glass dark; say late prepare; say late activate; expect_event late "active 2" "a new client works after that"
kill -9 $pid_late; sleep .4; snap; expect "a killed client leaves nothing behind, with $rules rules" "${S[bindings]} == 0 && ${S[pool_leases]} == 0 && ${S[pool_bytes]} == 0 && ${S[window_rules]} == $([ $rules = some ]; echo $((!$?)))"
done
finish
