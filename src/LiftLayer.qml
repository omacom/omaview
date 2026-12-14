import QtQuick
import QtQuick.Shapes
import QtQuick.Effects

// What's lifted out of the picture, drawn in the picture's own frame so it
// zooms, pans and turns with it. While the picture
// is still being read, a soft patch of light breathes where it was pressed.
// Once the subject is known, a band of light runs out from the press across
// the subject, and only the subject, lighting its edge as it passes, and
// runs off past its far side in under half a second; as it does, the
// subject rises off the picture, a little larger over a soft shadow, for as
// long as the press holds it. Let go, it sinks back as the rest of the
// picture dims, and a soft light travels round the subject's edge until
// it's put back.
//
// This moves things other than opacity, which the rest of the app's motion
// doesn't: the subject coming off the picture is what a lift is. Nothing
// here runs unless something is being lifted, swept, or resting lifted in
// an active window.
Item {
    id: liftLayer
    objectName: "liftLayer"
    required property Item view
    // The press that lifted it is still down.
    readonly property bool heldByPress: view.liftHeld
    // Swept, its cutout showing: lifted, and still.
    readonly property bool settled: lift.lifted && cutout.status === Image.Ready && !light.sweeping

    // Held by the press that lifted it, it's only raised: the picture stays
    // as it is. Let go, it rests: the picture dims behind it, and it's
    // outlined. L comes to rest straight from the sweep.
    readonly property bool resting: settled && !heldByPress
    // Letting go by itself (letGo()): everything fades together, then what's
    // lifted is put back.
    property bool releasing: false
    readonly property bool backed: resting && !releasing
    // The surroundings at two thirds of their brightness and not blurred.
    readonly property real dimLevel: 0.33
    // Dim, edge and the controls ease together, at an even pace, when the
    // press lets go and when it's put back.
    readonly property int easeMs: view.liftEaseMs

    // Puts what's lifted back with one fade of the dim, edge and pill,
    // rather than at once as Esc does.
    function letGo() {
        if (!resting || releasing)
            return
        releasing = true
        letGoFade.restart()
    }
    Timer {
        id: letGoFade
        interval: liftLayer.easeMs
        onTriggered: lift.drop()
    }
    Connections {
        target: lift
        function onStateChanged() {
            if (!lift.lifted) {
                liftLayer.releasing = false
                letGoFade.stop()
                // Put back raised, it's put back as it was.
                raising.stop()
                lowering.stop()
                cutout.rise = 1
            }
        }
    }

    // Offscreen work (layers, and the passes of a blur) is done at no more
    // than `limit` device pixels across, however far the picture is zoomed:
    // what's drawn into it is soft, or as wide as the subject is large.
    function layerSize(limit) {
        const ratio = Screen.devicePixelRatio
        const largest = Math.max(width, height) * ratio
        const k = largest > limit ? limit / largest : 1
        return Qt.size(Math.max(1, Math.round(width * ratio * k)), Math.max(1, Math.round(height * ratio * k)))
    }
    // The share of this layer's size the resting light is drawn at.
    readonly property real workScale: Math.min(1, 2048 / Math.max(1, Math.max(width, height) * Screen.devicePixelRatio))

    Rectangle {
        objectName: "liftDim"
        anchors.fill: parent
        color: "black"
        opacity: liftLayer.backed ? liftLayer.dimLevel : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: liftLayer.easeMs } }
    }

    // Raised: held by the press that lifted it from the moment the light
    // starts. It grows about its middle by the same amount whatever its
    // size, a fiftieth of the picture's larger side added to its own, over a
    // quarter of a second, easing out, and a soft shadow the shape of the
    // raised subject comes with it. Let go, it drops most of the way at once
    // and eases the rest.
    readonly property bool raised: lift.lifted && heldByPress && (light.sweeping || settled)
    readonly property real raiseTo: {
        const r = lift.cutoutRect
        const share = Math.max(r.width * width, r.height * height) / Math.max(1, width, height)
        return Math.min(1.12, 1 + 0.022 / Math.max(0.05, share))
    }
    onRaisedChanged: {
        if (raised) {
            lowering.stop()
            raising.restart()
        } else {
            raising.stop()
            lowering.restart()
        }
    }
    NumberAnimation {
        id: raising
        target: cutout
        property: "rise"
        to: liftLayer.raiseTo
        duration: 250
        easing.type: Easing.OutSine
    }
    SequentialAnimation {
        id: lowering
        NumberAnimation { target: cutout; property: "rise"; to: 1 + 0.2 * (cutout.rise - 1); duration: 16 }
        NumberAnimation { target: cutout; property: "rise"; to: 1; duration: 230; easing.type: Easing.OutQuad }
    }

    // The raised subject's shadow: its silhouette in black, blurred by some
    // 4% of the picture's width and at 0.31, straight under it; with the
    // rise.
    MultiEffect {
        objectName: "liftShadow"
        x: cutout.x
        y: cutout.y
        width: cutout.width
        height: cutout.height
        visible: opacity > 0.001 && cutout.visible
        opacity: 0.31 * Math.max(0, Math.min(1, (cutout.rise - 1) / Math.max(0.001, liftLayer.raiseTo - 1)))
        source: cutout
        autoPaddingEnabled: true
        colorization: 1
        colorizationColor: "black"
        blurEnabled: true
        blurMax: 64
        blur: 1
        blurMultiplier: Math.max(0, 0.043 * liftLayer.width * liftLayer.shadowSpread / 64 - 1)
        transform: Scale {
            origin.x: cutout.width / 2
            origin.y: cutout.height / 2
            xScale: cutout.rise
            yScale: cutout.rise
        }
    }
    // MultiEffect's blur at blurMax and blur 1 against a Gaussian's sigma.
    readonly property real shadowSpread: 2.4

    Image {
        id: cutout
        objectName: "liftCutout"
        x: lift.cutoutRect.x * liftLayer.width
        y: lift.cutoutRect.y * liftLayer.height
        width: lift.cutoutRect.width * liftLayer.width
        height: lift.cutoutRect.height * liftLayer.height
        source: lift.cutoutSource
        // Off the GUI thread, so the sweep never waits on a large cutout.
        asynchronous: true
        smooth: true
        mipmap: true
        visible: lift.lifted
        // How far it's raised (liftLayer.raised).
        property real rise: 1
        transform: Scale {
            origin.x: cutout.width / 2
            origin.y: cutout.height / 2
            xScale: cutout.rise
            yScale: cutout.rise
        }
    }

    // The edge while the light waits at the subject's far side for the
    // cutout: light on the picture rather than a drawn stroke, a faint core
    // on the cutout's edge melting some 12 px into the subject, a hint of it
    // just outside, and a faint shade beyond that so it reads on a light
    // subject too. Each is a band of strokes on the loop moved in or out by
    // half its width, so it lies wholly on its side, in device-independent
    // pixels at any zoom.
    Shape {
        id: outline
        objectName: "liftOutline"
        anchors.fill: parent
        preferredRendererType: Shape.CurveRenderer
        opacity: light.waiting ? 1 : 0
        visible: opacity > 0
        // With the dim, over the same time and curve.
        Behavior on opacity { NumberAnimation { duration: liftLayer.easeMs } }
        // The loop in this layer's pixels, clockwise on screen; worked out
        // only while it shows, as a zoom moves every point.
        readonly property var edge: {
            const size = lift.outlineSize
            const points = lift.outline
            if (!visible || size.width <= 0 || points.length < 3)
                return []
            const sx = width / size.width, sy = height / size.height
            return points.map(p => Qt.point(p.x * sx, p.y * sy))
        }
        // Each point moved along the loop's normal: in for positive
        // distances (clockwise on screen, in is to the right of the way it
        // runs), out for negative; closed.
        function moved(distance) {
            const n = edge.length
            const result = []
            for (let i = 0; i <= n; ++i) {
                const a = edge[(i - 1 + n) % n], p = edge[i % n], b = edge[(i + 1) % n]
                let nx = -(b.y - a.y), ny = b.x - a.x
                const length = Math.hypot(nx, ny) || 1
                result.push(Qt.point(p.x + nx / length * distance, p.y + ny / length * distance))
            }
            return result
        }
        component Band: ShapePath {
            property real inward: 1
            property real alpha: 0.1
            property bool light: true
            fillColor: "transparent"
            strokeColor: light ? Qt.rgba(1, 1, 1, alpha) : Qt.rgba(0, 0, 0, alpha)
            joinStyle: ShapePath.RoundJoin
            PathPolyline { path: outline.edge.length ? outline.moved(inward * strokeWidth / 2) : [] }
        }
        Band { strokeWidth: 12; inward: -1; light: false; alpha: 0.04 }
        Band { strokeWidth: 5; inward: -1; light: false; alpha: 0.06 }
        Band { strokeWidth: 1.5; inward: -1; alpha: 0.12 }
        Band { strokeWidth: 12; alpha: 0.05 }
        Band { strokeWidth: 6; alpha: 0.09 }
        Band { strokeWidth: 3; alpha: 0.12 }
        Band { strokeWidth: 1; alpha: 0.22 }
    }

    // At rest, a soft light travelling clockwise round the edge. It runs along
    // the edge, not round an angle: a stretch a quarter of the loop long,
    // brightest in its middle and fading to nothing at both ends, moving at an
    // even pace along the loop, a lap in 4.4 s whatever the subject's size, so
    // it runs down one side of a leg and up the other. Only that stretch gives
    // light: a thin line on the edge, softened, and a faint halo spread from
    // it, so neither side of a thin part lights unless the stretch is on it,
    // and the two sides of a tail don't add into a blob. It starts below the
    // subject, fading in over 0.7 s once the subject rests, and fades with the
    // dim when it's put back. It's added to the picture rather than laid over
    // it. A frame strokes a few dashes of the loop and blurs them in a small
    // layer. It runs only while the window is active and shown.
    Item {
        id: orbit
        objectName: "liftOrbit"
        anchors.fill: parent
        readonly property bool shown: liftLayer.resting && !liftLayer.releasing
        opacity: shown ? 1 : 0
        visible: opacity > 0
        Behavior on opacity {
            NumberAnimation { duration: orbit.shown ? 700 : liftLayer.easeMs; easing.type: orbit.shown ? Easing.InOutSine : Easing.Linear }
        }
        // The edge in the picture's own pixels, as the lift gives it: the
        // light is drawn in them and scaled, so a zoom moves no point.
        readonly property var loop: lift.outline.length >= 3 ? lift.outline.concat([lift.outline[0]]) : []
        // That loop's length, where along it the light starts, and the
        // subject's size, in the picture's pixels. It starts below the
        // subject's middle and a little behind (115° clockwise from
        // straight ahead), wherever it was pressed: the point of the loop
        // nearest that direction from the middle of its points.
        readonly property var measure: {
            const edge = loop
            let mx = 0, my = 0
            for (let i = 0; i + 1 < edge.length; ++i) {
                mx += edge[i].x / (edge.length - 1)
                my += edge[i].y / (edge.length - 1)
            }
            const startAngle = 115 * Math.PI / 180
            let length = 0, top = 0, nearest = Infinity, topY = Infinity, bottomY = -Infinity, left = Infinity, right = -Infinity
            for (let i = 0; i + 1 < edge.length; ++i) {
                const angle = Math.atan2(edge[i].y - my, edge[i].x - mx) - startAngle
                const off = Math.abs(Math.atan2(Math.sin(angle), Math.cos(angle)))
                if (off < nearest) {
                    nearest = off
                    top = length
                }
                topY = Math.min(topY, edge[i].y)
                bottomY = Math.max(bottomY, edge[i].y)
                left = Math.min(left, edge[i].x)
                right = Math.max(right, edge[i].x)
                length += Math.hypot(edge[i + 1].x - edge[i].x, edge[i + 1].y - edge[i].y)
            }
            return { length: length, top: top, size: Math.max(0, right - left, bottomY - topY) }
        }
        // How far round the light has gone, as a share of a lap.
        property real lap: 0
        onShownChanged: if (shown) lap = 0
        NumberAnimation on lap {
            running: orbit.visible && orbit.Window.active && orbit.Window.visibility !== Window.Minimized
            from: 0
            to: 1
            duration: 4400
            loops: Animation.Infinite
        }
        // A width as a share of the subject's size (the larger side of its
        // box), in the picture's pixels, so it stays put as the picture
        // zooms: the line is 3.5 of these across at half height, its halo
        // fading by 8.
        readonly property real unit: measure.size / 120
        // This layer's pixels to a picture pixel.
        readonly property real pixel: width / Math.max(1, lift.outlineSize.width)

        // Made only while it shows, and its layers with it: an effect whose
        // source's layer is switched on after it is made draws nothing. Drawn
        // at workScale and scaled up, so no layer or blur pass grows past
        // 2048 px as the picture zooms.
        Loader {
            width: orbit.width * liftLayer.workScale
            height: orbit.height * liftLayer.workScale
            transform: Scale { xScale: 1 / liftLayer.workScale; yScale: 1 / liftLayer.workScale }
            active: orbit.visible
            sourceComponent: Item {
                id: work
                // The picture's pixels to this item's, and the unit in them.
                readonly property real scaled: orbit.pixel * liftLayer.workScale
                readonly property real unit: orbit.unit * scaled
                // The lit stretch: nested dashes of the loop centred on the
                // light, each shorter than the last and adding a little, so
                // it is brightest in the middle and fades to nothing at
                // both ends, an eighth of the loop either side (half height
                // at a twelfth). Each dash is one stroke, so where the loop
                // doubles back on a thin part it doesn't add to itself.
                Item {
                    id: stretch
                    anchors.fill: parent
                    visible: false
                    layer.enabled: true
                    // Fine enough for a line some 3 units across.
                    layer.textureSize: {
                        const k = Math.min(1, Math.max(0.25, 4 / Math.max(0.1, work.unit)))
                        return Qt.size(Math.max(1, Math.round(width * k)), Math.max(1, Math.round(height * k)))
                    }
                    Shape {
                        width: lift.outlineSize.width
                        height: lift.outlineSize.height
                        transform: Scale { xScale: work.scaled; yScale: work.scaled }
                        component Dash: ShapePath {
                            property int index
                            readonly property real lit: 0.26 * orbit.measure.length * (8 - index) / 8
                            fillColor: "transparent"
                            strokeColor: Qt.rgba(1, 1, 1, 0.1)
                            strokeWidth: 1.2 * orbit.unit
                            capStyle: ShapePath.FlatCap
                            joinStyle: ShapePath.RoundJoin
                            strokeStyle: ShapePath.DashLine
                            dashPattern: [lit / strokeWidth, Math.max(0.01, (orbit.measure.length - lit) / strokeWidth)]
                            // The dash's middle at the light's place along the loop.
                            dashOffset: {
                                const length = Math.max(1, orbit.measure.length)
                                const at = (orbit.measure.top + orbit.lap * length) % length
                                return ((lit / 2 - at) % length + length) % length / strokeWidth
                            }
                            PathPolyline { path: orbit.loop }
                        }
                        Dash { index: 0 }
                        Dash { index: 1 }
                        Dash { index: 2 }
                        Dash { index: 3 }
                        Dash { index: 4 }
                        Dash { index: 5 }
                        Dash { index: 6 }
                        Dash { index: 7 }
                    }
                }
                // Light added to the picture rather than laid over it:
                // brightness and contrast push the colour past the alpha
                // (2.5 times it), which the premultiplied blend adds, and the
                // opacity brings the whole back down. The line, softened to
                // some 3.5 units across at half height, with no edge to it.
                MultiEffect {
                    anchors.fill: parent
                    source: stretch
                    autoPaddingEnabled: false
                    brightness: 1
                    contrast: 1
                    blurEnabled: true
                    blurMax: Math.max(1, Math.min(64, Math.round(8.3 * work.unit)))
                    blurMultiplier: Math.max(0, 8.3 * work.unit / 64 - 1)
                    blur: 1
                    opacity: liftLayer.orbitCore
                }
                // And its halo, spread from it some 4 units and fading by 8.
                MultiEffect {
                    anchors.fill: parent
                    source: stretch
                    autoPaddingEnabled: false
                    brightness: 1
                    contrast: 1
                    blurEnabled: true
                    blurMax: Math.max(1, Math.min(64, Math.round(14 * work.unit)))
                    blurMultiplier: Math.max(0, 14 * work.unit / 64 - 1)
                    blur: 1
                    opacity: liftLayer.orbitHalo
                }
            }
        }
    }
    // The resting light's line and halo.
    readonly property real orbitCore: 0.55
    readonly property real orbitHalo: 0.6

    // While the picture is read, a small loop of light wavers where it was
    // pressed. Once the subject is known, a band of light runs out from the
    // press in a widening circle, only ever on the subject: a thin line of
    // light with a faint wash trailing it, gone behind. Where the subject's
    // edge meets it, the edge lights as it passes. It runs off past the
    // subject's farthest point and is gone.
    Item {
        id: light
        objectName: "liftLight"
        anchors.fill: parent
        // Only until the edge is known: the cutout can still be in the making
        // when the band is over, and the loop mustn't come back then.
        property bool traced: false
        readonly property bool reading: lift.analysing && !traced
        // At the subject's farthest point, waiting there for the cutout: the
        // band stops and the resting edge shows until the subject can be
        // raised, so there's never a moment with nothing.
        property bool waiting: false
        readonly property bool sweeping: run.running
        visible: reading || sweeping
        // How far the band has gone: at the farthest point by `popAt`, its
        // glow past it by 1.
        property real progress: 0
        readonly property point press: Qt.point(lift.pressPoint.x * width, lift.pressPoint.y * height)
        // How far the front must go to have passed the whole subject, in
        // this layer's pixels along its lumpiest direction's scale.
        property real reach: 0
        readonly property real popAt: 1 / 1.17
        readonly property real front: progress * reach * 1.17
        // The edge, in this layer's pixels, closed.
        property var edgePath: []
        // The front isn't a circle: a lumpy loop of one shape that only
        // grows, so nothing shimmers. Its radius at an angle, as a share of
        // the front's: low waves, mostly 2 to 4 lumps a turn, turned by an
        // angle taken from the press, so a press lifts the same
        // way twice and two presses don't look alike.
        property real turn: 0
        function lump(a) {
            return 1 + 0.05 * Math.cos(a + 0.6) + 0.16 * Math.cos(2 * a + 2.1) + 0.1 * Math.cos(3 * a + 4)
                   + 0.08 * Math.cos(4 * a + 1.3) + 0.06 * Math.cos(5 * a + 5.2) + 0.04 * Math.cos(6 * a + 3.3)
        }
        function lumpAt(angle) { return lump(angle - turn) }
        // The loop unturned, at `scale` of the band's unit round the unit.
        function lumpLoop(scale) {
            const points = []
            for (let i = 0; i <= 96; ++i) {
                const angle = 2 * Math.PI * i / 96
                const r = band.unit * scale * lump(angle)
                points.push(Qt.point(band.unit + r * Math.cos(angle), band.unit + r * Math.sin(angle)))
            }
            return points
        }
        // How bright the band is at a distance behind its front, in this
        // layer's pixels: a thin line at the front; then a broad band a
        // twelfth of the way across the subject at 0.2 of white; then a wash
        // at 0.075 out to two fifths of the way across, or 0.7 of the front's
        // radius while it's small, fading over its last two fifths.
        function bandAt(behind) {
            const u = behind / Math.max(1, reach)
            // The line: up over 0.4% of the way across, flat to 1.2%, down
            // by 2%.
            const w = Math.max(1, reach)
            let line = 0
            if (behind < 0.004 * w)
                line = 0.55 * Math.max(0, behind) / (0.004 * w)
            else if (behind < 0.012 * w)
                line = 0.55
            else if (behind < 0.02 * w)
                line = 0.55 * (0.02 * w - behind) / (0.008 * w)
            let a = 0
            if (u < 0)
                a = 0
            else if (u < 0.04)
                a = 0.2 * u / 0.04
            else if (u < 0.12)
                a = 0.2
            else if (u < 0.2)
                a = 0.2 - 0.125 * (u - 0.12) / 0.08
            else
                a = 0.075
            const wash = Math.max(0.01, Math.min(0.42, 0.7 * front / Math.max(1, reach)))
            return Math.max(line, a * Math.max(0, Math.min(1, (wash - u) / (0.4 * wash))))
        }
        function begin() {
            const size = lift.outlineSize
            const points = lift.outline
            if (size.width <= 0 || points.length < 3)
                return
            const sx = width / size.width, sy = height / size.height
            turn = 2 * Math.PI * (Math.abs(Math.sin(lift.pressPoint.x * 12.9898 + lift.pressPoint.y * 78.233) * 43758.5453) % 1)
            const edge = []
            let far = 0
            for (let i = 0; i < points.length; ++i) {
                const p = Qt.point(points[i].x * sx, points[i].y * sy)
                edge.push(p)
                far = Math.max(far, Math.hypot(p.x - press.x, p.y - press.y)
                                    / lumpAt(Math.atan2(p.y - press.y, p.x - press.x)))
            }
            edgePath = edge.concat([edge[0]])
            reach = far
            traced = true
            waiting = false
            popped = false
            run.stop()
            progress = 0
            run.start()
        }
        function stop() {
            run.stop()
            waiting = false
        }
        // At the farthest point: on once the cutout is there to show.
        function goOnWhenReady() {
            if (!waiting || !lift.lifted || cutout.status !== Image.Ready)
                return
            waiting = false
            run.resume()
        }
        property bool popped: false
        function popWhenReady() {
            if (popped || progress < popAt || !lift.lifted || cutout.status !== Image.Ready)
                return
            popped = true
        }
        onProgressChanged: {
            if (run.running && !run.paused && progress >= popAt && !popped
                    && (!lift.lifted || cutout.status !== Image.Ready)) {
                run.pause()
                waiting = true
            }
            popWhenReady()
        }
        Connections {
            target: lift
            function onTraced() { light.begin() }
            function onStateChanged() {
                // A new press: its edge isn't traced yet.
                if (lift.analysing)
                    light.traced = false
                if (!lift.lifted && !lift.analysing)
                    light.stop()
                light.goOnWhenReady()
                light.popWhenReady()
            }
        }
        Connections {
            target: cutout
            function onStatusChanged() {
                light.goOnWhenReady()
                light.popWhenReady()
            }
        }

        // Under half a second, at an even pace, fading as it goes. Its pace
        // is the subject's size: a large subject is crossed as soon as a small
        // one.
        NumberAnimation {
            id: run
            target: light
            property: "progress"
            from: 0
            to: 1
            duration: 450
            easing.type: Easing.Linear
            onStopped: light.popWhenReady()
        }

        // While the picture is still being read, from the moment the long
        // press lifts: a soft patch of light under the press, where the band
        // will be born, breathing slowly. Not a ring or a spinner: the light
        // the band is made of, gathered before it runs. As the band starts it
        // fades out under it, so the light only ever moves outward.
        // Breathing moves only its opacity and scale, never its shape: the
        // picture is being read on every core there is, and redrawing the
        // gradient each frame cost the reading a third of its time.
        Item {
            id: working
            objectName: "liftWorking"
            readonly property real reach: 72
            x: light.press.x - reach
            y: light.press.y - reach
            width: 2 * reach
            height: 2 * reach
            opacity: light.reading ? 1 : 0
            visible: opacity > 0
            Behavior on opacity { NumberAnimation { duration: light.reading ? 250 : 200; easing.type: Easing.OutQuad } }
            property real breath: 1
            // A slow breath, stepped ten times a second rather than every
            // frame: each frame drawn while the picture is read takes
            // omalift's threads off the cores, and at 60 a second the reading
            // took a third longer. Steps this small don't show.
            property int step: 0
            Timer {
                interval: 100
                repeat: true
                running: light.reading
                onTriggered: {
                    working.step = (working.step + 1) % 16
                    working.breath = 0.775 + 0.225 * Math.cos(2 * Math.PI * working.step / 16)
                }
                onRunningChanged: {
                    working.step = 0
                    working.breath = 1
                }
            }
            Shape {
                anchors.fill: parent
                preferredRendererType: Shape.CurveRenderer
                scale: 0.9 + 0.1 * working.breath
                opacity: 0.55 + 0.45 * working.breath
                ShapePath {
                    strokeColor: "transparent"
                    fillGradient: RadialGradient {
                        centerX: working.reach; centerY: working.reach; centerRadius: working.reach
                        focalX: working.reach; focalY: working.reach
                        GradientStop { position: 0; color: Qt.rgba(1, 1, 1, 0.34) }
                        GradientStop { position: 0.35; color: Qt.rgba(1, 1, 1, 0.2) }
                        GradientStop { position: 0.7; color: Qt.rgba(1, 1, 1, 0.06) }
                        GradientStop { position: 1; color: Qt.rgba(1, 1, 1, 0) }
                    }
                    PathAngleArc {
                        centerX: working.reach; centerY: working.reach
                        radiusX: working.reach; radiusY: working.reach
                        startAngle: 0; sweepAngle: 360
                    }
                }
            }
        }

        // Layers are made only while the band runs, and no larger than a
        // screen needs (layerSize): the band's line and the edge's stay
        // sharp enough at 2048 px across.
        // The band, unclipped: the lumpy loop as far out as the front, clear
        // inside but for the glow trailing it, its rim the front. Rings of the
        // loop, drawn once at a fixed size and scaled and turned, so a frame
        // of the run only moves them and sets each ring's brightness for how
        // far behind the front it now is: finest at the front.
        Item {
            id: band
            anchors.fill: parent
            visible: false
            // Always a layer, so the effects below always have a texture; a
            // pixel of one while nothing runs. Fine enough while it runs for
            // the line to stay about a point across.
            layer.enabled: true
            layer.textureSize: light.sweeping ? liftLayer.layerSize(2048) : Qt.size(1, 1)
            readonly property real unit: 1000
            // Where the rings part, as shares of the front's radius behind it.
            readonly property var parts: {
                const parts = []
                for (let k = 0; k < 8; ++k)
                    parts.push(0.0025 * k)
                for (let k = 0; k < 8; ++k)
                    parts.push(0.02 + 0.01 * k)
                for (let k = 0; k <= 35; ++k)
                    parts.push(0.1 + 0.02 * k)
                return parts
            }
            Item {
                x: light.press.x - band.unit
                y: light.press.y - band.unit
                width: 2 * band.unit
                height: 2 * band.unit
                transform: [
                    Rotation {
                        origin.x: band.unit
                        origin.y: band.unit
                        angle: light.turn * 180 / Math.PI
                    },
                    Scale {
                        origin.x: band.unit
                        origin.y: band.unit
                        xScale: Math.max(0.0001, light.front / band.unit)
                        yScale: Math.max(0.0001, light.front / band.unit)
                    }
                ]
                Repeater {
                    model: band.parts.length - 1
                    Shape {
                        id: ringShape
                        required property int index
                        readonly property real near: band.parts[index]
                        readonly property real far: band.parts[index + 1]
                        anchors.fill: parent
                        ShapePath {
                            strokeColor: "transparent"
                            fillColor: Qt.rgba(1, 1, 1, light.sweeping ? light.bandAt((ringShape.near + ringShape.far) / 2 * light.front) : 0)
                            fillRule: ShapePath.OddEvenFill
                            PathMultiline { paths: [light.lumpLoop(1 - ringShape.near), light.lumpLoop(1 - ringShape.far)] }
                        }
                    }
                }
            }
        }
        // The subject as omalift's mask has it, ready with the edge, ahead of
        // the cutout.
        Image {
            id: veil
            anchors.fill: parent
            visible: false
            source: light.sweeping ? lift.veilSource : ""
            smooth: true
        }
        // Light on the picture, not over it, through the run: full a quarter
        // of the way out, down to half as it nears the far side, and gone just
        // past it.
        readonly property real strength: {
            const p = progress
            if (p < 0.25)
                return p / 0.25
            if (p < 0.5)
                return 1
            if (p < 0.8)
                return 1 - 0.5 * (p - 0.5) / 0.3
            if (p < 0.95)
                return 0.5
            return 0.5 * Math.max(0, 1 - p) / 0.05
        }
        // Their sources are layers of their own (an effect given an item
        // without one makes one at the item's full size, however far the
        // picture is zoomed), and always there: an effect whose source goes
        // away warns.
        MultiEffect {
            objectName: "liftBand"
            anchors.fill: parent
            visible: light.sweeping
            source: band
            opacity: light.strength
            maskEnabled: true
            maskSource: veil
            // The mask's soft edge cut at its middle.
            maskThresholdMin: 0.5
            maskSpreadAtMin: 0.4
        }
        // The edge, lit where the band is on it.
        Shape {
            id: rim
            anchors.fill: parent
            visible: false
            layer.enabled: true
            layer.textureSize: light.sweeping ? liftLayer.layerSize(2048) : Qt.size(1, 1)
            preferredRendererType: Shape.CurveRenderer
            asynchronous: true
            component Edge: ShapePath {
                fillColor: "transparent"
                capStyle: ShapePath.RoundCap
                joinStyle: ShapePath.RoundJoin
                PathPolyline { path: light.edgePath }
            }
            // A soft line rather than a hard one, about 2.3 px across at
            // half its height and nearly white at its middle.
            Edge { strokeColor: Qt.rgba(1, 1, 1, 0.05); strokeWidth: 8 }
            Edge { strokeColor: Qt.rgba(1, 1, 1, 0.16); strokeWidth: 3.5 }
            Edge { strokeColor: Qt.rgba(1, 1, 1, 0.55); strokeWidth: 1.5 }
        }
        MultiEffect {
            objectName: "liftRim"
            anchors.fill: parent
            visible: light.sweeping
            source: rim
            opacity: light.strength
            maskEnabled: true
            maskSource: band
            // Full at the band's front, barely in its glow (smoothstep from
            // 0.15 to 0.6 of the band's alpha).
            maskThresholdMin: 0.414
            maskSpreadAtMin: 0.45
        }
    }
}
