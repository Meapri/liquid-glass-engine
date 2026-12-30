//@ pragma Env QML_IMPORT_PATH = @CONFIG@
import QtQuick
import Quickshell
import LumenGlass 1.0

ShellRoot {
    PanelWindow {
        implicitWidth: 40; implicitHeight: 40
        LumenGlassWindow { Component.onCompleted: console.info("LOADED", status) }
        LumenGlassRegion {}
    }
}
