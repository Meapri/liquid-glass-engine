. /tmp/e2e/lib.sh
# Everything that can go away under the glass: its client, its monitor, the lock, the plugin. Nothing of it may stay.
empty() { snap; expect "$1" "${S[bindings]} == 0 && ${S[active_surfaces]} == 0 && ${S[pool_leases]} == 0 && ${S[pool_bytes]} == 0 && ${S[gl_errors]} + ${S[fill_failures]} + ${S[coverage_failures]} + ${S[plates]} == 0"; }
open() { rm -f /tmp/$1.in; start $1 glass light; say $1 prepare; say $1 activate; expect_event $1 "active 2" "$1: active"; }
alive() { kill -0 $HPID 2>/dev/null; echo $((!$?)); }
start back window stripes; nobody

echo "a client dies between prepare and activate"
snap; ahead=${S[looked_ahead]}; export GLASS_LATE=hold; start early glass light; unset GLASS_LATE # it asks before it is mapped
expect_event early "prepared 1" "it was promised room"; snap; expect "its backdrop was looked at" "${S[looked_ahead]} == ahead + 1 && ${S[pool_bytes]} > 0"
kill -9 $pid_early; sleep .3; empty "and leaves nothing"

echo "a monitor comes and goes"
hyprctl output create headless SECOND >/dev/null; sleep .5
for round in 1 2; do
    hyprctl dispatch 'hl.dsp.focus({ monitor = "SECOND" })' >/dev/null; sleep .2
    open second$round; snap; expect "round $round: glass on it" "${S[pool_leases]} == 3"
    hyprctl output remove SECOND >/dev/null; sleep .5; snap
    expect "round $round: its glass is gone with it" "${S[pool_leases]} == 0 && $(alive)"
    eval "kill -9 \$pid_second$round" 2>/dev/null; sleep .3; empty "round $round: and nothing stays"
    hyprctl output create headless SECOND >/dev/null; sleep .5
done
hyprctl output remove SECOND >/dev/null; sleep .4

echo "a lock that never comes, and one that dies"
hyprctl eval 'hl.config({ misc = { allow_session_lock_restore = true } })' >/dev/null
open shell
for when in 0 .01 .03 .3; do # from before it has asked until it covers the screen
    sleep 5 | /tmp/client lock gray >/dev/null 2>&1 & until pgrep -f "client lock" >/dev/null; do :; done
    sleep $when; pkill -9 -f "client lock"; sleep .3
done; snap; expect "compositor survived" "$(alive)"
rm -f /tmp/lock.in; start lock lock gray; expect_event lock locked "the next one locks"
echo open >&$fd_lock; sleep .9; delta say shell text .4; expect "the glass is there after it" "D[finish] > 0 && D[plates] == 0 && ${S[pool_leases]} == 3"

echo "the plugin goes while the windows come back"
rm -f /tmp/lock.in; start lock lock gray; expect_event lock locked "locked"; echo open >&$fd_lock; sleep .12
hyprctl plugin unload "$plugin" >/dev/null; sleep .5; expect "compositor survived" "$(alive)"
expect "its code left the compositor" "$(grep -c 'lib/lumen-glass\.so' /proc/$HPID/maps) == 0"
hyprctl plugin load "$plugin" >/dev/null; sleep 1; kill -9 $pid_shell; sleep .3; empty "loaded again, with nothing"
finish
