import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Window {
    id: root

    required property var preferences
    required property var windowManager
    required property int windowNumber
    required property bool syntheticInput

    title: syntheticInput ? qsTr("CACT · 合成チャット %1").arg(windowNumber)
                          : qsTr("CACT · 受信チャット %1").arg(windowNumber)
    width: 460
    height: 440
    minimumWidth: 320
    minimumHeight: 240
    maximumWidth: 8192
    maximumHeight: 8192
    flags: Qt.Window
           | (preferences.alwaysOnTop ? Qt.WindowStaysOnTopHint : 0)
           | (preferences.positionLocked ? Qt.FramelessWindowHint : 0)
           | (preferences.clickThrough ? Qt.WindowTransparentForInput : 0)
    color: Qt.rgba(23 / 255, 33 / 255, 44 / 255, preferences.backgroundOpacity)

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
            text: root.syntheticInput ? qsTr("合成データ") : qsTr("パイプ受信 · 原文")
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

        Button {
            objectName: "openOverlaySettings"
            text: qsTr("設定")
            palette.button: "#2f4a61"
            palette.buttonText: "#f4f7fa"
            Layout.preferredWidth: 68
            onClicked: root.windowManager.showSettings(root)
        }
    }

    ChatList {
        id: history
        objectName: "chatHistoryView"
        preferences: root.preferences

        anchors {
            top: actions.bottom
            bottom: footer.top
            left: parent.left
            right: parent.right
            margins: 12
        }
    }

    RowLayout {
        id: footer
        spacing: 8

        anchors {
            left: parent.left
            right: parent.right
            bottom: parent.bottom
            margins: 12
        }
        Button {
            objectName: "appendSyntheticSample"
            text: qsTr("合成メッセージを追加")
            visible: root.syntheticInput
            palette.button: "#2f4a61"
            palette.buttonText: "#f4f7fa"
            onClicked: root.windowManager.addSample()
        }
        Item {
            Layout.fillWidth: true
        }
        Button {
            objectName: "jumpToLatest"
            text: qsTr("最新へ")
            enabled: history.count > 0 && !history.atYEnd
            opacity: enabled ? 1.0 : 0.55
            palette.button: "#2f4a61"
            palette.buttonText: "#f4f7fa"
            onClicked: history.jumpToLatest()
        }
    }
}
