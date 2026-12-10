import QtQuick
import QtQuick.Controls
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
    readonly property bool roomy: width >= 900
    readonly property bool medium: width >= 720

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
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 22
        spacing: 12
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
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 22
        spacing: 12

        Timeline {
            visible: !backend.isPicture
            expanded: true
            Layout.fillWidth: true
        }

        RowLayout {
            visible: backend.isPicture
            Layout.fillWidth: true
            spacing: 6
            ControlButton {
                visible: backend.playlistCount > 1
                icon: "prev"
                onClicked: backend.previous()
            }
            Text {
                visible: backend.playlistCount > 1
                Layout.leftMargin: 4
                Layout.rightMargin: 4
                text: qsTr("%1 of %2").arg((backend.playlistIndex + 1).toLocaleString(Qt.locale(), 'f', 0))
                                      .arg(backend.playlistCount.toLocaleString(Qt.locale(), 'f', 0))
                color: "white"
                font.pixelSize: 13
            }
            ControlButton {
                visible: backend.playlistCount > 1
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
                visible: backend.playlistCount > 1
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
            visible: !backend.isPicture
            Layout.fillWidth: true
            spacing: 6
            ControlButton {
                visible: backend.playlistCount > 1
                icon: "prev"
                onClicked: backend.previous()
            }
            ControlButton {
                primary: true
                icon: backend.playing ? "pause" : "play"
                onClicked: backend.togglePlay()
            }
            ControlButton {
                visible: backend.playlistCount > 1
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
                Layout.leftMargin: 10
                text: backend.duration > 0 ? Format.clock(backend.position) + "  /  " + Format.clock(backend.duration)
                                           : Format.clock(backend.position)
                color: "white"
                font.family: "monospace"
                font.pixelSize: 13
            }
            Item { Layout.fillWidth: true }
            ControlButton {
                visible: overlay.medium || backend.looping
                icon: "loop"
                checked: backend.looping
                onClicked: backend.toggleLoop()
            }
            ControlButton {
                visible: overlay.medium || backend.rate !== 1
                text: backend.rate.toLocaleString(Qt.locale(), 'f', backend.rate * 4 % 4 === 0 ? 0 : 2) + "×"
                onClicked: backend.changeRate(backend.rate >= 2 ? -(backend.rate - 1) : 0.25)
            }
            ControlButton {
                id: subtitleButton
                objectName: "subtitleButton"
                visible: backend.subtitleChoices > 0 && overlay.medium
                icon: "subs"
                text: backend.subtitleLabel !== "" ? backend.subtitleLabel : qsTr("Off")
                menu: true
                onClicked: backend.cycleSubtitles()
                onMenuRequested: subtitleMenu.open()

                // A right click: every choice at once, to pick from rather than
                // step through.
                Popup {
                    id: subtitleMenu
                    objectName: "subtitleMenu"
                    // Above the button, its right edge at the button's.
                    x: subtitleButton.width - width
                    y: -height - 8
                    width: 220
                    height: Math.min(subtitleList.contentHeight + topPadding + bottomPadding, overlay.height * 0.6)
                    padding: 6
                    // Modal, so the list has the keys, but not darkened behind.
                    modal: true
                    dim: false
                    focus: true
                    background: Rectangle {
                        color: Qt.rgba(theme.background.r, theme.background.g, theme.background.b, 0.95)
                        border.color: theme.colors.selection
                        radius: theme.radius
                    }
                    // On the choice showing, and in view however long the list, from
                    // the start, before the transition ends, so the keys act on it at once.
                    onAboutToShow: {
                        subtitleList.currentIndex = backend.currentSubtitle + 1
                        subtitleList.positionViewAtIndex(subtitleList.currentIndex, ListView.Contain)
                    }
                    function choose(row) {
                        backend.chooseSubtitles(row - 1)
                        close()
                    }
                    contentItem: ListView {
                        id: subtitleList
                        objectName: "subtitleList"
                        clip: true
                        focus: true
                        keyNavigationEnabled: true
                        boundsBehavior: Flickable.StopAtBounds
                        highlightMoveDuration: 0
                        // Off first, then the choices in C's order.
                        model: [qsTr("Off")].concat(backend.subtitleLabels)
                        ScrollBar.vertical: ScrollBar {}
                        Keys.onReturnPressed: subtitleMenu.choose(currentIndex)
                        Keys.onEnterPressed: subtitleMenu.choose(currentIndex)
                        delegate: Rectangle {
                            required property int index
                            required property string modelData
                            width: ListView.view.width
                            height: 30
                            radius: Math.min(4, theme.radius)
                            // On the theme's background, so in its colours, light or dark.
                            color: row.containsMouse || ListView.isCurrentItem
                                   ? Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.12) : "transparent"
                            Accessible.role: Accessible.MenuItem
                            Accessible.name: modelData
                            Text {
                                objectName: "subtitleName"
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 10
                                verticalAlignment: Text.AlignVCenter
                                text: modelData
                                // What's showing now, in the accent.
                                color: index === backend.currentSubtitle + 1 ? theme.accent : theme.foreground
                                font.pixelSize: 13
                                elide: Text.ElideRight
                            }
                            MouseArea {
                                id: row
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: subtitleMenu.choose(index)
                            }
                        }
                    }
                }
            }
            ControlButton {
                visible: backend.audioTracks > 1 && overlay.roomy
                icon: "audio"
                text: backend.audioLabel
                onClicked: backend.cycleAudio()
            }
            ControlButton {
                objectName: "gridButton"
                visible: backend.playlistCount > 1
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
