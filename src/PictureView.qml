import QtQuick
import QtQuick.Window

// A picture: shrunk to fit the window but never enlarged, until a key, the
// wheel or a pinch zooms it about the point under the pointer, and dragged
// when it is larger than the window. Turning it is the view's alone; the file
// is never changed.
Item {
    id: view
    objectName: "pictureView"
    clip: true

    property url source
    property bool animated: false
    property bool vector: false
    property bool transparent: false
    // An SVG's own size, which decoding it at the size shown can't give.
    property size vectorSize
    property int turn: 0
    property bool paused: false
    signal failed()

    // 0 fits; otherwise the scale, 1 being the picture's own pixels.
    property real zoom: 0
    property real panX: 0
    property real panY: 0

    // The decoded picture's own size, upright by its EXIF orientation. While
    // the next one decodes, the last one stays, at its own size.
    readonly property Item image: loader.item
    readonly property real naturalWidth: vector ? vectorSize.width : (image ? image.implicitWidth : 0)
    readonly property real naturalHeight: vector ? vectorSize.height : (image ? image.implicitHeight : 0)
    readonly property bool ready: image !== null && image.status === Image.Ready && naturalWidth > 0 && naturalHeight > 0
    // What's on screen is the picture open: while the next one decodes, the
    // last stays, and a lift would read the next one at a point of the last.
    readonly property bool current: ready && source.toString() === backend.pictureSource.toString()
    readonly property bool turned: turn % 180 !== 0
    readonly property real turnedWidth: turned ? naturalHeight : naturalWidth
    readonly property real turnedHeight: turned ? naturalWidth : naturalHeight
    readonly property real fitRatio: turnedWidth > 0 && turnedHeight > 0
                                     ? Math.min(1, width / turnedWidth, height / turnedHeight) : 1
    readonly property real ratio: zoom > 0 ? zoom : fitRatio
    readonly property bool fitted: zoom === 0
    readonly property real overflowX: Math.max(0, (turnedWidth * ratio - width) / 2)
    readonly property real overflowY: Math.max(0, (turnedHeight * ratio - height) / 2)
    readonly property bool pannable: overflowX > 0.5 || overflowY > 0.5
    readonly property real maximumRatio: 32

    function reset() {
        zoom = 0
        panX = 0
        panY = 0
    }
    function clampPan() {
        panX = Math.max(-overflowX, Math.min(overflowX, panX))
        panY = Math.max(-overflowY, Math.min(overflowY, panY))
    }
    onOverflowXChanged: clampPan()
    onOverflowYChanged: clampPan()

    // Zooms to a scale keeping the point (x, y) of the view, the middle when
    // none is given, over the same point of the picture. Out as far as fitting
    // it, which it then does as the window changes.
    function zoomTo(target, x, y) {
        if (!ready)
            return
        if (x === undefined) {
            x = width / 2
            y = height / 2
        }
        target = Math.min(maximumRatio, Math.max(fitRatio, target))
        const atX = (x - width / 2 - panX) / ratio, atY = (y - height / 2 - panY) / ratio
        zoom = Math.abs(target - fitRatio) < 0.001 ? 0 : target
        panX = x - width / 2 - atX * ratio
        panY = y - height / 2 - atY * ratio
        clampPan()
    }
    function zoomBy(factor, x, y) { zoomTo(ratio * factor, x, y) }
    function actualSize() { zoomTo(1) }
    // A point of the view as fractions of the upright picture, back through
    // the frame's own zoom, pan and turn, so it can't disagree with what is
    // drawn there. Outside 0 to 1 is off the picture.
    function pictureAt(x, y) {
        const p = frame.mapFromItem(view, x, y)
        return Qt.point(p.x / frame.width, p.y / frame.height)
    }
    // Lifts the subject at a point of the view.
    function liftAt(x, y) {
        if (current)
            lift.liftAt(pictureAt(x, y))
    }
    // The button: what the picture is framed round, wherever it is in it.
    function liftFramed() {
        if (!current)
            return
        liftAnchor = Qt.point(-1, -1)
        lift.liftFramed()
    }
    // L: what's under the pointer, or, with the pointer off the picture (the
    // margin beside it, or outside the window), as the button does.
    function liftUnderPointer() {
        if (mouseHover.hovered) {
            const p = mouseHover.point.position, at = pictureAt(p.x, p.y)
            if (at.x >= 0 && at.x <= 1 && at.y >= 0 && at.y <= 1) {
                liftAnchor = p
                liftAt(p.x, p.y)
                return
            }
        }
        liftFramed()
    }
    // Where the hand was as the lift came, in this view's coordinates, for
    // the Save and Edit pill to appear beside: the press, or the pointer for
    // L. None (-1, -1) for the button, or L with the pointer elsewhere: then
    // it's the subject's middle.
    property point liftAnchor: Qt.point(-1, -1)
    // Lifted and at rest: the pill shows.
    readonly property bool liftSettled: liftLayer.item !== null && liftLayer.item.resting && !liftLayer.item.releasing
    readonly property bool liftReleasing: liftLayer.item !== null && liftLayer.item.releasing

    // At rest, what's lifted lets go by itself once the mouse has been on
    // it or the pill (liftSaveArea, in this view's coordinates, and its own
    // hover) and then away from both for letGoDelay: long enough to travel
    // from one to the other, short enough to feel automatic. Not before the
    // mouse has come near once, so the button or L with the mouse elsewhere
    // waits, as a touch does, for a click elsewhere. Both count a margin
    // round them, so their edges don't flicker. Never with the save dialog
    // open.
    property rect liftSaveArea
    property bool liftSaveHovered: false
    property int letGoDelay: 1200
    readonly property real letGoMargin: 12
    readonly property bool pointerNear: {
        // pictureAt goes through the frame, which the binding can't see:
        // read here, a zoom, pan or turn under a still pointer counts too.
        void (frame.x + frame.y + frame.width + frame.height + frame.rotation)
        if (liftSaveHovered)
            return true
        if (!mouseHover.hovered || !lift.lifted)
            return false
        const p = mouseHover.point.position
        const m = letGoMargin
        const s = liftSaveArea
        if (p.x >= s.x - m && p.x <= s.x + s.width + m && p.y >= s.y - m && p.y <= s.y + s.height + m)
            return true
        for (const [dx, dy] of [[0, 0], [m, 0], [-m, 0], [0, m], [0, -m], [m, m], [-m, -m], [m, -m], [-m, m]])
            if (lift.holds(pictureAt(p.x + dx, p.y + dy)))
                return true
        return false
    }
    property bool pointerCame: false
    onPointerNearChanged: if (pointerNear && liftSettled) pointerCame = true
    onLiftSettledChanged: pointerCame = liftSettled && pointerNear
    Timer {
        id: letGo
        objectName: "liftLetGo"
        interval: view.letGoDelay
        running: view.liftSettled && view.pointerCame && !view.pointerNear && !lift.saving
        onTriggered: view.putBack()
    }

    // Where what's lifted shows in this view, through the frame's zoom, pan
    // and quarter turns: the box round its turned corners.
    readonly property rect liftedBounds: {
        const r = lift.cutoutRect
        const cx = frame.width / 2, cy = frame.height / 2
        const angle = view.turn * Math.PI / 180, cos = Math.round(Math.cos(angle)), sin = Math.round(Math.sin(angle))
        let left = Infinity, top = Infinity, right = -Infinity, bottom = -Infinity
        for (const [fx, fy] of [[r.x, r.y], [r.x + r.width, r.y], [r.x, r.y + r.height], [r.x + r.width, r.y + r.height]]) {
            const dx = fx * frame.width - cx, dy = fy * frame.height - cy
            const x = frame.x + cx + dx * cos - dy * sin, y = frame.y + cy + dx * sin + dy * cos
            left = Math.min(left, x)
            right = Math.max(right, x)
            top = Math.min(top, y)
            bottom = Math.max(bottom, y)
        }
        return Qt.rect(left, top, right - left, bottom - top)
    }
    // The controls step aside while something is being lifted or is lifted,
    // so the picture shows clean: from the moment it's asked for, never on a
    // click, which is over before then.
    readonly property bool liftClears: lift.active && !(liftLayer.item && liftLayer.item.releasing)
    readonly property int liftEaseMs: 230
    // The press that lifted is still down: what's lifted rises under it.
    readonly property bool liftHeld: pressing.pressed && pressing.lifting

    function panBy(dx, dy) {
        panX += dx
        panY += dy
        clampPan()
    }

    Item {
        id: frame
        objectName: "pictureFrame"
        width: view.naturalWidth * view.ratio
        height: view.naturalHeight * view.ratio
        x: (view.width - width) / 2 + view.panX
        y: (view.height - height) / 2 + view.panY
        rotation: view.turn

        // What's see-through shows as a dark checkerboard, so a black logo
        // on a transparent background doesn't vanish into the letterbox.
        Image {
            anchors.fill: parent
            visible: view.transparent && view.ready
            source: "qrc:/checker.svg"
            fillMode: Image.Tile
            smooth: false
        }
        Loader {
            id: loader
            anchors.fill: parent
            sourceComponent: view.animated ? moving : still
        }
        // What's lifted, in the picture's own frame, so it zooms, pans and
        // turns with it. Made the first time something is lifted: a window
        // that never lifts never loads it.
        Loader {
            id: liftLayer
            objectName: "liftLoader"
            anchors.fill: parent
        }
        Connections {
            target: lift
            function onStateChanged() {
                if (lift.active && liftLayer.status === Loader.Null)
                    liftLayer.setSource("LiftLayer.qml", { view: view })
            }
        }
    }

    Component {
        id: still
        Image {
            source: view.source
            // Decoded off the GUI thread, and the last picture kept on screen
            // until the next is ready, so stepping through a folder never
            // flashes black.
            asynchronous: true
            retainWhileLoading: true
            autoTransform: true
            smooth: true
            // Smooth when a large photo is shrunk to fit.
            mipmap: !view.vector
            // A drawing is drawn again at the size it shows, so it stays sharp
            // as it is zoomed, up to a size any GPU takes. The size is in
            // logical pixels; Qt multiplies it by the screen's ratio itself.
            sourceSize: {
                if (!view.vector || view.naturalWidth <= 0 || view.naturalHeight <= 0)
                    return undefined
                const limit = Math.min(view.ratio,
                                       8192 / Screen.devicePixelRatio / Math.max(1, view.naturalWidth, view.naturalHeight))
                return Qt.size(Math.ceil(view.naturalWidth * limit), Math.ceil(view.naturalHeight * limit))
            }
            onStatusChanged: if (status === Image.Error) view.failed()
        }
    }
    Component {
        id: moving
        AnimatedImage {
            source: view.source
            autoTransform: true
            smooth: true
            // Paused where it is, not stopped and started over.
            paused: view.paused
            onStatusChanged: if (status === Image.Error) view.failed()
        }
    }

    // Only a mouse, touchpad or stylus says where the pointer is.
    HoverHandler {
        id: mouseHover
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad | PointerDevice.Stylus
    }
    // A long press lifts the subject there, and a click anywhere but on
    // what's lifted puts it back. A drag past the threshold is a pan, never
    // a press. A press held still for a moment starts reading the picture,
    // so the rest of the long press is spent on it; a click or a pan stops
    // that again. A picture only looked at is never read.
    TapHandler {
        id: pressing
        acceptedModifiers: Qt.NoModifier
        acceptedButtons: Qt.LeftButton
        // Without omalift, or on a moving picture, a press is only what it
        // was before there was lifting.
        enabled: lift.liftable && view.current && !view.animated
        // Half a second, as the iPhone's long press, rather than the style's
        // 800 ms: a pan moves past the drag threshold well before, and a
        // double click is over sooner.
        longPressThreshold: 0.5
        property bool lifting: false
        onPressedChanged: {
            if (pressed) {
                lifting = false
                if (!lift.holds(view.pictureAt(point.position.x, point.position.y)))
                    holding.restart()
            } else {
                holding.stop()
                if (!lifting)
                    lift.unprepare()
            }
        }
        onLongPressed: {
            if (lift.lifted && lift.holds(view.pictureAt(point.position.x, point.position.y)))
                return
            lifting = true
            view.liftAnchor = point.position
            view.liftAt(point.position.x, point.position.y)
        }
        onTapped: eventPoint => {
            // Still being lifted, nothing is there yet to click on.
            if (lift.analysing || (lift.lifted && !lift.holds(view.pictureAt(eventPoint.position.x, eventPoint.position.y))))
                view.putBack()
        }
    }
    // Puts back what's lifted, fading as letting go does once it rests.
    function putBack() {
        if (liftLayer.item && liftLayer.item.resting)
            liftLayer.item.letGo()
        else
            lift.drop()
    }
    Timer {
        id: holding
        objectName: "liftHolding"
        interval: 150
        // Where it's held: a picture already read lifts it now, so the lift
        // is ready the moment the press is long enough.
        onTriggered: lift.prepare(view.pictureAt(pressing.point.pressPosition.x, pressing.point.pressPosition.y))
    }

    WheelHandler {
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        onWheel: event => {
            const steps = event.angleDelta.y / 120
            if (steps !== 0)
                view.zoomBy(Math.pow(1.25, steps), point.position.x, point.position.y)
        }
    }
    PinchHandler {
        target: null
        property real startRatio: 1
        onActiveChanged: if (active) startRatio = view.ratio
        onActiveScaleChanged: if (active) view.zoomTo(startRatio * activeScale, centroid.position.x, centroid.position.y)
    }
    DragHandler {
        target: null
        // The press that lifted moving on doesn't pan.
        enabled: view.pannable && !(pressing.pressed && pressing.lifting)
        cursorShape: Qt.ClosedHandCursor
        property real startX: 0
        property real startY: 0
        onActiveChanged: {
            if (active) {
                startX = view.panX
                startY = view.panY
            }
        }
        onActiveTranslationChanged: {
            if (!active)
                return
            view.panX = startX + activeTranslation.x
            view.panY = startY + activeTranslation.y
            view.clampPan()
        }
    }
}
