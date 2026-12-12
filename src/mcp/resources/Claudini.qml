/*
* Audacity: A Digital Audio Editor
*/
import QtQuick

//! A small magician who pulls finished takes out of a hat
Item {
    id: root

    property bool performing: true

    Item {
        id: stage
        width: 420
        height: 270
        anchors.centerIn: parent
        scale: Math.max(0.4, Math.min(root.width / width, root.height / height, 1.6))

        // curtain
        Repeater {
            model: 2
            Row {
                required property int index
                x: index === 0 ? 0 : stage.width - width
                Repeater {
                    model: 3
                    Rectangle {
                        required property int index
                        width: 16
                        height: 246
                        radius: 8
                        color: index % 2 ? "#8c2030" : "#a82b3c"
                    }
                }
            }
        }
        Rectangle { y: 244; width: parent.width; height: 12; radius: 6; color: "#7a5230" }

        // magician
        Item {
            id: wizard
            x: 78
            y: 44
            width: 130
            height: 200
            transformOrigin: Item.Bottom

            SequentialAnimation on rotation {
                running: root.performing
                loops: Animation.Infinite
                NumberAnimation { to: -4; duration: 600; easing.type: Easing.InOutSine }
                NumberAnimation { to: 4; duration: 600; easing.type: Easing.InOutSine }
            }

            Rectangle { x: 8; y: 100; width: 114; height: 100; radius: 30; color: "#4b3a9e" } // cape
            Rectangle { x: 30; y: 110; width: 70; height: 90; radius: 24; color: "#d97757" }
            Rectangle { x: 22; y: 46; width: 86; height: 84; radius: 40; color: "#d97757" } // head

            // eyes
            Repeater {
                model: 2
                Rectangle {
                    id: eye
                    required property int index
                    x: index === 0 ? 42 : 72
                    y: 72
                    width: 16
                    height: 18
                    radius: 8
                    color: "white"
                    Rectangle {
                        x: 4 + 4 * Math.sin(look.value)
                        y: 6
                        width: 8
                        height: 9
                        radius: 4
                        color: "#22252b"
                    }
                    SequentialAnimation on scale {
                        running: root.performing
                        loops: Animation.Infinite
                        PauseAnimation { duration: 2300 }
                        NumberAnimation { to: 0.15; duration: 70 }
                        NumberAnimation { to: 1; duration: 90 }
                    }
                }
            }
            QtObject {
                id: look
                property real value: 1.5
                NumberAnimation on value {
                    running: root.performing
                    from: 0; to: 2 * Math.PI
                    duration: 4200
                    loops: Animation.Infinite
                }
            }

            // moustache and bow tie
            Rectangle { x: 42; y: 99; width: 26; height: 9; radius: 5; rotation: -14; color: "#3b2418" }
            Rectangle { x: 62; y: 99; width: 26; height: 9; radius: 5; rotation: 14; color: "#3b2418" }
            Rectangle { x: 46; y: 130; width: 18; height: 13; radius: 4; rotation: 12; color: "#e33b4b" }
            Rectangle { x: 66; y: 130; width: 18; height: 13; radius: 4; rotation: -12; color: "#e33b4b" }

            // top hat, lifts now and then
            Item {
                width: parent.width
                Rectangle { x: 38; y: 0; width: 54; height: 46; radius: 4; color: "#17181c" }
                Rectangle { x: 38; y: 32; width: 54; height: 9; color: "#e33b4b" }
                Rectangle { x: 22; y: 42; width: 86; height: 9; radius: 4; color: "#17181c" }
                SequentialAnimation on y {
                    running: root.performing
                    loops: Animation.Infinite
                    PauseAnimation { duration: 3000 }
                    NumberAnimation { to: -18; duration: 160; easing.type: Easing.OutQuad }
                    NumberAnimation { to: 0; duration: 420; easing.type: Easing.OutBounce }
                }
            }

            // arm with the wand
            Item {
                x: 104
                y: 136
                transformOrigin: Item.TopLeft
                rotation: -20
                SequentialAnimation on rotation {
                    running: root.performing
                    loops: Animation.Infinite
                    NumberAnimation { to: 12; duration: 300; easing.type: Easing.InOutQuad }
                    NumberAnimation { to: -30; duration: 420; easing.type: Easing.InOutQuad }
                    NumberAnimation { to: 4; duration: 260; easing.type: Easing.InOutQuad }
                    NumberAnimation { to: -22; duration: 500; easing.type: Easing.InOutQuad }
                }
                Rectangle { x: -8; y: -8; width: 48; height: 17; radius: 8; color: "#c96a4b" }
                Rectangle { x: 34; y: -3; width: 58; height: 6; radius: 3; color: "#17181c" }
                Rectangle { x: 84; y: -3; width: 12; height: 6; radius: 3; color: "white" }
            }
        }

        // what comes out of the hat
        Item {
            id: prop
            x: 270
            width: 80
            height: 80
            y: 150
            opacity: 0
            property int number: 0

            Row { // a waveform
                visible: prop.number % 4 === 0
                anchors.centerIn: parent
                spacing: 4
                Repeater {
                    model: [18, 42, 28, 62, 36, 50, 22]
                    Rectangle {
                        required property int modelData
                        anchors.verticalCenter: parent.verticalCenter
                        width: 7
                        height: modelData
                        radius: 3
                        color: "#7ddc9b"
                    }
                }
            }
            Text { visible: prop.number % 4 === 1; anchors.centerIn: parent; text: "♫"; font.pixelSize: 68; color: "#8fb8ff" }
            Text { visible: prop.number % 4 === 2; anchors.centerIn: parent; text: "✂"; font.pixelSize: 64; color: "#f2f3f5" }
            Item { // a rabbit
                visible: prop.number % 4 === 3
                anchors.fill: parent
                Rectangle { x: 22; y: 0; width: 13; height: 42; radius: 6; rotation: -8; color: "#f2f3f5" }
                Rectangle { x: 45; y: 0; width: 13; height: 42; radius: 6; rotation: 8; color: "#f2f3f5" }
                Rectangle { x: 14; y: 30; width: 52; height: 50; radius: 25; color: "#f2f3f5" }
                Rectangle { x: 27; y: 46; width: 7; height: 9; radius: 3; color: "#22252b" }
                Rectangle { x: 46; y: 46; width: 7; height: 9; radius: 3; color: "#22252b" }
                Rectangle { x: 36; y: 57; width: 8; height: 6; radius: 3; color: "#ff9eb0" }
            }

            SequentialAnimation {
                running: root.performing
                loops: Animation.Infinite
                PropertyAction { target: prop; property: "y"; value: 150 }
                PauseAnimation { duration: 500 }
                PropertyAction { target: prop; property: "opacity"; value: 1 }
                NumberAnimation { target: prop; property: "y"; to: 62; duration: 480; easing.type: Easing.OutBack }
                PauseAnimation { duration: 1100 }
                ParallelAnimation {
                    NumberAnimation { target: prop; property: "y"; to: 0; duration: 420; easing.type: Easing.InQuad }
                    NumberAnimation { target: prop; property: "opacity"; to: 0; duration: 420 }
                }
                ScriptAction { script: prop.number++ }
            }
        }

        // table with the hat
        Rectangle { x: 258; y: 150; width: 104; height: 10; radius: 5; color: "#2b2d34" }
        Rectangle { x: 268; y: 156; width: 84; height: 58; radius: 6; color: "#17181c" }
        Rectangle { x: 268; y: 166; width: 84; height: 10; color: "#e33b4b" }
        Rectangle { x: 244; y: 212; width: 132; height: 10; radius: 4; color: "#8a5f3a" }
        Rectangle { x: 256; y: 220; width: 8; height: 26; color: "#7a5230" }
        Rectangle { x: 356; y: 220; width: 8; height: 26; color: "#7a5230" }

        // sparks
        Repeater {
            model: 9
            Text {
                id: spark
                required property int index
                x: 222 + (index * 47) % 160
                y: 40 + (index * 31) % 100
                text: index % 2 ? "✦" : "★"
                color: ["#ffc46b", "#8fb8ff", "#ff9eb0"][index % 3]
                font.pixelSize: 14 + (index * 5) % 14
                opacity: root.performing ? 0 : 0.8
                SequentialAnimation on opacity {
                    running: root.performing
                    loops: Animation.Infinite
                    PauseAnimation { duration: (spark.index * 230) % 1300 }
                    NumberAnimation { to: 1; duration: 220 }
                    NumberAnimation { to: 0; duration: 520 }
                    PauseAnimation { duration: 700 }
                }
                RotationAnimation on rotation {
                    running: root.performing
                    from: 0; to: 360
                    duration: 2400 + spark.index * 200
                    loops: Animation.Infinite
                }
            }
        }
    }
}
