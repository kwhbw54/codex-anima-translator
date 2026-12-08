import QtQuick

Rectangle {
    id: root

    required property string sender
    required property string message
    required property string translation

    height: lines.implicitHeight + 20
    color: "#223140"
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
            width: lines.width
            text: root.sender
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: "#a4bcd0"
            font.pixelSize: 13
            font.bold: true
        }

        Text {
            objectName: "originalChatText"
            width: lines.width
            text: root.message
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: "#f4f7fa"
            font.pixelSize: 16
        }

        Text {
            width: lines.width
            text: root.translation
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: "#aee4d1"
            font.pixelSize: 15
        }
    }
}
