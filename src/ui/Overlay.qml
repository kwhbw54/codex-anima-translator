import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Window

Window {
    id: overlay

    required property var chatHistory

    title: "CACT · 合成チャット"
    width: 460
    height: 440
    minimumWidth: 320
    minimumHeight: 240
    visible: true
    flags: Qt.Window | Qt.WindowStaysOnTopHint
    color: "#17212c"

    Text {
        id: sampleNotice
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.margins: 14
        text: "合成データ · 原文と固定の訳文"
        color: "#c4d5e4"
        font.pixelSize: 14
    }

    ListView {
        id: history
        objectName: "chatHistoryView"
        anchors {
            top: sampleNotice.bottom
            bottom: parent.bottom
            left: parent.left
            right: parent.right
            margins: 12
        }
        clip: true
        spacing: 8
        boundsBehavior: Flickable.StopAtBounds
        model: overlay.chatHistory

        WheelHandler {
            target: null
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: function(event) {
                const steps = event.angleDelta.y / 120
                const delta = event.pixelDelta.y || steps * Application.styleHints.wheelScrollLines * 24
                const start = history.originY
                const end = start + Math.max(0, history.contentHeight - history.height)
                history.contentY = Math.max(start, Math.min(end, history.contentY - delta))
            }
        }

        ScrollBar.vertical: ScrollBar {
            objectName: "chatHistoryScrollBar"
            policy: ScrollBar.AlwaysOn
        }

        delegate: Rectangle {
            id: entry

            required property string sender
            required property string message
            required property string translation

            width: ListView.view.width - 14
            height: lines.implicitHeight + 20
            color: "#223140"
            radius: 7

            Column {
                id: lines
                anchors {
                    left: parent.left
                    right: parent.right
                    top: parent.top
                    margins: 10
                }
                spacing: 4

                Text {
                    width: parent.width
                    text: entry.sender
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: "#a4bcd0"
                    font.pixelSize: 13
                    font.bold: true
                }

                Text {
                    objectName: "originalChatText"
                    width: parent.width
                    text: entry.message
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: "#f4f7fa"
                    font.pixelSize: 16
                }

                Text {
                    width: parent.width
                    text: entry.translation
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: "#aee4d1"
                    font.pixelSize: 15
                }
            }
        }
    }
}
