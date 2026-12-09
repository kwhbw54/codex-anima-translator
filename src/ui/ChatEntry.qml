pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

Item {
    id: root

    required property string sender
    required property string message
    required property string translation
    required property bool translationPending
    required property bool translationFailed
    required property bool originalOnly
    required property int channel
    required property var preferences
    readonly property var channelStyle: preferences.channels[channel]
    readonly property color outlineColor: "#10171f"
    readonly property int captionSize: Math.max(8, preferences.originalFontSize - 2)

    height: lines.implicitHeight + 4

    Rectangle {
        objectName: "chatRowBackground"
        anchors.fill: parent
        visible: root.preferences.messageBackground
        color: "#bf223140"
        radius: 3
    }

    Column {
        id: lines
        spacing: 1

        anchors {
            left: parent.left
            right: parent.right
            top: parent.top
            margins: 2
        }

        RowLayout {
            width: lines.width
            spacing: 5

            Text {
                text: qsTr("[%1]").arg(root.channelStyle.label)
                textFormat: Text.PlainText
                style: Text.Outline
                styleColor: root.outlineColor
                color: root.channelStyle.color
                font {
                    family: root.preferences.effectiveFontFamily
                    pixelSize: root.captionSize
                    bold: true
                }
            }

            Text {
                text: root.sender.length > 0 ? root.sender : qsTr("発言者不明")
                textFormat: Text.PlainText
                elide: Text.ElideRight
                style: Text.Outline
                styleColor: root.outlineColor
                color: "#d4dce8"
                font.family: root.preferences.effectiveFontFamily
                font.pixelSize: root.captionSize

                Layout.fillWidth: true
            }
        }

        Text {
            objectName: "originalChatText"
            width: lines.width
            text: root.message
            visible: root.preferences.showOriginal || root.translationFailed || root.originalOnly
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            style: Text.Outline
            styleColor: root.outlineColor
            color: root.preferences.originalColor
            font.family: root.preferences.effectiveFontFamily
            font.pixelSize: root.preferences.originalFontSize
        }

        Text {
            objectName: "translatedChatText"
            width: lines.width
            text: {
                if (root.translationPending)
                    return qsTr("翻訳中")
                if (root.translationFailed)
                    return qsTr("翻訳できませんでした")
                return root.translation.length > 0 ? qsTr("訳 · %1").arg(root.translation) : ""
            }
            visible: text.length > 0
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            style: Text.Outline
            styleColor: root.outlineColor
            color: root.translationFailed ? "#ffcc74" : root.preferences.translationColor
            font.family: root.preferences.effectiveFontFamily
            font.pixelSize: root.preferences.translationFontSize
        }
    }
}
