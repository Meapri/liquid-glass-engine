pragma ComponentBehavior: Bound
import QtQuick
import "../../qml"

// One glass card, or two capsules, over a synthetic backdrop. Every property is set by harness.cpp.
Item {
    id: scene
    width: 240
    height: 132

    property real dpr: 1.5
    property url shader
    property string mode: "light"
    property int tier: EngineSpec.BalancedOptical
    property string backdropKind: "white"
    property color flatColor: "white"
    property bool layerOnly: false   // glass alone, on transparent
    property bool precise: false     // float backdrop
    property bool label: false
    property bool neutral: false     // extension off: must equal the reference shader
    property bool zinc: false        // inks of the shell's Theme.qml instead of the generated palette
    property bool zeroTap: false
    property real radius: 24         // dp
    property real pointer: 0
    property vector2d pointerDir: Qt.vector2d(0.8, -0.6)
    property real scrim: 0
    property real alpha: 1
    // Overrides, < 0 keeps the material's value
    property real height0: -1
    property real blue: -1
    property bool guard: true
    property vector2d nudge: Qt.vector2d(0, 0) // px
    property real slide: 0                              // px, along x
    // Capsules, dp
    property bool capsules: false
    property real gap: 4
    property real support: 18
    property real capW: 72
    property real capH: 44

    readonly property EngineSpec engine: EngineSpec {
        id: spec
    }
    onModeChanged: {
        const s = Object.assign({}, spec.snapshot)
        s.mode = mode
        spec.snapshot = s
    }

    readonly property color ink: !zinc ? spec.colors.ink : spec.isLight ? "#09090b" : "#fafafa"
    readonly property color secondary: !zinc ? spec.colors.secondary : spec.isLight ? "#3f3f46" : "#d4d4d8"
    readonly property var material: spec.materials[tier]
    readonly property vector4d legibility: {
        if (!guard)
            return Qt.vector4d(0, 1, 0.03, scrim)
        const lum = c => { const v = spec.linearRgb(c); return 0.2126 * v.x + 0.7152 * v.y + 0.0722 * v.z }
        const a = lum(ink) + 0.05, b = lum(secondary) + 0.05
        const s = spec.shoulder
        return spec.isLight ? Qt.vector4d(1, 1 - (Math.max(7 * a, 4.5 * b) - 0.044) - s, s, scrim)
                            : Qt.vector4d(0, Math.min(a / 7, b / 4.5) - 0.056 - s, s, scrim)
    }

    Item {
        id: backdrop
        anchors.fill: parent
        Rectangle {
            anchors.fill: parent
            color: scene.backdropKind === "white" ? "#ffffff" : scene.backdropKind === "black" ? "#09090b"
                 : scene.backdropKind === "stripes" ? "#ffffff" : scene.flatColor
        }
        Loader {
            anchors.fill: parent
            sourceComponent: ({ stripes: stripes, bars: bars, noise: noise, page: page })[scene.backdropKind] ?? null
        }
    }
    Component {
        id: bars // black and white, one dp wide gaps, for optics measurements
        Item {
            Rectangle { anchors.fill: parent; color: "white" }
            Repeater { model: 24; Rectangle { required property int index; x: index * 10; width: 5; height: 132; color: "black" } }
        }
    }
    Component {
        id: stripes
        Item {
            Repeater {
                model: ["#ff00cc", "#00ff80", "#ffd400", "#0066ff", "#ff3b30", "#ffffff", "#09090b", "#00c8ff",
                        "#ff00cc", "#00ff80", "#ffd400", "#0066ff"]
                Rectangle { required property int index; required property string modelData
                    x: index * 20; width: 20; height: 132; color: modelData }
            }
            Repeater {
                model: 7
                Text { required property int index; y: index * 19; x: 3; color: index % 2 ? "#ffffff" : "#09090b"
                    font { family: "Pretendard"; pixelSize: 14; weight: 700 }
                    text: "한글 Liquid Glass 0123 빛과 글자 굴절 Clear" }
            }
        }
    }
    Component {
        id: page
        Item {
            Rectangle { anchors.fill: parent; color: "#ffffff" }
            Rectangle { x: 120; width: 120; height: 132; color: "#09090b" }
            Repeater {
                model: 9
                Text { required property int index; y: index * 15; x: 4; color: "#3f3f46"; width: 114; clip: true
                    font { family: "Pretendard"; pixelSize: 11 }
                    text: "유리 아래 글자 The quick" }
            }
            Repeater {
                model: 9
                Text { required property int index; y: index * 15; x: 124; color: ["#4ade80", "#fafafa", "#60a5fa"][index % 3]
                    font { family: "monospace"; pixelSize: 11 }
                    text: "$ hyprctl clients" }
            }
        }
    }
    Component {
        id: noise // saturated 4 px blocks, every hue and both extremes
        Item {
            Repeater {
                model: 90 * 50
                Rectangle {
                    required property int index
                    readonly property int h: (index * 7919 + (index % 90) * 104729) % 1000
                    x: (index % 90) * 8 / 3; y: Math.floor(index / 90) * 8 / 3; width: 8 / 3; height: 8 / 3
                    color: h < 120 ? "#ffffff" : h < 240 ? "#000000"
                         : Qt.hsva((h % 97) / 97, 0.5 + (h % 11) / 20, 0.3 + (h % 13) / 18, 1)
                }
            }
        }
    }

    ShaderEffectSource {
        id: capture
        visible: false
        sourceItem: backdrop
        hideSource: scene.layerOnly
        smooth: true
        mipmap: true
        format: scene.precise ? ShaderEffectSource.RGBA32F : ShaderEffectSource.RGBA8
        textureSize: Qt.size(scene.width * scene.dpr, scene.height * scene.dpr)
    }

    ShaderEffect {
        id: glass
        anchors.fill: parent
        opacity: scene.alpha
        blending: true
        fragmentShader: scene.shader

        readonly property real w: width * scene.dpr
        readonly property real h: height * scene.dpr
        readonly property vector2d mid: Qt.vector2d(w / 2, h / 2).plus(scene.nudge).plus(Qt.vector2d(scene.slide, 0))
        readonly property real capX: (scene.capW + scene.gap) / 2 * scene.dpr

        property real radiusPx: scene.radius * scene.dpr
        property real bevelPx: scene.material.bevel * scene.dpr
        property real mergePx: scene.support * scene.dpr
        property vector4d frame: Qt.vector4d(w, h, Math.floor(Math.log2(Math.max(w, h))), 1)
        property vector4d shape0: scene.capsules
            ? Qt.vector4d(mid.x - capX, mid.y, scene.capW / 2 * scene.dpr, scene.capH / 2 * scene.dpr)
            : Qt.vector4d(mid.x, mid.y, w / 2 - 16 * scene.dpr, h / 2 - 16 * scene.dpr)
        property vector4d shape1: Qt.vector4d(mid.x + capX, mid.y, scene.capW / 2 * scene.dpr, scene.capH / 2 * scene.dpr)
        property vector4d shape2: shape0
        property vector4d shape3: shape0
        property vector4d sourceMap: Qt.vector4d(0, 0, 1, 1)
        property vector4d optical: Qt.vector4d(scene.height0 < 0 ? scene.material.optical.x : scene.height0,
            scene.blue < 0 ? scene.material.optical.y : scene.blue, scene.neutral ? 1.24 : scene.material.optical.z,
            scene.material.optical.w)
        property vector4d legibility: scene.legibility
        readonly property vector3d depth: spec.sigma.times(scene.material.path)
        readonly property real hair: spec.isLight ? 0.16 : 0.20
        property vector4d overlay: scene.zeroTap
            ? Qt.vector4d(scene.backdropKind === "black" ? 0.003 : 0.9, 0.02, spec.isLight ? 1 : 0, hair)
            : Qt.vector4d(depth.x, depth.y, depth.z, hair)
        function pack(v: vector3d, w: real): vector4d { return Qt.vector4d(v.x, v.y, v.z, w) }
        property vector4d matFilm: scene.neutral ? Qt.vector4d(0, 0, 0, 0) : pack(spec.containerRgb, scene.material.film)
        property vector4d matKey: scene.neutral ? Qt.vector4d(1, 1, 1, 8) : pack(spec.keyTint, scene.material.cap)
        property vector4d matBounce: scene.neutral ? Qt.vector4d(1, 1, 1, 0) : pack(spec.bounceTint, scene.material.blur)
        property vector4d pointerLight: Qt.vector4d(scene.pointerDir.x, scene.pointerDir.y, scene.pointer, 0)
        property var backdrop: capture
    }

    Column {
        visible: scene.label
        anchors.centerIn: parent
        spacing: 2
        Text { text: "본문 Primary 14"; color: scene.ink; font { family: "Pretendard"; pixelSize: 14; weight: 600 } }
        Text { text: "보조 Secondary 12"; color: scene.secondary; font { family: "Pretendard"; pixelSize: 12 } }
    }
}
