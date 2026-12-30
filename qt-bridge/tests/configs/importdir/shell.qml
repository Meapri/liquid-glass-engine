import QtQuick
import Quickshell
import "LumenGlass"

ShellRoot {
    PanelWindow {
        implicitWidth: 40; implicitHeight: 40
        LumenGlassWindow { Component.onCompleted: console.info("LOADED", status) }
        LumenGlassRegion {}
    }
}
