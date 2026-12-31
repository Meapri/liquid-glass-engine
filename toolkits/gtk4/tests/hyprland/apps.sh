# Each application twice, without and with the bridge, and the picture of its window next to the log.
. /tmp/e2e/lib.sh
start back window aurora
mkfifo /tmp/keys.in; /tmp/bridge/tests/keys < /tmp/keys.in & exec {keys}>/tmp/keys.in
key() { local k; for k in "$@"; do echo $k >&$keys; sleep .15; done; } # evdev: F10 68, Tab 15, Space 57, Escape 1
sleep .5
seq 1 60 | sed 's/^/The document stays solid. Line /' > /tmp/document.txt
geometry() { hyprctl clients -j | python3 -c 'import json,sys
for c in json.load(sys.stdin):
    if c["class"] == sys.argv[1]: print("%d,%d %dx%d" % (*c["at"], *c["size"]))' "$1"; }
run() { # NAME CLASS SWITCH COMMAND...
    local name=$1 class=$2 on=$3; shift 3
    GIO_EXTRA_MODULES=/tmp/bridge LUMEN_GTK4_GLASS=$on LUMEN_GTK4_GLASS_DEBUG=1 "$@" > $O/$name-$on.log 2>&1 & local pid=$!
    for _ in $(seq 60); do [ -n "$(geometry $class)" ] && break; sleep .1; done; sleep 1.6
    local g; g=$(geometry $class); echo "$g" > $O/$name-$on.geometry
    hyprctl dispatch 'hl.dsp.cursor.move({ x = 1200, y = 780 })' >/dev/null; sleep .4
    grim -g "$g" $O/$name-$on.png
    engine() { snap; echo "  $name ($on), $1: surfaces=${S[active_surfaces]} cards=${S[active_cards]} rejected=${S[rejected]} plates=${S[plates]}"; }
    engine window
    if [ $on = 1 ] && grep -q ' activate ' $O/$name-1.log; then
        say back "pattern red" .8; grim -g "$g" $O/$name-other.png; say back "pattern aurora" .5
        python3 /tmp/scene/compare.py $O/$name-{0,1,other}.png $O/$name-1.log 1.5; expect "$name: glass in the chrome, a solid body" "$((!$?))"
    fi
    hyprctl dispatch "hl.dsp.focus({ window = \"class:$class\" })" >/dev/null; sleep .3
    [ $name = pavucontrol ] && key 15 15 15 15 15 15 57 || key 68 # the same in both runs, so that their logs can be compared
    sleep 1; shot $name-$on-menu; engine "with its menu"
    key 1; sleep .6; engine "menu closed"
    delta sleep 2; expect "$name ($on): idle, not one frame" "D[frames] == 0 && D[gl_errors] == 0"
    kill -0 $pid 2>/dev/null; expect "$name ($on) is alive" "$((!$?))"
    kill $pid; wait $pid 2>/dev/null; sleep .4
    expect "$name ($on): no critical message" "$(grep -cE 'CRITICAL|ERROR|Segmentation' $O/$name-$on.log) == 0"
    [ "$on" = 1 ] || return 0
    said() { grep -oE '(WARNING|CRITICAL|Error|error).*' $1 | grep -v gdk_frame_timings | # GTK's own, as often without the bridge
         sed 's/[0-9.:]\{4,\}[a-z]*//g' | sort -u; }
    local more; more=$(comm -13 <(said $O/$name-0.log) <(said $O/$name-1.log)); [ -z "$more" ]; expect "$name: no message it does not have without the bridge $more" "$((!$?))"
}
for app in ${APPS:-editor calculator pavucontrol sidebar}; do for on in 0 1; do case $app in
    editor) run editor org.gnome.TextEditor $on gnome-text-editor --standalone /tmp/document.txt;;
    calculator) run calculator org.gnome.Calculator $on gnome-calculator;;
    pavucontrol) [ $on = 0 ] && { pipewire & sleep .3; wireplumber & pipewire-pulse & sleep 1; } > $O/pipewire.log 2>&1
        run pavucontrol org.pulseaudio.pavucontrol $on pavucontrol;;
    sidebar) run sidebar dev.lumen.Sidebar $on /tmp/bridge/tests/sidebar_demo;;
esac; done; done
finish
