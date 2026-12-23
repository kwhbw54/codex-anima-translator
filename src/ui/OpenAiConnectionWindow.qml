pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ApplicationWindow {
    id: root
    objectName: "openAiConnectionWindow"

    required property var connection

    readonly property bool geminiForm: services.currentIndex === 1
    readonly property bool localForm: services.currentIndex === 2
    readonly property int selectedTab: connection.localModel.active ? 2 : (connection.geminiSelected ? 1 : 0)
    property bool showTabHint: false
    readonly property bool showKey: !root.connection.signingIn && (root.geminiForm || !root.connection.chatGptOnly)
    title: qsTr("CACT · 翻訳サービス連携")
    width: 540
    height: 530
    minimumWidth: 440
    minimumHeight: 455
    flags: Qt.Dialog | Qt.WindowTitleHint | Qt.WindowCloseButtonHint
    onClosing: {
        apiKey.clear()
        services.currentIndex = root.selectedTab
        localPanel.resetForm()
    }

    Connections {
        target: root.connection
        function onChanged() { root.showTabHint = false }
        function onGeminiSelectedChanged(selected) {
            if (!root.connection.localModel.active)
                services.currentIndex = selected ? 1 : 0
        }
    }

    TabBar {
        id: services
        objectName: "translationServiceTabs"
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: 20
        enabled: !root.connection.busy && !root.connection.testingTranslation
        currentIndex: root.selectedTab
        onCurrentIndexChanged: {
            root.showTabHint = true
            if (apiKey) apiKey.clear()
            if (remember) remember.checked = currentIndex === 0 && root.connection.canRemember
        }
        TabButton {
            text: root.connection.chatGptOnly ? "ChatGPT" : "ChatGPT / OpenAI"
            enabled: !root.connection.localModel.active
        }
        TabButton {
            objectName: "geminiTab"
            text: "Gemini API"
            enabled: !root.connection.localModel.active
        }
        TabButton { objectName: "localModelTab"; text: qsTr("ローカルLLM") }
    }

    LocalModelPanel {
        id: localPanel
        visible: root.localForm
        enabled: !root.connection.busy && !root.connection.testingTranslation
        anchors.fill: parent
        anchors.margins: 20
        anchors.topMargin: services.y + services.height + 10
        local: root.connection.localModel
        supportsPartyTranslation: root.connection.chatGptOnly
        onDisabled: services.currentIndex = root.selectedTab
    }

    ColumnLayout {
        visible: !root.localForm
        anchors.fill: parent
        anchors.margins: 20
        anchors.topMargin: services.y + services.height + 10
        spacing: root.geminiForm ? 6 : 10

        Label {
            Layout.fillWidth: true
            text: root.geminiForm && root.connection.geminiFallback
                ? qsTr("Ollamaが無効・停止中のときや翻訳に失敗したときは、公開チャットの本文をGoogleに送ります。依頼した下書きは直接Googleに送ります。APIは有料の場合があります。")
                : root.geminiForm
                ? qsTr("新着の公開チャットと、翻訳を依頼した下書きの本文をGoogleに送ります。APIの利用料が発生する場合があります。")
                : root.connection.chatGptOnly
                ? qsTr("定型ルールで訳せない新着の公開チャットは、本文をChatGPTへ送って翻訳します。連携したアカウントのプランの利用枠を使います。")
                : qsTr("Ollamaの停止中など、ローカルで訳せない新着の公開チャットは本文をOpenAIへ送ります。ChatGPTで連携すると、プランの利用枠を使います。")
            wrapMode: Text.Wrap
        }

        RowLayout {
            visible: root.geminiForm
            Layout.fillWidth: true
            Label { text: qsTr("Google AI Studio"); visible: !keyPicker.visible }
            ComboBox {
                id: keyPicker
                objectName: "geminiKeyPicker"
                Accessible.name: qsTr("保存したGemini APIキーを選択")
                visible: root.connection.geminiStored && root.connection.canRemember
                enabled: !root.connection.busy && !root.connection.testingTranslation
                model: root.connection.geminiKeyNames
                currentIndex: root.connection.activeGeminiKeyIndex
                displayText: currentIndex < 0 ? qsTr("保存キーを選択") : currentText
                Layout.fillWidth: true
                onActivated: index => {
                    apiKey.clear()
                    root.connection.selectSavedGeminiKey(index)
                }
            }
            Item { Layout.fillWidth: true; visible: !keyPicker.visible }
            Button {
                objectName: "geminiUsage"
                text: qsTr("利用状況")
                onClicked: root.connection.openGeminiUsagePage()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: !root.geminiForm && root.connection.chatGptOnly && root.connection.accountNames.length > 1 && !root.connection.signingIn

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
            visible: !root.geminiForm && !root.connection.signingIn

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
            visible: !root.geminiForm && !root.connection.geminiSelected && root.connection.chatGptOnly && !root.connection.signingIn
            text: qsTr("PT・ギルド・ささやきもChatGPTへ送って翻訳")
            checked: root.connection.privateChatTranslationEnabled
            onToggled: root.connection.privateChatTranslationEnabled = checked
        }

        CheckBox {
            objectName: "geminiFallbackSetting"
            visible: root.geminiForm && root.connection.geminiSelected && !root.connection.chatGptOnly
            enabled: !root.connection.busy && root.connection.connected
            text: qsTr("公開チャットはOllamaを優先し、失敗時にGeminiで翻訳")
            checked: root.connection.geminiFallback
            onToggled: root.connection.geminiFallback = checked
        }

        CheckBox {
            objectName: "geminiPrivateChatTranslationSetting"
            visible: root.geminiForm && root.connection.geminiSelected && root.connection.chatGptOnly
            enabled: !root.connection.busy && (root.connection.connected || checked)
            text: qsTr("PT・ギルド・ささやきもGeminiへ送って翻訳")
            checked: root.connection.geminiPrivateChatEnabled
            onToggled: root.connection.geminiPrivateChatEnabled = checked
        }

        RowLayout {
            Layout.fillWidth: true
            visible: root.geminiForm === root.connection.geminiSelected && !root.connection.signingIn && root.connection.modelNames.length > 0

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
            visible: root.showKey
            text: root.geminiForm ? qsTr("新しいGemini APIキー") : qsTr("APIキーで連携する場合")
        }

        RowLayout {
            Layout.fillWidth: true
            visible: root.showKey

            TextField {
                id: apiKey
                objectName: root.geminiForm ? "geminiApiKey" : "openAiApiKey"
                Layout.fillWidth: true
                placeholderText: root.geminiForm ? qsTr("Gemini APIキー") : qsTr("OpenAI APIキー")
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
                onClicked: root.geminiForm ? root.connection.openGeminiKeyPage() : root.connection.openKeyPage()
            }
        }

        CheckBox {
            id: remember
            objectName: "rememberTranslationKey"
            text: qsTr("OSの保護機能で保存し、次回も使う")
            visible: root.showKey
            checked: !root.geminiForm && root.connection.canRemember
            enabled: root.connection.canRemember && !root.connection.busy
        }

        Label {
            Layout.fillWidth: true
            text: {
                if (!root.showTabHint || root.geminiForm === root.connection.geminiSelected)
                    return root.connection.status
                if (!root.connection.connected)
                    return ""
                return qsTr("現在の連携先は%1です。連携操作を完了すると切り替わります。").arg(root.connection.geminiSelected ? "Gemini" : "OpenAI")
            }
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            visible: text.length > 0
        }

        Item { Layout.fillHeight: true }

        RowLayout {
            Layout.alignment: Qt.AlignRight

            Button {
                objectName: "removeGeminiKey"
                text: root.connection.geminiSelected
                    ? root.connection.activeGeminiKeyIndex < 0 ? qsTr("連携解除") : qsTr("連携解除・キー削除")
                    : qsTr("保存キーを削除")
                visible: root.geminiForm && (root.connection.geminiSelected ||
                                              (root.connection.geminiStored && root.connection.canRemember))
                enabled: !root.connection.busy && !root.connection.testingTranslation
                onClicked: {
                    apiKey.clear()
                    root.connection.disconnectGemini()
                }
            }
            Button {
                id: applyKey
                readonly property bool useSaved: root.geminiForm && root.connection.geminiStored &&
                    root.connection.canRemember && !root.connection.geminiSelected && apiKey.text.trim().length === 0
                objectName: root.geminiForm ? "applyGeminiKey" : "applyOpenAiApiKey"
                text: useSaved ? qsTr("保存したキーを使用")
                    : root.geminiForm ? (remember.checked ? qsTr("保存して追加") : qsTr("Geminiを使用"))
                    : qsTr("APIキーで連携")
                visible: root.showKey
                enabled: !root.connection.busy && !root.connection.testingTranslation && (useSaved || apiKey.text.trim().length > 0)
                onClicked: {
                    if (useSaved)
                        root.connection.useSavedGeminiKey()
                    else if (root.geminiForm)
                        root.connection.useGeminiKey(apiKey.text, remember.checked)
                    else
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
