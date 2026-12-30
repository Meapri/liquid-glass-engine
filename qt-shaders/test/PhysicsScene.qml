import QtQuick
import ".."

Item {
    id: scene
    width: 240
    height: 60
    property int settles: 0
    property alias physics: lumen
    property alias toggle: a
    property alias slider: b
    property alias segment: c
    LumenPhysics { id: lumen }
    LumenPhysics.LumenDropletController {
        id: a
        physics: lumen
        kind: "toggle"
        target: 17
        restSize: Qt.size(26, 22)
        onSettled: scene.settles++
    }
    LumenPhysics.LumenDropletController { id: b; physics: lumen; kind: "slider"; target: 20; restSize: Qt.size(28, 18) }
    LumenPhysics.LumenDropletController { id: c; physics: lumen; kind: "segment"; target: 40; restSize: Qt.size(70, 30) }
    Rectangle {
        x: a.position - width / 2
        anchors.verticalCenter: parent.verticalCenter
        width: a.size.width
        height: a.size.height
        radius: height / 2
        color: "#57448a"
    }
}
