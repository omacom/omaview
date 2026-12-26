import QtQuick
import QtQuick.Layouts
import "Format.js" as Format

// The controls, shown from the start and hidden or brought back with Tab: the file across the top and the transport across the
// bottom, over gradients so they read on any picture. A picture's transport
// steps, zooms and turns rather than plays.
Item {
    id: overlay
    signal toggleFullscreen()
    signal showKeys()
    signal showGrid()
    property bool fullscreen: false
    property Item picture
    // Narrow windows keep what matters most: play, the time, fullscreen.
    // Everything medium adds needs about 670px, and roomy's volume and
    // audio track another 180, with room to spare for a wider font.
    // Compact tightens margins and clock spacing below 480px so a 405px
    // high-scale audio window still fits its playlist buttons; below 400px
    // (down to minimumWidth 320) playlist buttons step aside too.
    readonly property bool roomy: width >= 900
    readonly property bool medium: width >= 720
    readonly property bool compact: width < 480
    readonly property bool showPlaylist: backend.playlistCount > 1 && width >= 400
    readonly property real topInset: controlsTop.y + controlsTop.height
    readonly property real bottomInset: height - controlsBottom.y

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 120
        gradient: Gradient {
            GradientStop { position: 0; color: Qt.rgba(0, 0, 0, 0.75) }
            GradientStop { position: 1; color: "transparent" }
        }
    }
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 200
        gradient: Gradient {
            GradientStop { position: 0; color: "transparent" }
            GradientStop { position: 1; color: Qt.rgba(0, 0, 0, 0.85) }
        }
    }

    RowLayout {
        id: controlsTop
        objectName: "controlsTop"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: overlay.compact ? 14 : 22
        spacing: overlay.compact ? 8 : 12
        Text {
            text: backend.title
            color: "white"
            font.pixelSize: 17
            font.weight: Font.Medium
            elide: Text.ElideRight
            Layout.maximumWidth: overlay.width - 140
        }
        Item { Layout.fillWidth: true }
        ControlButton {
            visible: backend.isPicture || backend.hasVideo
            subtle: true
            icon: "copy"
            label: backend.isPicture ? qsTr("Copy picture") : qsTr("Copy frame")
            shortcut: "Ctrl+C"
            onClicked: backend.copy()
        }
        ControlButton {
            visible: backend.canEdit && (backend.isPicture || backend.hasVideo)
            subtle: true
            icon: backend.isPicture ? "edit" : "scissors"
            label: qsTr("Edit")
            shortcut: "E"
            onClicked: backend.edit()
        }
        ControlButton {
            objectName: "keysButton"
            subtle: true
            icon: "help"
            label: qsTr("Show or hide the shortcuts")
            shortcut: "?"
            onClicked: overlay.showKeys()
        }
    }

    ColumnLayout {
        id: controlsBottom
        objectName: "controlsBottom"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: overlay.compact ? 14 : 22
        spacing: overlay.compact ? 8 : 12

        Timeline {
            visible: !backend.isPicture
            expanded: true
            Layout.fillWidth: true
        }

        RowLayout {
            visible: backend.isPicture
            Layout.fillWidth: true
            spacing: overlay.compact ? 4 : 6
            ControlButton {
                visible: overlay.showPlaylist
                icon: "prev"
                onClicked: backend.previous()
            }
            Text {
                visible: overlay.showPlaylist
                Layout.leftMargin: overlay.compact ? 2 : 4
                Layout.rightMargin: overlay.compact ? 2 : 4
                text: qsTr("%1 of %2").arg((backend.playlistIndex + 1).toLocaleString(Qt.locale(), 'f', 0))
                                      .arg(backend.playlistCount.toLocaleString(Qt.locale(), 'f', 0))
                color: "white"
                font.pixelSize: 13
            }
            ControlButton {
                visible: overlay.showPlaylist
                icon: "next"
                onClicked: backend.next()
            }
            Item { Layout.fillWidth: true }
            ControlButton {
                icon: "zoomOut"
                onClicked: overlay.picture.zoomBy(0.8)
            }
            // The scale, which goes back to fitting the window.
            ControlButton {
                text: overlay.picture && !overlay.picture.fitted
                      ? Math.round(overlay.picture.ratio * 100).toLocaleString(Qt.locale(), 'f', 0) + "%" : qsTr("Fit")
                onClicked: overlay.picture.fitted ? overlay.picture.actualSize() : overlay.picture.reset()
            }
            ControlButton {
                icon: "zoomIn"
                onClicked: overlay.picture.zoomBy(1.25)
            }
            ControlButton {
                visible: overlay.medium
                icon: "turn"
                onClicked: backend.rotate(90)
            }
            ControlButton {
                visible: overlay.medium
                icon: "trash"
                onClicked: backend.trash()
            }
            ControlButton {
                objectName: "gridButton"
                visible: overlay.showPlaylist
                icon: "grid"
                label: qsTr("Every file in the folder")
                shortcut: "Ctrl+M"
                onClicked: overlay.showGrid()
            }
            ControlButton {
                icon: overlay.fullscreen ? "unfull" : "full"
                onClicked: overlay.toggleFullscreen()
            }
        }

        RowLayout {
            objectName: "transportRow"
            visible: !backend.isPicture
            Layout.fillWidth: true
            spacing: overlay.compact ? 4 : 6
            ControlButton {
                visible: overlay.showPlaylist
                icon: "prev"
                onClicked: backend.previous()
            }
            ControlButton {
                primary: true
                icon: backend.playing ? "pause" : "play"
                onClicked: backend.togglePlay()
            }
            ControlButton {
                objectName: "nextButton"
                visible: overlay.showPlaylist
                icon: "next"
                onClicked: backend.next()
            }
            ControlButton {
                visible: backend.seekable && overlay.medium
                icon: "back"
                onClicked: backend.seekBy(-5000)
            }
            ControlButton {
                visible: backend.seekable && overlay.medium
                icon: "fwd"
                onClicked: backend.seekBy(5000)
            }
            ControlButton {
                icon: backend.muted || backend.volume === 0 ? "mute" : "volume"
                onClicked: backend.toggleMute()
            }
            // The volume, draggable.
            Item {
                visible: overlay.roomy
                Layout.preferredWidth: 90
                Layout.preferredHeight: 20
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width
                    height: 4
                    color: Qt.rgba(1, 1, 1, 0.2)
                    Rectangle {
                        height: parent.height
                        width: parent.width * (backend.muted ? 0 : backend.volume / backend.maxVolume)
                        color: "white"
                    }
                    // The file's own level; past it is a boost.
                    Rectangle {
                        visible: backend.maxVolume > 1
                        x: parent.width / backend.maxVolume - 1
                        anchors.verticalCenter: parent.verticalCenter
                        width: 2
                        height: 10
                        color: Qt.rgba(1, 1, 1, 0.6)
                    }
                }
                MouseArea {
                    anchors.fill: parent
                    preventStealing: true
                    function set(x) { backend.setVolume(Math.max(0, Math.min(1, x / width)) * backend.maxVolume) }
                    onPressed: mouse => set(mouse.x)
                    onPositionChanged: mouse => { if (pressed) set(mouse.x) }
                }
            }
            Text {
                Layout.leftMargin: overlay.compact ? 4 : 10
                text: backend.duration > 0
                      ? Format.clock(backend.position) + (overlay.compact ? "/" : "  /  ") + Format.clock(backend.duration)
                      : Format.clock(backend.position)
                color: "white"
                font.family: "monospace"
                font.pixelSize: 13
            }
            Item { Layout.fillWidth: true }
            ControlButton {
                visible: overlay.medium || (overlay.width >= 600 && backend.looping)
                icon: "loop"
                checked: backend.looping
                onClicked: backend.toggleLoop()
            }
            ControlButton {
                visible: overlay.medium || (overlay.width >= 600 && backend.rate !== 1)
                text: backend.rate.toLocaleString(Qt.locale(), 'f', backend.rate * 4 % 4 === 0 ? 0 : 2) + "×"
                onClicked: backend.changeRate(backend.rate >= 2 ? -(backend.rate - 1) : 0.25)
            }
            ControlButton {
                visible: backend.subtitleChoices > 0 && overlay.medium
                icon: "subs"
                text: backend.subtitleLabel !== "" ? backend.subtitleLabel : qsTr("Off")
                onClicked: backend.cycleSubtitles()
            }
            ControlButton {
                visible: backend.audioTracks > 1 && overlay.roomy
                icon: "audio"
                text: backend.audioLabel
                onClicked: backend.cycleAudio()
            }
            ControlButton {
                objectName: "gridButton"
                visible: overlay.showPlaylist
                icon: "grid"
                label: qsTr("Every file in the folder")
                shortcut: "Ctrl+M"
                onClicked: overlay.showGrid()
            }
            ControlButton {
                icon: overlay.fullscreen ? "unfull" : "full"
                onClicked: overlay.toggleFullscreen()
            }
        }
    }
}
