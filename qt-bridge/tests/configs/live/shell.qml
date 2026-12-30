// Safe to run in a live session: one transparent 1x1 background panel, no input.
// QML_IMPORT_PATH=~/.config/quickshell quickshell -p tests/configs/live
import QtQuick
import Quickshell
import Quickshell.Wayland
import LumenGlass 1.0

ShellRoot {
    PanelWindow {
        implicitWidth: 1; implicitHeight: 1
        color: "transparent"
        anchors { bottom: true; right: true }
        exclusionMode: ExclusionMode.Ignore
        WlrLayershell.layer: WlrLayer.Background
        WlrLayershell.namespace: "lumen-glass-test"
        mask: Region {}
        LumenGlassWindow {
            id: glass
            function report(when: string): void {
                console.info("LIVE", when, "available=" + available, "active=" + active, "status=" + status, "error='" + lastError + "'")
            }
        }
        LumenGlassRegion { id: card }
    }
    Timer { interval: 1500; running: true; onTriggered: { glass.report("1.5s"); glass.syncNow(); glass.clear() } }
}
