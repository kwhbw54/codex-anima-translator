pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ApplicationWindow {
    id: root
    objectName: "openAiConnectionWindow"

    required property var connection

    title: qsTr("CACT · ChatGPT連携")
    width: 500
    height: root.connection.chatGptOnly ? 445 : 370
    minimumWidth: 440
    minimumHeight: root.connection.chatGptOnly ? 420 : 350
    flags: Qt.Dialog | Qt.WindowTitleHint | Qt.WindowCloseButtonHint
    onClosing: apiKey.clear()

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 20
        spacing: 12

        Label {
            Layout.fillWidth: true
            text: root.connection.chatGptOnly
                ? qsTr("定型ルールで訳せない新着の公開チャットは、本文をChatGPTへ送って翻訳します。連携したアカウントのプランの利用枠を使います。")
                : qsTr("Ollamaの停止中など、ローカルで訳せない新着の公開チャットは本文をOpenAIへ送ります。ChatGPTで連携すると、プランの利用枠を使います。")
            wrapMode: Text.Wrap
        }

        RowLayout {
            Layout.fillWidth: true
            visible: root.connection.chatGptOnly && root.connection.accountNames.length > 1 && !root.connection.signingIn

            Label { text: qsTr("連携先") }
            ComboBox {
                objectName: "chatGptAccountPicker"
                Accessible.name: qsTr("登録済みのアカウントで再認証")
                Layout.fillWidth: true
                enabled: !root.connection.busy && !root.connection.testingTranslation
                model: root.connection.accountNames
                currentIndex: root.connection.activeAccountIndex
                onActivated: index => root.connection.signInSavedAccount(index)
            }
        }

        Flow {
            Layout.fillWidth: true
            Layout.preferredHeight: implicitHeight
            spacing: 6
            visible: !root.connection.signingIn

            Button {
                objectName: "continueWithChatGpt"
                text: qsTr("ChatGPTで続ける")
                enabled: !root.connection.busy && root.connection.canRemember && !root.connection.testingTranslation
                onClicked: root.connection.signIn()
            }
            Button {
                objectName: "addChatGptAccount"
                text: qsTr("別のアカウントで連携")
                visible: root.connection.chatGptOnly
                enabled: !root.connection.busy && root.connection.canRemember && !root.connection.testingTranslation
                onClicked: root.connection.signInAnotherAccount()
            }
            Button {
                text: root.connection.chatGptOnly ? qsTr("利用状況") : qsTr("ChatGPTの利用状況")
                onClicked: root.connection.openUsagePage()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: root.connection.signingIn

            Button {
                objectName: "copyChatGptSignInLink"
                text: qsTr("リンクをコピー")
                enabled: root.connection.signInLinkReady
                onClicked: root.connection.copySignInLink()
            }
            Button {
                objectName: "openChatGptSignInLink"
                text: qsTr("既定のブラウザーで開く")
                enabled: root.connection.signInLinkReady
                onClicked: root.connection.openSignInLink()
            }
            Button {
                text: qsTr("キャンセル")
                onClicked: root.connection.cancelSignIn()
            }
        }

        Label {
            Layout.fillWidth: true
            visible: root.connection.signInLinkReady
            text: qsTr("スマホに保存したパスキーを使うときは、PCのブラウザーに表示されたQRコードをスマホで読み取ります。")
            wrapMode: Text.Wrap
        }

        CheckBox {
            objectName: "privateChatTranslationSetting"
            visible: root.connection.chatGptOnly && !root.connection.signingIn
            text: qsTr("PT・ギルド・ささやきもChatGPTへ送って翻訳")
            checked: root.connection.privateChatTranslationEnabled
            onToggled: root.connection.privateChatTranslationEnabled = checked
        }

        RowLayout {
            Layout.fillWidth: true
            visible: !root.connection.signingIn && root.connection.modelNames.length > 0

            Label { text: qsTr("翻訳モデル") }

            ComboBox {
                objectName: "chatGptModelPicker"
                Accessible.name: qsTr("翻訳モデル")
                Layout.fillWidth: true
                Layout.minimumWidth: 120
                model: root.connection.modelNames
                currentIndex: root.connection.selectedModelIndex
                enabled: !root.connection.busy && !root.connection.testingTranslation
                onActivated: index => root.connection.selectModel(index)
            }

            Button {
                objectName: "testChatGptTranslation"
                text: qsTr("接続テスト")
                enabled: root.connection.connected && !root.connection.busy && !root.connection.testingTranslation
                onClicked: root.connection.testTranslation()
            }
        }

        Label {
            Layout.fillWidth: true
            visible: !root.connection.chatGptOnly && !root.connection.signingIn
            text: qsTr("APIキーで連携する場合")
        }

        RowLayout {
            Layout.fillWidth: true
            visible: !root.connection.chatGptOnly && !root.connection.signingIn

            TextField {
                id: apiKey
                objectName: "openAiApiKey"
                Layout.fillWidth: true
                placeholderText: qsTr("OpenAI APIキー")
                Accessible.name: placeholderText
                echoMode: TextInput.Password
                inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                maximumLength: 2048
                enabled: !root.connection.busy
                onAccepted: {
                    if (applyKey.enabled)
                        applyKey.clicked()
                }
            }
            Button {
                objectName: "openOpenAiKeysPage"
                text: qsTr("キー発行ページ")
                onClicked: root.connection.openKeyPage()
            }
        }

        CheckBox {
            id: remember
            text: qsTr("次回も使うためキーチェーンに保存")
            visible: !root.connection.chatGptOnly && !root.connection.signingIn
            checked: root.connection.canRemember
            enabled: root.connection.canRemember && !root.connection.busy
        }

        Label {
            Layout.fillWidth: true
            text: root.connection.status
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            visible: text.length > 0
        }

        Item { Layout.fillHeight: true }

        RowLayout {
            Layout.alignment: Qt.AlignRight

            Button {
                id: applyKey
                objectName: "applyOpenAiApiKey"
                text: qsTr("APIキーで連携")
                visible: !root.connection.chatGptOnly && !root.connection.signingIn
                enabled: !root.connection.busy && apiKey.text.trim().length > 0
                onClicked: {
                    root.connection.useApiKey(apiKey.text, remember.checked)
                    apiKey.clear()
                }
            }
            Button {
                text: qsTr("閉じる")
                onClicked: root.close()
            }
        }
    }
}
