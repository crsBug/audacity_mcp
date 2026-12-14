/*
* Audacity: A Digital Audio Editor
*/
import QtQuick

Rectangle {
    id: root

    required property var panel
    readonly property string mode: panel.state
    readonly property bool working: mode === "claude"
    readonly property bool resting: mode === "rest"
    readonly property bool recording: mode === "recording"
    readonly property bool between: mode === "ready" || mode === "saved"

    function t(en, de) { return panel.german ? de : en }
    function time(s) { return Math.floor(s / 60) + ":" + String(s % 60).padStart(2, "0") }

    focus: true
    // before the shortcuts of the main window
    Keys.onShortcutOverride: event => event.accepted = event.key === Qt.Key_Space || event.key === Qt.Key_Escape
    Keys.onPressed: event => {
        if (event.key !== Qt.Key_Space && event.key !== Qt.Key_Escape)
            return
        event.accepted = true
        if (event.isAutoRepeat)
            return
        if (event.key === Qt.Key_Escape)
            panel.reset()
        else if (recording)
            panel.finish()
        else
            panel.start()
    }

    color: recording ? "#341d22" : "#22252b"
    border.width: recording ? 8 : mode === "saved" ? 4 : 0
    border.color: recording ? "#ff4d4f" : panel.notice !== "" ? "#e0a03c" : "#4caf6d"

    component Label: Text {
        color: "#f2f3f5"
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        font.family: "Segoe UI"
    }

    component PanelButton: Rectangle {
        id: button
        property string label
        property string key
        property color base: "#3a3f49"
        signal clicked()
        height: 60
        radius: 8
        color: mouse.pressed ? Qt.darker(base, 1.25) : mouse.containsMouse ? Qt.lighter(base, 1.15) : base
        Accessible.role: Accessible.Button
        Accessible.name: label
        Accessible.onPressAction: button.clicked()
        Column {
            anchors.centerIn: parent
            Label {
                anchors.horizontalCenter: parent.horizontalCenter
                text: button.label
                font.pixelSize: 20
                font.weight: Font.DemiBold
            }
            Label {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: button.key !== ""
                text: button.key
                font.pixelSize: 12
                color: "#dfe2e8"
            }
        }
        MouseArea {
            id: mouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: button.clicked()
        }
    }

    // the whole background moves the window, also where the title bar is off screen
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton
        onPressed: panel.startMove()
    }

    // recording

    Item {
        anchors.fill: parent
        anchors.margins: 28
        visible: !root.working && !root.resting

        Label {
            id: progress
            text: root.t("%1 of %2", "%1 von %2").arg(panel.index + 1).arg(panel.count)
                  + root.t("  ·  %1 recorded", "  ·  %1 aufgenommen").arg(panel.doneCount)
            font.pixelSize: 16
            color: "#b4b9c4"
        }
        Label {
            anchors.right: parent.right
            text: root.recording ? "● " + root.t("Recording ", "Aufnahme ") + root.time(panel.seconds)
                  : root.mode === "saved" ? "✓ " + root.t("Recorded", "Aufgenommen")
                  : root.mode === "ready" ? root.t("Ready", "Bereit") : root.t("One moment …", "Moment …")
            font.pixelSize: 20
            font.weight: Font.DemiBold
            color: root.recording ? "#ff8587" : root.mode !== "saved" ? "#b4b9c4" : panel.notice !== "" ? "#ffc46b" : "#7ddc9b"
        }

        Label {
            id: figure
            anchors.top: progress.bottom
            anchors.topMargin: 16
            width: parent.width
            text: panel.figure
            font.pixelSize: 28
            font.weight: Font.DemiBold
            color: "#ffc46b"
        }
        Label {
            id: voice
            anchors.top: figure.bottom
            width: parent.width
            text: panel.voice
            font.pixelSize: 19
            color: "#d0d4dc"
        }

        Label {
            anchors.top: voice.bottom
            anchors.bottom: meter.top
            anchors.topMargin: 12
            anchors.bottomMargin: 8
            width: parent.width
            text: panel.text
            verticalAlignment: Text.AlignVCenter
            fontSizeMode: Text.Fit
            minimumPixelSize: 18
            font.pixelSize: 44
            font.weight: Font.Medium
        }

        Rectangle {
            id: meter
            anchors.bottom: notice.top
            anchors.bottomMargin: 8
            width: parent.width
            height: 8
            radius: 4
            color: "#1a1c21"
            opacity: root.recording ? 1 : 0
            Rectangle {
                width: parent.width * panel.level
                height: parent.height
                radius: 4
                color: panel.level > 0.98 ? "#ff4d4f" : "#4caf6d"
            }
        }

        Label {
            id: notice
            anchors.bottom: mainButtons.top
            anchors.bottomMargin: 12
            width: parent.width
            text: panel.notice !== "" ? "⚠ " + panel.notice
                  : panel.fileName + (root.t("  ·  Sentence ", "  ·  Satz ") + panel.sentence)
            font.pixelSize: panel.notice !== "" ? 18 : 13
            color: panel.notice !== "" ? "#ffc46b" : "#8d93a0"
        }

        Row {
            id: mainButtons
            anchors.bottom: smallButtons.top
            anchors.bottomMargin: 12
            width: parent.width
            spacing: 12

            PanelButton {
                visible: root.mode === "ready"
                width: parent.width
                height: 72
                base: "#c8323a"
                label: "START"
                key: root.t("Space", "Leertaste")
                onClicked: panel.start()
            }
            PanelButton {
                visible: root.recording || root.mode === "saved"
                width: root.recording ? (parent.width - 12) / 3 : parent.width
                height: 72
                label: "RESET"
                key: "Esc"
                onClicked: panel.reset()
            }
            PanelButton {
                visible: root.recording
                width: (parent.width - 12) * 2 / 3
                height: 72
                base: "#2c8a4b"
                label: root.t("DONE", "FERTIG")
                key: root.t("Space", "Leertaste")
                onClicked: panel.finish()
            }
            Item { // keeps the layout while starting and stopping
                visible: !root.between && !root.recording
                width: parent.width
                height: 72
            }
        }

        Row {
            id: smallButtons
            anchors.bottom: parent.bottom
            width: parent.width
            height: 48
            spacing: 12
            opacity: root.between ? 1 : 0
            enabled: root.between

            PanelButton {
                width: 64
                height: 48
                label: "←"
                Accessible.name: root.t("Previous line", "Voriger Satz")
                onClicked: panel.go(-1)
            }
            PanelButton {
                width: 64
                height: 48
                label: "→"
                Accessible.name: root.t("Next line", "Nächster Satz")
                onClicked: panel.go(1)
            }
            PanelButton {
                width: (parent.width - 164) / 2
                height: 48
                label: "PAUSE"
                onClicked: panel.pause()
            }
            PanelButton {
                width: (parent.width - 164) / 2
                height: 48
                label: root.t("END", "SCHLUSS")
                onClicked: panel.stopSession()
            }
        }
    }

    // pause

    Item {
        anchors.fill: parent
        anchors.margins: 28
        visible: root.working || root.resting

        Label {
            id: workTitle
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: root.resting ? root.t("Ta-da! Claudini has finished", "Tadaa! Claudini ist fertig")
                  : root.t("Quiet please, Claudini is conjuring", "Bitte Ruhe, Claudini zaubert")
            font.pixelSize: 30
            font.weight: Font.DemiBold
            color: "#ffc46b"
        }
        Label {
            id: workText
            anchors.top: workTitle.bottom
            anchors.topMargin: 6
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: {
                const steps = panel.workTotal > 0 && root.working ? "  (" + panel.workDone + "/" + panel.workTotal + ")" : ""
                if (panel.workText !== "")
                    return panel.workText + steps
                if (root.resting)
                    return root.t("%1 of %2 lines recorded", "%1 von %2 Sätzen aufgenommen").arg(panel.doneCount).arg(panel.count)
                return root.t("Please leave Audacity alone for a moment.", "Audacity bitte kurz in Ruhe lassen.")
            }
            font.pixelSize: 18
            color: "#d0d4dc"
        }

        Rectangle {
            id: workBar
            anchors.top: workText.bottom
            anchors.topMargin: 10
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(parent.width, 520)
            height: 14
            radius: 7
            color: "#1a1c21"
            visible: root.working && panel.workTotal > 0
            Accessible.role: Accessible.ProgressBar
            Accessible.name: root.t("Progress", "Fortschritt")
            Rectangle {
                // the step that is reported is still going on
                readonly property real done: panel.workTotal > 0 ? Math.max(0, Math.min(panel.workDone - 1, panel.workTotal)) / panel.workTotal : 0
                width: Math.max(height, parent.width * done)
                height: parent.height
                radius: 7
                color: "#ffc46b"
                Behavior on width { NumberAnimation { duration: 400; easing.type: Easing.OutCubic } }
            }
        }

        Claudini {
            anchors.top: workBar.bottom
            anchors.topMargin: 4
            anchors.bottom: saying.top
            anchors.horizontalCenter: parent.horizontalCenter
            width: parent.width
            performing: root.working && root.visible
        }

        Label {
            id: saying
            anchors.bottom: pauseButtons.top
            anchors.bottomMargin: 12
            width: parent.width
            height: 28
            horizontalAlignment: Text.AlignHCenter
            font.pixelSize: 17
            font.italic: true
            color: "#b4b9c4"

            property int number: 0
            readonly property var lines: panel.german ? [
                "„Abrakadabra, Stille verschwinde!“",
                "„Ich zersäge jetzt eine Pause.“",
                "„Nichts im Hut. Moment … doch, ein Take!“",
                "„Bitte nicht klatschen, das Mikrofon ist empfindlich.“",
                "„Ist das Ihre WAV-Datei?“",
                "„Der Schnitt ist schneller als das Ohr!“"
            ] : [
                "“Abracadabra, silence be gone!”",
                "“I shall now saw a pause in half.”",
                "“Nothing in the hat. Wait … a take!”",
                "“Please don't clap, the microphone is sensitive.”",
                "“Is this your WAV file?”",
                "“The cut is quicker than the ear!”"
            ]
            text: root.working ? lines[number % lines.length] : ""
            Timer {
                interval: 5000
                repeat: true
                running: root.working
                onTriggered: saying.number++
            }
        }

        Row {
            id: pauseButtons
            anchors.bottom: parent.bottom
            width: parent.width
            height: 60
            spacing: 12

            PanelButton {
                visible: root.resting && !panel.allDone
                width: (parent.width - 12) * 2 / 3
                base: "#2c8a4b"
                label: root.t("CONTINUE", "WEITER")
                onClicked: panel.resume()
            }
            PanelButton {
                visible: root.resting && panel.allDone
                width: (parent.width - 12) * 2 / 3
                label: root.t("VIEW LINES", "SÄTZE ANSEHEN")
                onClicked: panel.resume()
            }
            PanelButton {
                visible: root.resting
                width: (parent.width - 12) / 3
                label: root.t("END", "SCHLUSS")
                onClicked: panel.stopSession()
            }
            PanelButton {
                visible: root.working && panel.clientSilent
                width: parent.width
                label: root.t("Claude does not answer. Continue without", "Claude meldet sich nicht. Ohne Claude weiter")
                onClicked: panel.resume()
            }
        }
    }
}
