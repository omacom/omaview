import QtQuick
import QtQuick.Controls
import QtQuick.Window

// Ctrl+M: every file in the folder as a tile, the one shown picked. The
// pick follows the pointer as it moves, and the arrows while they're used;
// Enter or a click opens it, Esc goes back. A picked video flips through ten
// frames from across it, as a silent preview of the whole thing. As you scroll,
// a floating month/year fades in at the top right and out again after a short
// pause, a scrollbar floats over the tiles while you scroll, and the wheel
// coasts to a stop the way a Mac trackpad does.
FocusScope {
    id: grid
    objectName: "grid"
    property real tileSize: 240
    signal picked(int index)
    signal closed()


    // Takes every key but the window's Ctrl ones, fullscreen and quit, so
    // the player's keys don't act on the file behind.
    Keys.onShortcutOverride: event => {
        event.accepted = !(event.modifiers & Qt.ControlModifier) && event.key !== Qt.Key_F && event.key !== Qt.Key_Q
    }

    Rectangle {
        anchors.fill: parent
        color: "black"
    }
    // Clicks between the tiles stop here, rather than playing the file behind.
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.AllButtons
    }

    GridView {
        id: view
        objectName: "gridView"
        anchors.fill: parent
        anchors.margins: gap
        // No right gutter: tiles run to the window edge so the floating
        // scrollbar can sit on the photos instead of in empty black.
        anchors.rightMargin: 0
        focus: true
        clip: true
        readonly property real gap: 8
        // Tiles stretch to fill a row, so the grid runs to the window's edge.
        readonly property int columns: Math.max(1, Math.floor(width / (grid.tileSize + gap)))
        readonly property real tileWidth: Math.floor(width / columns) - gap
        readonly property real tileHeight: Math.round(tileWidth * 3 / 4)
        // Decoded at sizes in steps, so a zoom doesn't decode every tile again;
        // logical pixels, which Qt multiplies by the screen's ratio itself.
        readonly property int decodeWidth: Math.ceil(tileWidth / 80) * 80
        // A pick made with the keys scrolls into view; one made with the
        // pointer is already there.
        property bool byKeys: false
        // One continuous momentum scroll: we own the wheel (Flickable's step
        // scroll is blocked), feed velocity, and integrate every frame — same
        // motion during the gesture and as it eases out. Past the ends, the
        // grid rubber-bands (Mac touchpad) then springs back. Touchpad slides
        // keep a peak velocity and glide after lift like wheel notches do.
        property real coastVelocity: 0
        property real coastPeak: 0
        property bool coastGesture: false
        property double coastLastMs: 0
        readonly property real maxContentY: Math.max(0, contentHeight - height)
        // Soft edge only (was max(48, height*0.35), then 0.07).
        readonly property real rubberLimit: Math.max(6, height * 0.03)
        readonly property bool overscrolled: contentY < -0.5 || contentY > maxContentY + 0.5
        function clampY(y) {
            return Math.max(0, Math.min(maxContentY, y))
        }
        function stopCoast() {
            coastVelocity = 0
            coastPeak = 0
            coastGesture = false
            coastRelease.stop()
            if (overscrolled)
                contentY = clampY(contentY)
        }
        function addCoast(dy, pixel) {
            // dy > 0 means wheel-up / content moves up (contentY decreases).
            cancelFlick()
            const now = Date.now()
            const dt = coastLastMs > 0 ? Math.max(0.008, Math.min(0.05, (now - coastLastMs) / 1000)) : 0.016
            coastLastMs = now
            // Match glide to the gesture: speed from this event, blended so a
            // small nudge stays mild and a long flick builds real speed.
            // Touchpad pixel deltas are smaller/faster than wheel notches.
            let instant = -dy / dt
            if (pixel)
                instant *= 1.6
            coastVelocity = coastVelocity * 0.4 + instant * 0.6
            coastVelocity = Math.max(-9000, Math.min(9000, coastVelocity))
            if (Math.abs(coastVelocity) > Math.abs(coastPeak))
                coastPeak = coastVelocity
            coastGesture = true
            coastRelease.restart()
        }
        Timer {
            id: coastRelease
            // Finger/wheel idle: start free glide. Touchpads slow before lift,
            // so restore the peak from the slide (wheel notches already pulse).
            interval: 50
            onTriggered: {
                view.coastGesture = false
                if (Math.abs(view.coastPeak) > 400
                        && Math.abs(view.coastVelocity) < Math.abs(view.coastPeak) * 0.5)
                    view.coastVelocity = view.coastPeak * 0.8
                view.coastPeak = 0
            }
        }
        // Month/year of the tiles under the top of the view (Photos-style).
        property string timelineLabel: ""
        function refreshTimeline() {
            if (count <= 0) {
                timelineLabel = ""
                timeline.hide()
                return
            }
            // First tile whose top is at or below the top of the viewport.
            let index = indexAt(contentX + cellWidth / 2, contentY + 1)
            if (index < 0)
                index = indexAt(contentX + cellWidth / 2, contentY + cellHeight / 2)
            if (index < 0)
                index = Math.max(0, Math.min(count - 1, Math.floor(contentY / cellHeight) * columns))
            const path = backend.playlist[index]
            timelineLabel = path ? backend.monthYearOf(path) : ""
            timeline.pulse()
        }
        onCurrentIndexChanged: {
            if (byKeys) {
                stopCoast()
                positionViewAtIndex(currentIndex, GridView.Contain)
            }
            byKeys = false
        }
        onContentYChanged: {
            refreshTimeline()
            scrollBar.pulse()
        }
        onCountChanged: Qt.callLater(refreshTimeline)
        onModelChanged: Qt.callLater(refreshTimeline)
        // The pointer picks what it moves over; resting, it leaves the keys'
        // pick alone, even as the keys scroll the tiles under it, which Qt
        // reports as hovering too. Only a move on screen counts.
        HoverHandler {
            property point last: Qt.point(-1, -1)
            onPointChanged: {
                const at = point.scenePosition
                if (at.x === last.x && at.y === last.y)
                    return
                last = at
                const index = view.indexAt(point.position.x + view.contentX, point.position.y + view.contentY)
                if (index >= 0)
                    view.currentIndex = index
            }
        }
        cellWidth: tileWidth + gap
        cellHeight: tileHeight + gap
        model: backend.playlist
        currentIndex: backend.playlistIndex
        cacheBuffer: height * 3
        // Overshoot is ours (wheel/touchpad coast), not Flickable's.
        boundsBehavior: Flickable.StopAtBounds
        flickDeceleration: 250
        maximumFlickVelocity: 6000
        keyNavigationEnabled: true
        highlightFollowsCurrentItem: false
        // Attached for scrolling math; reparented onto the grid so Material
        // cannot inset the tiles — the bar floats over the rightmost photos.
        ScrollBar.vertical: scrollBar

        FrameAnimation {
            // Keep ticking while rubber-banding so the spring can settle.
            running: Math.abs(view.coastVelocity) > 12 || view.overscrolled
            onTriggered: {
                const dt = Math.min(0.04, frameTime > 0 ? frameTime : 1 / 60)
                const maxY = view.maxContentY
                let y = view.contentY
                let v = view.coastVelocity
                const pastTop = y < 0
                const pastBottom = y > maxY
                // Resist motion further past the edge; free motion back in.
                let dy = v * dt
                if ((pastTop && dy < 0) || (pastBottom && dy > 0))
                    dy *= 0.35
                y += dy
                if (pastTop || y < 0)
                    v += -y * 22
                else if (pastBottom || y > maxY)
                    v += -(y - maxY) * 22
                else if (!view.coastGesture) {
                    // Free glide after lift/notch. Longer than in-gesture so a
                    // touchpad slide coasts like a wheel flick.
                    const halfLife = 0.2 + Math.min(1.1, Math.abs(v) / 3500)
                    v *= Math.pow(0.5, dt / halfLife)
                }
                if (pastTop || pastBottom || y < 0 || y > maxY)
                    v *= Math.pow(0.5, dt / 0.06)
                y = Math.max(-view.rubberLimit, Math.min(maxY + view.rubberLimit, y))
                view.contentY = y
                view.coastVelocity = Math.max(-9000, Math.min(9000, v))
                if (Math.abs(view.coastVelocity) < 25 && Math.abs(y - view.clampY(y)) < 1.5) {
                    view.contentY = view.clampY(y)
                    view.coastVelocity = 0
                }
            }
        }

        Component.onCompleted: {
            positionViewAtIndex(currentIndex, GridView.Center)
            refreshTimeline()
        }
        onColumnsChanged: Qt.callLater(() => {
            positionViewAtIndex(currentIndex, GridView.Contain)
            refreshTimeline()
        })

        Keys.onReturnPressed: grid.picked(currentIndex)
        Keys.onEnterPressed: grid.picked(currentIndex)
        Keys.onEscapePressed: grid.closed()
        Keys.onPressed: event => {
            byKeys = true
            stopCoast()
            if (event.key === Qt.Key_Home)
                currentIndex = 0
            else if (event.key === Qt.Key_End)
                currentIndex = count - 1
            else
                return
            event.accepted = true
        }

        delegate: Item {
            id: tile
            required property string modelData
            required property int index
            readonly property string kind: backend.kindOf(modelData)
            // The file as it is now: a tile for a file edited since is a new
            // one, not Qt's cached copy of the old.
            readonly property string address: backend.fileStamp(modelData) + "/" + encodeURIComponent(modelData)
            readonly property bool wanted: kind === "video" && view.currentIndex === index
            readonly property bool previewing: wanted && dwell.done
            onWantedChanged: dwell.done = false
            width: view.cellWidth
            height: view.cellHeight

            Rectangle {
                id: frame
                width: view.tileWidth
                height: view.tileHeight
                // Shows at once, before its picture, so the grid is there
                // from the first frame and fills in as the tiles decode.
                color: Qt.rgba(1, 1, 1, 0.08)
                radius: Math.min(4, theme.radius)
                clip: true

                Image {
                    anchors.fill: parent
                    visible: tile.kind !== "audio"
                    source: tile.kind === "audio" ? "" : "image://thumbnail/" + tile.address
                    sourceSize: Qt.size(view.decodeWidth, Math.round(view.decodeWidth * 3 / 4))
                    // Whole picture in the tile — crop made portraits unrecognisable.
                    fillMode: Image.PreserveAspectFit
                    asynchronous: true
                }
                // A song has no picture of its own here: its name.
                Column {
                    visible: tile.kind === "audio"
                    anchors.centerIn: parent
                    width: parent.width - 24
                    spacing: 10
                    Icon {
                        anchors.horizontalCenter: parent.horizontalCenter
                        name: "music"
                        size: Math.min(48, frame.height / 3)
                        color: "#6a6a70"
                    }
                    Text {
                        width: parent.width
                        text: tile.modelData.split("/").pop()
                        color: "#c8c8cc"
                        font.pixelSize: 13
                        elide: Text.ElideMiddle
                        horizontalAlignment: Text.AlignHCenter
                    }
                }
                Loader {
                    anchors.fill: parent
                    active: tile.previewing
                    sourceComponent: Image {
                        id: strip
                        objectName: "gridPreview"
                        property int frame: 0
                        // Over the poster once the first frame is in, and the
                        // last one kept while the next loads.
                        property bool started: false
                        visible: started
                        onStatusChanged: if (status === Image.Ready) started = true
                        source: "image://thumbnail/frame/" + frame + "/" + tile.address
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        retainWhileLoading: true
                        Timer {
                            interval: 400
                            repeat: true
                            running: strip.status === Image.Ready
                            onTriggered: strip.frame = (strip.frame + 1) % 10
                        }
                    }
                }
                Rectangle {
                    anchors.fill: parent
                    color: "transparent"
                    radius: frame.radius
                    border.width: view.currentIndex === tile.index ? 3 : 0
                    border.color: theme.accent
                }
            }
            // A pointer passing over doesn't start every video it crosses.
            Timer {
                id: dwell
                property bool done: false
                interval: 300
                running: tile.wanted && !done
                onTriggered: done = true
            }
            TapHandler {
                onTapped: grid.picked(tile.index)
            }
        }
    }



    // On top of the GridView so Flickable cannot step-scroll the wheel; clicks
    // still pass through (NoButton). ScrollBar stays above at z:3.
    MouseArea {
        anchors.fill: view
        z: 2
        acceptedButtons: Qt.NoButton
        onWheel: wheel => {
            const pixel = wheel.pixelDelta.y !== 0 || wheel.pixelDelta.x !== 0
            const dy = pixel
                     ? (wheel.pixelDelta.y !== 0 ? wheel.pixelDelta.y : wheel.pixelDelta.x)
                     : (wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.angleDelta.x) * 0.45
            view.addCoast(dy, pixel)
            wheel.accepted = true
        }
    }

    ScrollBar {
        id: scrollBar
        objectName: "gridScrollBar"
        parent: grid
        z: 3
        anchors.top: view.top
        anchors.bottom: view.bottom
        // Over the rightmost tiles (view is flush right), not in a side gutter.
        anchors.right: view.right
        anchors.rightMargin: 4 + (view.width - view.columns * view.cellWidth)
        width: 8
        padding: 0
        policy: ScrollBar.AlwaysOn
        minimumSize: 0.08
        opacity: 0
        visible: opacity > 0.01 && view.contentHeight > view.height
        interactive: visible

        function pulse() {
            if (view.contentHeight <= view.height) {
                hide()
                return
            }
            opacity = 1
            scrollHide.restart()
        }
        function hide() {
            scrollHide.stop()
            opacity = 0
        }

        Behavior on opacity {
            NumberAnimation {
                duration: 180
                easing.type: Easing.InOutQuad
            }
        }
        Timer {
            id: scrollHide
            interval: 2000
            onTriggered: scrollBar.opacity = 0
        }
        onPressedChanged: {
            if (pressed) {
                view.stopCoast()
                scrollHide.stop()
            } else if (opacity > 0) {
                scrollHide.restart()
            }
        }
        onHoveredChanged: if (hovered) scrollHide.stop(); else if (opacity > 0 && !pressed) scrollHide.restart()

        contentItem: Rectangle {
            implicitWidth: 10
            radius: width / 2
            color: Qt.rgba(1, 1, 1, scrollBar.pressed ? 0.9 : scrollBar.hovered ? 0.78 : 0.65)
        }
        background: Item {}
    }

    // Floating month/year at the top right while you scroll; fades away
    // two seconds after the view settles.
    Item {
        id: timeline
        objectName: "gridTimeline"
        anchors.right: parent.right
        anchors.rightMargin: view.gap + 8
        anchors.top: parent.top
        anchors.topMargin: view.gap + 4
        width: chip.width
        height: chip.height
        opacity: 0
        visible: opacity > 0.01
        z: 2

        function pulse() {
            if (!label.text) {
                hide()
                return
            }
            opacity = 1
            dateHide.restart()
        }
        function hide() {
            dateHide.stop()
            opacity = 0
        }

        Behavior on opacity {
            NumberAnimation {
                duration: 220
                easing.type: Easing.InOutQuad
            }
        }
        Timer {
            id: dateHide
            interval: 2000
            onTriggered: timeline.opacity = 0
        }

        Rectangle {
            id: chip
            width: label.implicitWidth + 20
            height: label.implicitHeight + 12
            radius: Math.min(8, theme.radius)
            color: Qt.rgba(0, 0, 0, 0.55)
            Text {
                id: label
                objectName: "gridTimelineLabel"
                anchors.centerIn: parent
                text: view.timelineLabel
                color: "#f2f2f4"
                font.pixelSize: 16
                font.weight: Font.DemiBold
            }
        }
    }
}
