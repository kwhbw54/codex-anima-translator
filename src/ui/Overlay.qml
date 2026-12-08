import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Window {
    id: root

    required property QtObject chatHistory
    required property var windowManager

    title: qsTr("CACT · 合成チャット")
    width: 460
    height: 440
    minimumWidth: 320
    minimumHeight: 240
    flags: Qt.Window | Qt.WindowStaysOnTopHint
    color: "#17212c"

    RowLayout {
        id: actions
        spacing: 8

        anchors {
            top: parent.top
            left: parent.left
            right: parent.right
            margins: 12
        }
        Text {
            text: qsTr("合成データ · 固定訳")
            elide: Text.ElideRight
            color: "#c4d5e4"
            font.pixelSize: 14

            Layout.fillWidth: true
        }

        Button {
            objectName: "openOverlayWindow"
            text: qsTr("ウィンドウを追加")
            palette.button: "#2f4a61"
            palette.buttonText: "#f4f7fa"
            onClicked: root.windowManager.openWindow()
        }
    }

    ListView {
        id: history
        objectName: "chatHistoryView"
        clip: true
        spacing: 8
        boundsBehavior: Flickable.StopAtBounds
        model: root.chatHistory

        delegate: ChatEntry {
            id: entryDelegate
            width: entryDelegate.ListView.view.width - 14
        }

        anchors {
            top: actions.bottom
            bottom: parent.bottom
            left: parent.left
            right: parent.right
            margins: 12
        }
        ScrollBar.vertical: ScrollBar {
            objectName: "chatHistoryScrollBar"
            policy: ScrollBar.AlwaysOn
        }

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
    }
}
