import QtQuick

// What's lifted out of the picture, drawn in the picture's own frame so it
// zooms, pans and turns with it: the rest of the picture dims, and the
// subject shows over it, undimmed, until it's put back.
Item {
    id: liftLayer
    objectName: "liftLayer"
    required property Item view

    // The surroundings at two thirds of their brightness and not blurred,
    // as the iPhone's.
    readonly property real dimLevel: 0.33
    readonly property int easeMs: view.liftEaseMs

    Rectangle {
        objectName: "liftDim"
        anchors.fill: parent
        color: "black"
        opacity: lift.lifted ? liftLayer.dimLevel : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: liftLayer.easeMs } }
    }

    Image {
        id: cutout
        objectName: "liftCutout"
        x: lift.cutoutRect.x * liftLayer.width
        y: lift.cutoutRect.y * liftLayer.height
        width: lift.cutoutRect.width * liftLayer.width
        height: lift.cutoutRect.height * liftLayer.height
        source: lift.cutoutSource
        // Off the GUI thread, however large the cutout.
        asynchronous: true
        smooth: true
        mipmap: true
        visible: lift.lifted
    }
}
