pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ApplicationWindow {
    id: root

    required property var windowManager
    required property var task
    property string composerStatus: ""
    property string capturedText: ""
    readonly property bool localSlang: task.hasSlang(input.text)
    readonly property var reader: root.windowManager.screenReader
    objectName: "friendChatWindow"
    title: qsTr("CACT · フレンドの個人チャット")
    width: 484
    height: 482
    minimumWidth: 370
    minimumHeight: 410
    flags: Qt.Window | Qt.WindowStaysOnTopHint

    onCapturedTextChanged: {
        if (capturedText.length) {
            input.text = capturedText
            capturedText = ""
        }
    }
    Connections {
        target: root.task
        function onPreviewReady(text) { root.capturedText = text }
        function onDestinationChanged() { confirm.close() }
    }

    Shortcut { sequence: "Escape"; enabled: !confirm.visible; onActivated: root.close() }

    Dialog {
        id: confirm
        objectName: "friendCloudReview"
        property string destination: ""
        property string body: ""
        anchors.centerIn: parent
        modal: true
        width: parent.width - 32
        title: qsTr("この1件を %1 に送信しますか？").arg(destination)
        onClosed: {
            destination = ""
            body = ""
        }
        contentItem: ColumnLayout {
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: qsTr("送信する本文です。相手の名前やほかの会話が入っていないか確認してください。")
            }
            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: 128
                TextArea {
                    text: confirm.body
                    textFormat: Text.PlainText
                    readOnly: true
                    wrapMode: TextEdit.Wrap
                }
            }
            RowLayout {
                Button {
                    text: qsTr("戻る")
                    onClicked: confirm.reject()
                }
                Button {
                    objectName: "sendFriendOnce"
                    text: qsTr("この1件を送って翻訳")
                    onClicked: {
                        if (root.task.external && input.text.trim() === confirm.body)
                            root.task.translateReviewed(confirm.body, confirm.destination)
                        confirm.accept()
                    }
                }
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 8
        RowLayout {
            Label {
                Layout.fillWidth: true
                font.bold: true
                text: qsTr("相手の発言")
            }
            Button {
                objectName: "readFriendRegion"
                text: qsTr("本文の範囲を選ぶ")
                visible: !!root.reader || root.windowManager.canSelectRegion
                enabled: !root.task.busy
                onClicked: {
                    root.composerStatus = ""
                    root.task.clear()
                    if (root.reader) {
                        root.reader.selectArea(root, false, true)
                        if (!root.composerStatus.length)
                            root.composerStatus = root.reader.status
                    } else {
                        root.windowManager.selectFriendArea()
                    }
                }
            }
        }
        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 60
            TextArea {
                id: input
                objectName: "friendOriginal"
                placeholderText: qsTr("フレンドの小窓から本文だけを貼り付けます。")
                wrapMode: TextEdit.Wrap
                textFormat: Text.PlainText
                selectByMouse: true
                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
                onTextChanged: {
                    root.composerStatus = ""
                    root.task.clear()
                }
            }
        }
        Label {
            Layout.fillWidth: true
            text: root.localSlang ? qsTr("この PC の辞書だけで訳します。送信も履歴保存もしません。")
                  : root.task.external
                  ? qsTr("送信前に毎回確認します。CACT のチャット履歴には保存しません。")
                  : qsTr("この PC で翻訳します。クラウドへの自動切り替えと履歴保存はありません。")
            wrapMode: Text.Wrap
        }
        RowLayout {
            Button {
                objectName: "translateFriendMessage"
                text: root.localSlang ? qsTr("辞書で翻訳")
                     : root.task.external ? qsTr("%1 への送信を確認").arg(root.task.destination)
                                         : qsTr("%1 で翻訳").arg(root.task.destination)
                enabled: input.text.trim().length > 0 && !root.task.busy
                onClicked: {
                    if (root.task.external && !root.localSlang) {
                        confirm.destination = root.task.destination
                        confirm.body = input.text.trim()
                        confirm.open()
                    } else {
                        root.task.translateReviewed(input.text, "")
                    }
                }
            }
            Button {
                text: qsTr("消去")
                onClicked: {
                    input.clear()
                    root.task.clear()
                }
            }
        }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            text: root.composerStatus || root.task.status || qsTr("日本語訳")
        }
        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 60
            TextArea {
                objectName: "friendResult"
                text: root.task.translation
                textFormat: Text.PlainText
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.Wrap
            }
        }
        Button {
            Layout.alignment: Qt.AlignRight
            text: qsTr("消去して閉じる")
            onClicked: root.close()
        }
    }
}
