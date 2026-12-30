#!/bin/bash
# build.sh <output>: compiles harness.cpp against the installed Qt 6
set -euo pipefail
cd "$(dirname "$0")"
inc=/usr/include/qt6
version=$(/usr/lib/qt6/bin/qtpaths --qt-version)
flags=(-I"$inc" -I"$inc/QtGui/$version" -I"$inc/QtGui/$version/QtGui")
for m in Core Gui Qml Quick Network QmlIntegration; do flags+=(-I"$inc/Qt$m"); done
g++ -std=c++20 -O2 -Wall -fPIC "${flags[@]}" harness.cpp -o "$1" -lQt6Quick -lQt6Qml -lQt6Gui -lQt6Core
