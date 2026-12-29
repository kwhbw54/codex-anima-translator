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
    readonly property bool hasTranslationLine: !translationFailed && !originalOnly
        && (translationPending || translation.length > 0)
    readonly property bool compactGloss: translation.endsWith("）")
        && translation.startsWith(message.trim().replace(/^\/all\s+/i, "") + "（")
    readonly property bool inlineTranslation: hasTranslationLine && !translationPending
        && (!preferences.showOriginal || compactGloss)
    readonly property string displaySender: sender.length > 0 ? sender : qsTr("発言者不明")
    readonly property string translationText: translationPending ? qsTr("翻訳中") : translation
    readonly property color outlineColor: "#10171f"
    readonly property int captionSize: Math.max(8, preferences.originalFontSize - 2)

    height: lines.implicitHeight + 4

    OverlayBackground {
        objectName: "chatRowBackground"
        preferences: root.preferences
        forMessage: true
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
            id: chatLine
            width: lines.width
            spacing: 4

            Text {
                objectName: "chatChannelText"
                text: qsTr("[%1]").arg(root.channelStyle.chatLabel)
                textFormat: Text.PlainText
                style: Text.Outline
                styleColor: root.outlineColor
                color: root.channelStyle.color
                font {
                    family: root.preferences.effectiveFontFamily
                    pixelSize: root.captionSize
                    bold: true
                }

                Layout.alignment: Qt.AlignBaseline
            }

            Text {
                objectName: "chatSenderText"
                text: qsTr("[%1]").arg(root.displaySender)
                textFormat: Text.PlainText
                elide: Text.ElideRight
                style: Text.Outline
                styleColor: root.outlineColor
                color: "#d4dce8"
                font.family: root.preferences.effectiveFontFamily
                font.pixelSize: root.captionSize

                Layout.alignment: Qt.AlignBaseline
                Layout.maximumWidth: Math.floor(chatLine.width / 3)
            }

            Text {
                objectName: "primaryChatText"
                text: root.inlineTranslation ? root.translationText : root.message
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                style: Text.Outline
                styleColor: root.outlineColor
                color: root.inlineTranslation ? root.preferences.translationColor : root.preferences.originalColor
                font.family: root.preferences.effectiveFontFamily
                font.pixelSize: root.inlineTranslation
                    ? root.preferences.translationFontSize : root.preferences.originalFontSize

                Layout.alignment: Qt.AlignBaseline
                Layout.fillWidth: true
            }
        }

        Text {
            objectName: "translatedChatText"
            width: lines.width
            text: root.translationPending ? root.translationText : qsTr("訳 · %1").arg(root.translationText)
            visible: root.hasTranslationLine && !root.inlineTranslation
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            style: Text.Outline
            styleColor: root.outlineColor
            color: root.preferences.translationColor
            font.family: root.preferences.effectiveFontFamily
            font.pixelSize: root.preferences.translationFontSize
        }
    }
}
