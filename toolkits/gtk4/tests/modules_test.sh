#!/usr/bin/env bash
# modules_test.sh BUILDDIR   GLib programs without GTK: the module leaves as it came, and says nothing.
export GIO_EXTRA_MODULES=$1 LC_ALL=C; bad=0
loaded() { LD_DEBUG=files "$@" 2>&1 >/dev/null | sed -n 's/.*calling init: //p' | sort -u; }
check() { if [ "$1" = 0 ]; then echo "  ok    $2"; else echo "  FAIL  $2"; bad=1; fi; }
for command in "gio version" "gio info /tmp" "gio list /" "gsettings list-schemas" "gsettings get org.gnome.desktop.interface color-scheme" "gdbus help"; do
    with=$($command 2>&1 >/dev/null); without=$(GIO_EXTRA_MODULES= $command 2>&1 >/dev/null)
    [ "$with" = "$without" ]; check $? "$command: stderr is the same with and without the module"
    extra=$(diff <(loaded $command) <(GIO_EXTRA_MODULES= loaded $command) | grep '^[<>]' | grep -v 'liblumen-gtk4-glass.so')
    [ -z "$extra" ]; check $? "$command: loads no other library than without it $extra"
done
LD_DEBUG=files gio info /tmp 2>&1 >/dev/null | grep -q 'calling fini:.*liblumen-gtk4-glass'; check $? "GLib unloads the module again"
[ "$(readelf -d "$1/liblumen-gtk4-glass.so" | grep -c NEEDED)" = 1 ]; check $? "it needs libc alone"
exit $bad
