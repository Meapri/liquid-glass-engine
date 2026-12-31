# A menu that opens must be on screen, every time: opened eight times, without and with the bridge.
. /tmp/e2e/lib.sh
start back window aurora
echo text > /tmp/document.txt
mkfifo /tmp/keys.in; /tmp/bridge/tests/keys < /tmp/keys.in & exec {keys}>/tmp/keys.in
key() { echo $1 >&$keys; }
look() { grim -g "560,140 300x300" -t ppm - | md5sum; } # where the menu is, clear of the text cursor
for on in 0 1; do
    GIO_EXTRA_MODULES=/tmp/bridge LUMEN_GTK4_GLASS=$on LUMEN_GTK4_GLASS_DEBUG=1 gnome-text-editor --standalone /tmp/document.txt > $O/menus-$on.log 2>&1 & pid=$!
    for _ in $(seq 100); do hyprctl clients | grep -q org.gnome.TextEditor && break; sleep .1; done; sleep 2.5; hyprctl dispatch 'hl.dsp.focus({ window = "class:org.gnome.TextEditor" })' >/dev/null; sleep .4
    missing=0; stuck=0; closed=$(look)
    slowest=0
    for i in $(seq 8); do
        began=$(date +%s%3N); key 68
        for _ in $(seq 60); do [ "$(look)" != "$closed" ] && break; sleep .02; done
        took=$(( $(date +%s%3N) - began )); (( took > slowest )) && slowest=$took
        sleep .4; [ "$(look)" = "$closed" ] && { missing=$((missing+1)); shot missing-$on-$i; }
        key 1; sleep .6; [ "$(look)" = "$closed" ] || { stuck=$((stuck+1)); shot stuck-$on-$i; }
    done
    expect "bridge $on: eight menus opened and closed (missing $missing, stuck $stuck, on screen after at most $slowest ms)" "missing + stuck == 0"
    [ $on = 1 ] && echo "  asked $(grep -c ' prepare ' $O/menus-1.log), active $(grep -c ' active$' $O/menus-1.log), cleared $(grep -c ' clear ' $O/menus-1.log), refused $(grep -c 'reason' $O/menus-1.log)"
    kill $pid; wait $pid 2>/dev/null
done
finish
