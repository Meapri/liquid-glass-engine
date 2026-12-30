#!/bin/bash
# Rebuilds the shaders in a scratch directory and checks them on the real GPU, offscreen at 1.5x.
#   test/run.sh [png directory]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
bin=/usr/lib/qt6/bin
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
out=$(realpath -m "${1:-$here/out}")
mkdir -p "$out"

"$here/../compile.sh" "$work" >/dev/null
# The reference itself, and a negative control: the same shader with a hard dispersion threshold
cp "$here/../../shaders/optics_reference.glsl" "$work/ref.frag"
ref() { "$bin/qsb" --glsl 330 "${@:2}" -o "$work/$1.frag.qsb" "$work/ref.frag"; }
ref ref1 -DLG_PASS=1
ref ref1a -DLG_PASS=1 -DLG_CHROMA=0
ref ref2 -DLG_PASS=2
ref ref3 -DLG_PASS=3 -DLG_COUNT=2
sed 's/float fade = smoothstep(0.25, 0.64, sep2);/float fade = 1.0;/' "$work/lumen_refract.frag" > "$work/hard.frag"
! cmp -s "$work/hard.frag" "$work/lumen_refract.frag"
"$bin/qsb" --glsl 330 -o "$work/control_hard_split.frag.qsb" "$work/hard.frag"

python3 "$here/abi.py" "$work"
"$here/build.sh" "$work/harness"
export QT_QUICK_BACKEND=rhi QT_FORCE_STDERR_LOGGING=1
# Only the Wayland plugin offers an ES context here. Nothing is ever shown.
[ -z "${WAYLAND_DISPLAY:-}" ] || QT_QPA_PLATFORM=wayland "$work/harness" "$here" "$work" "$out" --es
QT_QPA_PLATFORM=offscreen "$work/harness" "$here" "$work" "$out"
