#!/bin/sh
# Builds the LumenGlass .qsb packs and installs them next to self-contained .frag sources,
# and LumenPhysics.qml into the components directory beside them, if there is one.
#   compile.sh [destination]      default: ~/.config/quickshell/shaders
set -eu
cd "$(dirname "$0")"
QSB="${QSB:-/usr/lib/qt6/bin/qsb}"
dest="${1:-${XDG_CONFIG_HOME:-$HOME/.config}/quickshell/shaders}"
work=$(mktemp -d)
trap 'rm -rf -- "$work"; rm -f -- "$dest"/lumen_*.tmp' EXIT
mkdir -p "$dest"

# Rename into place: a running shell never sees half a file
install_file() {
    cp -- "$1" "$2.tmp"
    mv -f -- "$2.tmp" "$2"
    echo "$2"
}

# bake <source> <output> [defines]. Per target (-p): the source has a separate path for ESSL 100.
bake() {
    src=$1
    out=$2
    shift 2
    "$QSB" --qt6 --glsl "100 es,120,150,330" --batchable -p "$@" -o "$work/$out.frag.qsb" "$work/$src.frag"
}

for name in lumen_refract lumen_morph lumen_overlay; do
    sed -e '/^#include "lumen_glass.glsl"$/{r lumen_glass.glsl
d}' "$name.frag" > "$work/$name.frag"
    bake "$name" "$name"
done
bake lumen_refract lumen_refract_achromatic -DLG_CHROMA=0

# Nothing is installed unless every pack compiled
for name in lumen_refract lumen_morph lumen_overlay; do
    install_file "$work/$name.frag" "$dest/$name.frag"
    install_file "$work/$name.frag.qsb" "$dest/$name.frag.qsb"
done
install_file "$work/lumen_refract_achromatic.frag.qsb" "$dest/lumen_refract_achromatic.frag.qsb"
[ ! -d "$dest/../components" ] || install_file LumenPhysics.qml "$(realpath "$dest/../components")/LumenPhysics.qml"
