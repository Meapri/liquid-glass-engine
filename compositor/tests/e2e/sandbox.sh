#!/usr/bin/env bash
# sandbox.sh OUTDIR SCENE.sh   runs SCENE.sh inside a private headless Hyprland.
# No access to the live session: own /run, /tmp, /home, pid, ipc and network namespaces.
# headless_gpu.so hands the headless backend the render node. Tests the build, or the plugin in $LIB.
set -euo pipefail
here=$(dirname "$(realpath "$0")"); build=$(realpath "$here/../../build/e2e")
out=$(realpath -m "$1"); mkdir -p "$out" "$build/shaders"
inner='
mkdir -p "$XDG_RUNTIME_DIR" ~/.local/state ~/.config/hypr/config ~/.local/lib
cp /tmp/e2e/hyprland.lua ~/.config/hypr/; cp /tmp/lumenglass.lua ~/.config/hypr/config/; cp /tmp/lumen-glass.so ~/.local/lib/
sed -i "s/adaptive = false/adaptive = true/" ~/.config/hypr/config/lumenglass.lua # whatever this desktop has: the scenes test it
sed -i "s/if M.active and lg.set_window_rules then/if false then/" ~/.config/hypr/config/lumenglass.lua # nor its rules: a scene sets its own
echo light > ~/.local/state/system-theme
LD_PRELOAD="/tmp/headless_gpu.so$HW_CURSOR" Hyprland > /tmp/out/hyprland.log 2>&1 & export HPID=$!
for _ in $(seq 100); do sock=$(find "$XDG_RUNTIME_DIR" -maxdepth 1 -name "wayland-*" -type s | head -1); [ -n "$sock" ] && break; sleep 0.1; done
[ -n "$sock" ] || { echo "NO START"; tail -30 /tmp/out/hyprland.log; exit 1; }
export WAYLAND_DISPLAY=$(basename "$sock") HYPRLAND_INSTANCE_SIGNATURE=$(ls "$XDG_RUNTIME_DIR/hypr" | head -1)
for _ in $(seq 20); do hyprctl monitors | grep -q Monitor && break; hyprctl output create headless >/dev/null; sleep .4; done; sleep 1
hyprctl dismissnotify >/dev/null; sleep .5
# The shaders for windows take seconds without a cache, and no scene is about that.
rules() { hyprctl repl "return tostring(hl.plugin.lumen_glass.set_window_rules({ $1 }))"; }
for _ in $(seq 10); do rules "{ match = \"^nobody$\", regions = { { edge = \"top\", size = 84 } } }" | grep -q true && break; done; rules "" >/dev/null
unset HW_CURSOR; bash "/tmp/e2e/$1"; code=$?
kill -0 $HPID 2>/dev/null && echo "compositor alive at the end" || { echo "COMPOSITOR DIED"; code=99; }
cp "$XDG_RUNTIME_DIR"/hypr/*/hyprland.log /tmp/out/hyprland-inner.log 2>/dev/null
cp ~/.cache/hyprland/*rash* /tmp/out/ 2>/dev/null
kill $HPID 2>/dev/null; exit $code
'
cursor=; grep -q '^# hardware cursor' "$here/$2" && cursor=:/tmp/headless_cursor.so # a scene asks for it in a comment
exec timeout "${LIMIT:-120}" bwrap --ro-bind / / --dev /dev --dev-bind /dev/dri/renderD128 /dev/dri/renderD128 --proc /proc \
  --tmpfs /run --tmpfs /tmp --tmpfs /home --dir /home/naen --bind "$out" /tmp/out --bind "$build/shaders" /tmp/shaders \
  --ro-bind "$here" /tmp/e2e --ro-bind "$build/client" /tmp/client --ro-bind "${HEADLESS_GPU:-$build/headless_gpu.so}" /tmp/headless_gpu.so --ro-bind "$build/headless_cursor.so" /tmp/headless_cursor.so \
  --ro-bind "${LIB:-$here/../../build/lumen-glass.so}" /tmp/lumen-glass.so --ro-bind "$HOME/.config/hypr/config/lumenglass.lua" /tmp/lumenglass.lua \
  --unshare-pid --unshare-ipc --unshare-net --die-with-parent --new-session --clearenv \
  --setenv PATH /usr/bin --setenv HOME /home/naen --setenv USER naen --setenv LANG C.UTF-8 --setenv MESA_SHADER_CACHE_DIR /tmp/shaders \
  --setenv XDG_RUNTIME_DIR /run/user/1000 --perms 0700 --dir /run/user/1000 \
  --setenv HYPRLAND_NO_SD_VARS 1 --setenv HYPRLAND_NO_SD_NOTIFY 1 --setenv HW_CURSOR "$cursor" --setenv TRACE "${TRACE:-}" ${NO_AUDIT:---setenv LUMEN_GLASS_AUDIT 1} \
  --chdir /home/naen dbus-run-session -- bash -c "$inner" bash "$2"
