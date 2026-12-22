pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Window {
    id: root

    required property var windowManager
    required property var preferences
    required property var task
    readonly property bool alwaysOnTop: preferences.alwaysOnTop
    readonly property color outlineColor: "#10171f"

    objectName: "regionResult"
    title: qsTr("CACT · 範囲の翻訳")
    height: Math.ceil(topBar.implicitHeight + 16 + Math.min(resultBody.implicitHeight, 220))
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.BypassWindowManagerHint | Qt.WindowDoesNotAcceptFocus
           | (alwaysOnTop ? Qt.WindowStaysOnTopHint : 0)
    color: Qt.rgba(23 / 255, 33 / 255, 44 / 255, preferences.backgroundOpacity)

    Rectangle {
        anchors.fill: parent
        visible: root.preferences.messageBackground
        color: "#bf223140"
        radius: 3
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 6

        RowLayout {
            id: topBar

            Layout.fillWidth: true

            Text {
                Layout.fillWidth: true
                text: qsTr("範囲の翻訳")
                color: root.preferences.originalColor
                font.family: root.preferences.effectiveFontFamily
                font.pixelSize: root.preferences.originalFontSize
                style: Text.Outline
                styleColor: root.outlineColor
            }

            OverlayButton {
                objectName: "closeRegionResult"
                text: qsTr("閉じる")
                onClicked: root.windowManager.closeRegionResult()
            }
        }

        ScrollView {
            id: resultScroll

            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth

            Column {
                id: resultBody

                width: resultScroll.availableWidth
                spacing: 4

                Text {
                    objectName: "regionStatus"
                    width: parent.width
                    visible: text.length > 0
                    text: root.task.status
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: root.preferences.originalColor
                    font.family: root.preferences.effectiveFontFamily
                    font.pixelSize: root.preferences.originalFontSize
                    style: Text.Outline
                    styleColor: root.outlineColor
                }

                Text {
                    objectName: "regionOriginal"
                    width: parent.width
                    visible: text.length > 0 && (root.preferences.showOriginal || root.task.translation.length === 0)
                    text: root.task.original
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: root.preferences.originalColor
                    font.family: root.preferences.effectiveFontFamily
                    font.pixelSize: root.preferences.originalFontSize
                    style: Text.Outline
                    styleColor: root.outlineColor
                }

                Text {
                    objectName: "regionJapanese"
                    width: parent.width
                    visible: text.length > 0
                    text: root.task.translation
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: root.preferences.translationColor
                    font.family: root.preferences.effectiveFontFamily
                    font.pixelSize: root.preferences.translationFontSize
                    style: Text.Outline
                    styleColor: root.outlineColor
                }
            }
        }
    }
}
