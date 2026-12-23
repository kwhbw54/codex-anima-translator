pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ColumnLayout {
    id: root
    required property var local
    required property bool supportsPartyTranslation
    signal disabled()
    spacing: 10

    readonly property bool applied: local.active && engine.currentIndex === local.engine
        && modelId.text.trim() === local.model && Number(port.text) === local.port

    function resetForm() {
        engine.currentIndex = local.engine
        modelId.text = local.model
        port.text = String(local.port)
    }

    Label {
        Layout.fillWidth: true
        text: qsTr("新着の公開チャットと送信用の下書きをこのPCで翻訳します。サーバー停止時は原文を残し、クラウドには送りません。")
        wrapMode: Text.Wrap
    }
    CheckBox {
        objectName: "localPartyTranslationSetting"
        visible: root.supportsPartyTranslation && root.local.active
        enabled: root.applied
        text: qsTr("PTチャットもこのPCで翻訳")
        checked: root.local.translateParty
        onToggled: root.local.translateParty = checked
    }
    GridLayout {
        Layout.fillWidth: true
        enabled: !root.local.testing
        columns: 2
        columnSpacing: 12
        rowSpacing: 8
        Label { text: qsTr("推論エンジン") }
        ComboBox {
            id: engine
            objectName: "localEngine"
            Accessible.name: qsTr("推論エンジン")
            Layout.fillWidth: true
            model: ["llama.cpp", "Strata", "Ollama"]
            currentIndex: root.local.engine
            onActivated: index => {
                modelId.text = ["hy-mt3", "strata", "qwen2.5:1.5b"][index]
                port.text = ["18080", "8080", "11434"][index]
            }
        }
        Label { text: qsTr("モデル名") }
        TextField {
            id: modelId
            objectName: "localModelId"
            Accessible.name: qsTr("モデル名")
            Layout.fillWidth: true
            text: root.local.model
            maximumLength: 128
            selectByMouse: true
        }
        Label { text: qsTr("接続先") }
        RowLayout {
            Label { text: "127.0.0.1 :" }
            TextField {
                id: port
                objectName: "localPort"
                Accessible.name: qsTr("ポート番号")
                text: String(root.local.port)
                Layout.preferredWidth: 96
                validator: IntValidator { bottom: 1; top: 65535; locale: "C" }
                maximumLength: 5
                inputMethodHints: Qt.ImhDigitsOnly
            }
        }
    }
    Label {
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        text: engine.currentIndex === 0
            ? qsTr("llama-server を別途起動し、モデルの別名とポートを合わせてください。推奨は Hy-MT3 1.8B、CPU 2スレッドです。")
            : engine.currentIndex === 1
            ? qsTr("Strata の配信画面でローカルAPIを有効にし、表示されたポートとモデル名を指定してください。負荷はStrata側で調整します。")
            : qsTr("インストール済みのローカルモデルを指定してください。例  qwen2.5:1.5b ／ qwen2.5:3b。CPU 2スレッド、GPU 0層を要求します。")
    }
    Label {
        Layout.fillWidth: true
        visible: text.length > 0
        text: root.local.status
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        maximumLineCount: 3
        elide: Text.ElideRight
    }
    Item { Layout.fillHeight: true }
    RowLayout {
        Layout.fillWidth: true
        enabled: !root.local.testing
        Button {
            objectName: "disableLocalModel"
            visible: root.local.active
            text: qsTr("通常モードに戻す")
            onClicked: {
                root.local.disable()
                root.disabled()
            }
        }
        Item { Layout.fillWidth: true }
        Button {
            objectName: "testLocalModel"
            text: qsTr("接続テスト")
            enabled: root.applied
            onClicked: root.local.testTranslation()
        }
        Button {
            objectName: "applyLocalModel"
            text: root.local.active ? qsTr("設定を適用") : qsTr("ローカル専用に切替")
            enabled: !root.applied && port.acceptableInput && modelId.text.trim().length > 0
            onClicked: root.local.use(engine.currentIndex, modelId.text, Number(port.text))
        }
    }
}
