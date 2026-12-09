import QtQuick

Rectangle {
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

    height: lines.implicitHeight + 20
    color: Qt.rgba(34 / 255, 49 / 255, 64 / 255, preferences.backgroundOpacity)
    radius: 7

    Column {
        id: lines
        spacing: 4

        anchors {
            left: parent.left
            right: parent.right
            top: parent.top
            margins: 10
        }
        Text {
            objectName: "channelAndSender"
            width: lines.width
            text: qsTr("%1 · %2").arg(root.channelStyle.label).arg(root.sender)
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: root.channelStyle.color
            font {
                family: root.preferences.effectiveFontFamily
                pixelSize: Math.max(10, root.preferences.fontSize - 3)
                bold: true
            }
        }

        Text {
            objectName: "originalChatText"
            width: lines.width
            text: root.message
            visible: root.preferences.showOriginal || root.translationFailed || root.originalOnly
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: "#f4f7fa"
            font.family: root.preferences.effectiveFontFamily
            font.pixelSize: root.preferences.fontSize
        }

        Text {
            width: lines.width
            text: {
                if (root.translationPending)
                    return qsTr("翻訳中")
                if (root.translationFailed)
                    return qsTr("翻訳できませんでした")
                return root.translation
            }
            visible: text.length > 0
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: root.translationFailed ? "#ffcc74" : "#aee4d1"
            font.family: root.preferences.effectiveFontFamily
            font.pixelSize: root.preferences.fontSize
        }
    }
}
