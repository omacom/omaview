import QtQuick

// Save and Edit, in a pill beside the hand; copying needs none, it's on
// the clipboard already.
Rectangle {
    id: pill
    objectName: "liftPill"
    // The picture whose lift it's for, and which way the window reads.
    required property Item view
    property bool rightToLeft: false
    readonly property real margin: 10
    visible: opacity > 0
    opacity: pill.view.liftSettled ? 1 : 0
    // In under a fifth of a second, as a menu comes in.
    Behavior on opacity { NumberAnimation { duration: pill.view.liftReleasing ? pill.view.liftEaseMs : 180 } }
    // Summed rather than the row's, which follows only once it's laid
    // out: placed as it appears, the pill must know its width then.
    width: savePill.width + (editable ? 1 + editPill.width : 0)
    // Omasnap is there to edit in (not editPill.visible, which is
    // false whenever the pill itself is hidden).
    readonly property bool editable: backend.canEdit
    height: 34
    // Hyprland's window rounding, as the app's other panels.
    radius: theme.radius
    // Opaque, with a ring in the text's colour, so it reads over any
    // picture, the lifted subject included.
    color: theme.background
    border.width: 1
    border.color: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.35)
    // Beside the hand: just below and after the pointer's tip, where the
    // cursor doesn't cover it (before it, right to left), turned to the
    // other side or above when that would leave the window. Placed as it
    // comes to rest and left there, unless what's lifted moves (a turn, a
    // zoom, a pan): then it goes by the subject's middle, where it now is.
    readonly property real afterTip: 14
    readonly property real belowTip: 22
    readonly property real aboveTip: 10
    function place() {
        const b = pill.view.liftedBounds
        const a = pill.view.liftAnchor.x >= 0 ? pill.view.liftAnchor
                                                : Qt.point(b.x + b.width / 2, b.y + b.height / 2)
        const top = margin, bottom = pill.view.height - margin
        const left = margin, right = pill.view.width - margin
        const after = a.x + afterTip, before = a.x - afterTip - width
        const px = pill.rightToLeft ? (before >= left ? before : after) : (after + width <= right ? after : before)
        let py = a.y + belowTip
        if (py + height > bottom)
            py = a.y - aboveTip - height
        x = Math.max(left, Math.min(right - width, px))
        y = Math.max(top, Math.min(bottom - height, py))
    }
    Connections {
        target: pill.view
        function onLiftSettledChanged() {
            if (pill.view.liftSettled)
                pill.place()
        }
        function onLiftedBoundsChanged() {
            // Not when it goes, for another lift: that one has its own hand.
            if (!pill.view.liftSettled || lift.cutoutRect.width <= 0)
                return
            pill.view.liftAnchor = Qt.point(-1, -1)
            pill.place()
        }
    }
    // Save and Edit, as one group: one ring, a hairline between.
    readonly property bool hovered: savePill.hovered || editPill.hovered
    component PillAction: Item {
        id: pillAction
        property string icon
        property string label
        property string description
        signal activated()
        readonly property alias hovered: actionMouse.containsMouse
        // From its parts, not the row's, which follows only once laid out.
        width: 14 + actionRow.spacing + actionLabel.implicitWidth + 28
        height: pill.height
        Accessible.role: Accessible.Button
        Accessible.name: description
        Accessible.onPressAction: activated()
        // Lit under the pointer, inside the ring.
        Rectangle {
            anchors.fill: parent
            anchors.margins: 3
            radius: Math.max(0, pill.radius - anchors.margins)
            color: actionMouse.containsMouse ? Qt.lighter(theme.background, 1.3) : "transparent"
        }
        Row {
            id: actionRow
            anchors.centerIn: parent
            spacing: 7
            Icon {
                name: pillAction.icon
                size: 14
                color: theme.foreground
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                id: actionLabel
                text: pillAction.label
                color: theme.foreground
                font.pixelSize: 13
                anchors.verticalCenter: parent.verticalCenter
            }
        }
        MouseArea {
            id: actionMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: pillAction.activated()
        }
    }
    Row {
        id: pillRow
        anchors.centerIn: parent
        PillAction {
            id: savePill
            objectName: "liftSave"
            icon: "save"
            label: qsTr("Save")
            description: qsTr("Save what's lifted")
            onActivated: lift.save()
        }
        Rectangle {
            visible: pill.editable
            width: 1
            height: 16
            anchors.verticalCenter: parent.verticalCenter
            color: pill.border.color
        }
        // As the controls' Edit: Omasnap, when it is installed.
        PillAction {
            id: editPill
            objectName: "liftEdit"
            visible: pill.editable
            icon: "edit"
            label: qsTr("Edit")
            description: qsTr("Edit what's lifted in Omasnap")
            onActivated: lift.edit()
        }
    }
}
