#!/usr/bin/env bash
# run.sh OUTDIR SCENE.sh   real applications with the bridge, in a private headless Hyprland.
# As compositor/tests/e2e/sandbox.sh: own /run, /tmp, /home, pid, ipc and network namespaces, no way to the live session.
# ENGINE: a directory with lumen-glass.so, client and headless_gpu.so (default: the compositor's build).
# MODE=dark: dark theme. LOOK=user: with the GTK style sheets of this user, read-only.
set -euo pipefail
here=$(dirname "$(realpath "$0")"); root=$(realpath "$here/../../../.."); e2e=$root/compositor/tests/e2e
if [ -z "${ENGINE:-}" ]; then
    ENGINE=$(mktemp -d); trap 'rm -rf "$ENGINE"' EXIT
    cp "$root"/compositor/build/{lumen-glass.so,e2e/client,e2e/headless_gpu.so} "$ENGINE"
fi
out=$(realpath -m "$1"); mkdir -p "$out"
look=(); [ "${LOOK:-}" = user ] && look=(--ro-bind "$HOME/.config/gtk-4.0" "$HOME/.config/gtk-4.0")
inner='
mkdir -p ~/.local/state ~/.config/hypr/config ~/.local/lib
cat /tmp/e2e/hyprland.lua /tmp/scene/apps.lua > ~/.config/hypr/hyprland.lua; cp /tmp/lumenglass.lua ~/.config/hypr/config/; cp /tmp/engine/lumen-glass.so ~/.local/lib/
echo ${MODE:-light} > ~/.local/state/system-theme
LD_PRELOAD=/tmp/engine/headless_gpu.so Hyprland > /tmp/out/hyprland.log 2>&1 & hypr=$!
for _ in $(seq 100); do sock=$(find "$XDG_RUNTIME_DIR" -maxdepth 1 -name "wayland-*" -type s | head -1); [ -n "$sock" ] && break; sleep .1; done
[ -n "$sock" ] || { echo "NO START"; tail -30 /tmp/out/hyprland.log; exit 1; }
export WAYLAND_DISPLAY=$(basename "$sock") HYPRLAND_INSTANCE_SIGNATURE=$(ls "$XDG_RUNTIME_DIR/hypr" | head -1)
for _ in $(seq 20); do hyprctl monitors | grep -q Monitor && break; hyprctl output create headless >/dev/null; sleep .4; done
sleep 1; hyprctl dismissnotify >/dev/null
bash "/tmp/scene/$1"; code=$?
kill -0 $hypr 2>/dev/null && echo "compositor alive at the end" || { echo "COMPOSITOR DIED"; code=99; }
kill $hypr 2>/dev/null; exit $code
'
timeout "${LIMIT:-60}" bwrap --ro-bind / / --dev /dev --dev-bind /dev/dri/renderD128 /dev/dri/renderD128 --proc /proc \
  --tmpfs /run --tmpfs /tmp --tmpfs /home --dir "$HOME" "${look[@]}" --bind "$out" /tmp/out \
  --ro-bind "$e2e" /tmp/e2e --ro-bind "$here" /tmp/scene --ro-bind "$ENGINE" /tmp/engine --ro-bind "$ENGINE/client" /tmp/client --ro-bind "$here/../../build" /tmp/bridge \
  --ro-bind "$HOME/.config/hypr/config/lumenglass.lua" /tmp/lumenglass.lua \
  --unshare-pid --unshare-ipc --unshare-net --die-with-parent --new-session --clearenv \
  --setenv PATH /usr/bin --setenv HOME "$HOME" --setenv USER "$USER" --setenv LANG C.UTF-8 --setenv XDG_RUNTIME_DIR /run/user/1000 --perms 0700 --dir /run/user/1000 \
  --setenv HYPRLAND_NO_SD_VARS 1 --setenv HYPRLAND_NO_SD_NOTIFY 1 --setenv GSETTINGS_BACKEND memory --setenv GDK_DEBUG no-portals --setenv GTK_A11Y none \
  --setenv MODE "${MODE:-light}" --setenv ADW_DEBUG_COLOR_SCHEME "prefer-${MODE:-light}" --setenv APPS "${APPS:-}" ${GSK_RENDERER:+--setenv GSK_RENDERER "$GSK_RENDERER"} \
  --chdir "$HOME" dbus-run-session --config-file=/tmp/scene/session.conf -- bash -c "$inner" bash "$2"
