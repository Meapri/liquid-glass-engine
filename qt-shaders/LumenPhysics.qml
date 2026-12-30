pragma ComponentBehavior: Unbound // Bound inline components cannot be created from another file
import QtQuick

// Springs and droplet deformation for the Liquid Glass controls. Lengths in dp, time in seconds.
// The root holds the constants and pure functions; share one per panel. Each control owns a
// LumenDropletController, which runs one FrameAnimation while something moves and none at rest:
//
//     LumenPhysics { id: lumen }
//     LumenPhysics.LumenDropletController {
//         id: drop
//         physics: lumen
//         kind: "toggle"                          // also "slider" and "segment"
//         target: control.checked ? control.width - 17 : 17
//         active: control.visible
//     }
//     MouseArea {
//         property real grab: 0
//         onPressed: mouse => { grab = mouse.x - drop.position; drop.press(drop.position) }
//         onPositionChanged: mouse => drop.dragTo(mouse.x - grab)
//         onReleased: { commit(); drop.release() }   // update what `target` is bound to first
//         onCanceled: drop.release()
//     }
//     Item { width: drop.size.width; height: drop.size.height; x: drop.position - width / 2 }
QtObject {
    id: root

    property bool reduceMotion: false

    // ---- Constants: k and c with m = 1, all underdamped ----
    readonly property var springs: ({
        swell: [2304, 72], release: [1936, 72], toggle: [1681, 62],
        slider: [2116, 80], segment: [1296, 56], width: [1024, 52]
    })
    // Extra width, extra height, stretch gain, reference speed
    readonly property var drops: ({
        toggle: [12, 6, 0.16, 520], slider: [14, 8, 0.16, 900], segment: [8, 8, 0.13, 780]
    })
    readonly property real swellTime: 0.072   // shortest swell, for a click or a key
    readonly property real velocityTau: 0.030 // pointer velocity average
    readonly property real frameGap: 0.080    // longer frames snap instead of integrating
    readonly property real settleLimit: 0.320 // hard stop after the last input

    // Exact solution of x" + c x' + k (x - target) = 0 after dt. Returns (position, velocity).
    // Independent of the frame rate, and reversing the target keeps the momentum.
    function advance(pos: real, vel: real, target: real, k: real, c: real, dt: real): point {
        if (reduceMotion || dt >= frameGap)
            return Qt.point(target, 0)
        const a = c / 2, w = Math.sqrt(k - a * a)
        const t = Math.max(0, dt), e = Math.exp(-a * t)
        const cos = Math.cos(w * t), sin = Math.sin(w * t) / w
        const x = pos - target
        return Qt.point(target + e * (x * cos + (vel + a * x) * sin),
                        e * (vel * cos - (a * vel + k * x) * sin))
    }

    // Exponential average of the pointer speed. `average` is the value at the previous sample.
    function sampleVelocity(average: real, distance: real, dt: real): real {
        const t = Math.max(0.001, dt)
        return average + (1 - Math.exp(-t / velocityTau)) * (distance / t - average)
    }

    function stretchAmount(lift: real, velocity: real, drop: var): real {
        return drop[2] * Math.min(1, Math.abs(velocity) / drop[3]) * Math.min(1, Math.max(0, lift))
    }

    // Swells with lift, then stretches along the travel. width * height does not depend on velocity.
    function droplet(rest: size, lift: real, velocity: real, drop: var): size {
        if (reduceMotion)
            return rest
        const p = Math.min(1.04, Math.max(0, lift))
        const stretch = 1 + stretchAmount(lift, velocity, drop)
        return Qt.size((rest.width + p * drop[0]) * stretch, (rest.height + p * drop[1]) / stretch)
    }

    // Smooth-min support in dp for two neighbours `gap` apart, 0 when they stay separate.
    // They touch at a third of it. `armed` is whether they are merged now: it sets the hysteresis.
    // Multiply by the device pixel ratio once for the shader's mergePx.
    function mergeSupport(radiusA: real, radiusB: real, gap: real, armed: bool): real {
        const k = Math.min(18, 1.2 * Math.min(radiusA, radiusB))
        if (reduceMotion || k <= 0)
            return 0
        return (armed ? gap < 7 * k / 18 : gap <= 5 * k / 18) ? k : 0
    }

    // Below what anyone can see: the caller snaps to the target and stops its clock.
    function shouldSleep(travelError: real, travelSpeed: real, liftError: real, liftSpeed: real,
                         stretch: real): bool {
        return Math.abs(travelError) < 0.05 && Math.abs(travelSpeed) < 2
            && Math.abs(liftError) < 0.004 && Math.abs(liftSpeed) < 0.1 && Math.abs(stretch) < 0.001
    }

    component LumenDropletController: QtObject {
        id: drop

        required property LumenPhysics physics
        property string kind: "toggle"            // spring and droplet preset
        property real target: 0                   // resting centre; a change springs there
        property size restSize: Qt.size(26, 22)   // a change of width springs too
        property real mergeTarget: 0              // from mergeSupport(); ramps `merge`
        property bool active: true                // bind to visibility: false snaps and stops

        readonly property real position: state.position
        readonly property real velocity: state.velocity
        readonly property real lift: state.lift   // 0 resting, 1 lifted glass
        readonly property real merge: state.merge
        readonly property bool held: state.held
        readonly property bool running: clock.running
        // `physics` is still null while the object is being created
        readonly property size size: physics ? physics.droplet(Qt.size(state.width, restSize.height),
                                                               state.lift, state.velocity, physics.drops[kind])
                                             : restSize
        signal settled()

        // Lifts the droplet. `at` is the centre it should report from now on, normally `position`.
        function press(at: real) {
            state.held = true
            state.swell = physics.swellTime
            state.position = at
            state.velocity = state.average = 0
            state.sampledAt = Date.now()
            wake()
        }

        // Follows the pointer one to one. Pass the event's time in ms when there is one.
        function dragTo(at: real, time = Date.now()) {
            if (!state.held)
                return
            state.average = physics.sampleVelocity(state.average, at - state.position,
                                                   (time - state.sampledAt) / 1000)
            state.velocity = state.average
            state.position = at
            state.sampledAt = time
            state.fresh = true
            wake()
        }

        // Also for cancel. Springs to `target` with the momentum of the drag.
        function release() {
            if (!state.held)
                return
            state.held = false
            wake()
        }

        // Click or key without a hold
        function tap() {
            state.swell = physics.swellTime
            wake()
        }

        // Everything to its final value, now. Call it after a layout change.
        function snap() {
            const moving = clock.running
            clock.running = false
            if (!state.held)
                state.position = target
            state.velocity = state.average = state.widthVelocity = state.liftVelocity = state.swell = 0
            state.width = restSize.width
            state.lift = state.held && !physics.reduceMotion ? 1 : 0
            state.merge = state.mergeFrom = mergeTarget
            if (moving)
                settled()
        }

        function wake() {
            if (!state.ready)
                return
            state.idle = 0
            if (!active || physics.reduceMotion)
                snap()
            else
                clock.running = true
        }

        function step(dt: real) {
            state.idle += dt
            if (dt >= physics.frameGap || state.idle >= physics.settleLimit) {
                snap()
                return
            }

            let next
            if (state.held) {
                // The average decays from the last sample on, so a held pointer comes to rest
                if (!state.fresh)
                    state.average *= Math.exp(-dt / physics.velocityTau)
                state.fresh = false
                state.velocity = state.average
            } else {
                const travel = physics.springs[kind]
                next = physics.advance(state.position, state.velocity, target, travel[0], travel[1], dt)
                state.position = next.x
                state.velocity = next.y
            }

            const width = physics.springs.width
            next = physics.advance(state.width, state.widthVelocity, restSize.width, width[0], width[1], dt)
            state.width = next.x
            state.widthVelocity = next.y

            // A short click finishes its swell first. Split the frame where that ends.
            const up = state.held ? dt : Math.min(dt, state.swell)
            state.swell = Math.max(0, state.swell - dt)
            next = Qt.point(state.lift, state.liftVelocity)
            if (up > 0)
                next = physics.advance(next.x, next.y, 1, physics.springs.swell[0], physics.springs.swell[1], up)
            if (dt > up)
                next = physics.advance(next.x, next.y, 0, physics.springs.release[0], physics.springs.release[1], dt - up)
            state.lift = next.x
            state.liftVelocity = next.y

            state.mergeAge += dt
            const ramp = Math.min(1, state.mergeAge / (mergeTarget > state.mergeFrom ? 0.090 : 0.110))
            state.merge = mergeTarget + (state.mergeFrom - mergeTarget) * Math.pow(1 - ramp, 3)

            if (state.swell === 0 && state.merge === mergeTarget && physics.shouldSleep(
                    Math.max(state.held ? 0 : Math.abs(state.position - target), Math.abs(state.width - restSize.width)),
                    Math.max(Math.abs(state.velocity), Math.abs(state.widthVelocity)),
                    state.lift - (state.held ? 1 : 0), state.liftVelocity,
                    physics.stretchAmount(state.lift, state.velocity, physics.drops[kind])))
                snap()
        }

        onTargetChanged: if (!state.held) wake()
        onRestSizeChanged: wake()
        onMergeTargetChanged: {
            state.mergeFrom = state.merge
            state.mergeAge = 0
            wake()
        }
        onActiveChanged: if (!active) snap()
        Component.onCompleted: {
            snap()
            state.ready = true
        }

        readonly property QtObject internalState: QtObject {
            id: state
            property bool ready: false
            property real position: 0
            property real velocity: 0      // dp/s, spring or pointer
            property real width: 0
            property real widthVelocity: 0
            property real lift: 0
            property real liftVelocity: 0
            property bool held: false
            property real swell: 0         // time left before a short press may drop
            property real average: 0       // pointer velocity
            property real sampledAt: 0
            property bool fresh: false     // a sample arrived since the last frame
            property real merge: 0
            property real mergeFrom: 0
            property real mergeAge: 0
            property real idle: 0          // since the last input or new target
        }
        readonly property FrameAnimation frames: FrameAnimation {
            id: clock
            onTriggered: drop.step(frameTime)
        }
    }
}
