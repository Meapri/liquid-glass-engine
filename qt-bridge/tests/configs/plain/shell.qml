// The bridge test window without LumenGlass, as a baseline for idle wakeups.
import QtQuick
import Quickshell

ShellRoot {
    PanelWindow {
        color: "transparent"
        anchors { top: true; bottom: true; left: true; right: true }
        Rectangle { x: 20; y: 20; width: 200; height: 100; color: "#ff0000" }
    }
}
