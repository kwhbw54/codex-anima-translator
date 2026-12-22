pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

GroupBox {
    id: root
    required property var profile
    title: qsTr("送信用の話し方 · %1").arg(profile?.serviceName ?? "")

    function restoreForm() {
        tone.currentIndex = profile.tone
        voice.currentIndex = profile.voice
        notes.text = profile.notes
        feedback.text = profile.warning
    }

    Component.onCompleted: restoreForm()
    Connections {
        target: root.profile
        function onChanged() { root.restoreForm() }
    }

    ColumnLayout {
        width: parent.width
        spacing: 8

        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: qsTr("自分が送る文だけに使います。設定はAIごとに保存され、翻訳のたびに表示中のAIへ伝わります。")
        }
        GridLayout {
            columns: 2
            Layout.fillWidth: true
            Label { text: qsTr("雰囲気") }
            ComboBox {
                id: tone
                objectName: "outgoingTone"
                Accessible.name: qsTr("雰囲気")
                Layout.fillWidth: true
                model: root.profile?.tones ?? []
            }
            Label { text: qsTr("話し方") }
            ComboBox {
                id: voice
                objectName: "outgoingVoice"
                Accessible.name: qsTr("話し方")
                Layout.fillWidth: true
                model: root.profile?.voices ?? []
            }
        }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: voice.currentIndex === 4
                ? qsTr("使いたい一人称や代名詞を下に指定できます。未指定なら中性的に訳し、性別のラベルはAIに送りません。")
                : qsTr("追加の指定（任意）")
        }
        ScrollView {
            Layout.fillWidth: true
            Layout.preferredHeight: 82
            contentWidth: availableWidth
            TextArea {
                id: notes
                objectName: "outgoingStyleNotes"
                Accessible.name: qsTr("追加の指定")
                wrapMode: TextEdit.Wrap
                textFormat: TextEdit.PlainText
                placeholderText: qsTr("例：仲のいいPT仲間に話す感じで。略語はOK。絵文字は使わない。")
                selectByMouse: true
            }
        }
        RowLayout {
            Button {
                objectName: "applyOutgoingStyle"
                text: qsTr("保存して適用")
                enabled: notes.length <= (root.profile?.noteLimit ?? 0)
                onClicked: {
                    const error = root.profile.save(tone.currentIndex, voice.currentIndex, notes.text)
                    feedback.text = error || qsTr("保存しました。次の送信用翻訳から反映します。")
                }
            }
            Button {
                objectName: "resetOutgoingStyle"
                text: qsTr("初期値に戻す")
                onClicked: {
                    tone.currentIndex = 0
                    voice.currentIndex = 0
                    notes.clear()
                    feedback.text = qsTr("「保存して適用」で初期値に戻ります。")
                }
            }
            Item { Layout.fillWidth: true }
            Label { text: notes.length + " / " + (root.profile?.noteLimit ?? 0) }
        }
        Label {
            id: feedback
            objectName: "outgoingStyleFeedback"
            visible: text.length > 0
            Layout.fillWidth: true
            wrapMode: Text.Wrap
        }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.WrapAnywhere
            textFormat: Text.PlainText
            text: root.profile?.path ? qsTr("保存先：%1").arg(root.profile.path) : qsTr("この起動中のみ有効です。")
        }
        Button {
            visible: !!root.profile?.path
            text: qsTr("ファイルを再読込")
            onClicked: root.profile.reload()
        }
    }
}
