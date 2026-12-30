import QtQuick
import Quickshell
import Quickshell.Io
import LumenGlass 1.0

ShellRoot {
    id: root
    property bool shown: true
    property var log: []

    PanelWindow {
        id: win
        visible: root.shown
        color: "transparent"
        anchors { top: true; bottom: true; left: true; right: true }

        LumenGlassWindow {
            id: glass
            onStatusChanged: root.log.push(status)
        }

        Item {
            id: stage
            width: 400; height: 300

            component Card: Item {
                id: card
                property alias glassRegion: region
                width: 200; height: 100
                Rectangle { anchors.fill: parent; color: "#ff0000"; visible: !region.active }
                LumenGlassRegion { id: region; radius: 24; lightMode: true }
                Rectangle { x: 150; y: 60; width: 20; height: 20; color: "#0000ff" }
            }
            Card { id: a; x: 20; y: 20 }
            Card { id: b; x: 240.5; y: 20; width: 120; glassRegion.material: LumenGlassRegion.ClearLiquid; glassRegion.hasInk: false }
            Item { id: loose; x: 20; y: 200; width: 64; height: 64 }
            Loader { id: many; active: false; sourceComponent: Repeater { model: 70; LumenGlassRegion { width: 4; height: 4 } } }
        }
    }

    PopupWindow {
        id: popup
        anchor.window: win
        implicitWidth: 100; implicitHeight: 60
        color: "transparent"
        LumenGlassWindow { id: popupGlass }
        LumenGlassRegion { anchors.fill: parent; anchors.margins: 8; radius: 12 }
    }

    NumberAnimation { id: slide; target: a; property: "x"; from: 20; to: 40; duration: 200 }
    NumberAnimation { id: fadeOut; target: b; property: "opacity"; from: 1.0; to: 0.0; duration: 180 }
    NumberAnimation { id: fadeIn; target: b; property: "opacity"; from: 0.05; to: 1.0; duration: 180 }

    IpcHandler {
        target: "t"
        function state(): string {
            return JSON.stringify({ available: glass.available, active: glass.active, status: glass.status,
                error: glass.lastError, count: glass.cardCount, a: a.glassRegion.active, b: b.glassRegion.active,
                ids: [a.glassRegion.cardId, b.glassRegion.cardId], log: root.log })
        }
        function run(js: string): string { return String(eval(js)) }
    }
}
