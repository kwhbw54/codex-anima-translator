pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Item {
    id: root

    required property var outgoing
    required property bool inputReady
    required property bool canMoveOverlay
    required property bool canSelectRegion
    required property bool gameDraft
    required property bool pasteAfterTranslation
    required property string statusMessage
    property bool positioning: false
    property bool insertWhenReady: false
    readonly property bool languageMenuOpen: targetLanguage.popup.visible

    objectName: "outgoingComposer"

    signal dismissed()
    signal insertRequested()
    signal moveRequested(int dx, int dy)
    signal regionSelectionRequested()

    function copyTranslation() {
        if (root.outgoing.copyTranslation(0, root.outgoing.translation.length))
            root.dismissed()
    }

    function submitShortcut() {
        if (outgoing.translation.length > 0) {
            if (gameDraft)
                root.insertRequested()
            else
                copyTranslation()
        } else if (draft.text.trim().length > 0) {
            insertWhenReady = gameDraft && pasteAfterTranslation
            if (!outgoing.busy)
                outgoing.translate(draft.text)
        }
    }

    Connections {
        target: root.outgoing

        function onChanged() {
            if (root.insertWhenReady && !root.outgoing.busy) {
                root.insertWhenReady = false
                if (root.outgoing.translation.length > 0)
                    root.insertRequested()
            }
        }
    }

    function togglePositioning() {
        positioning = !positioning
        if (positioning)
            positionButton.forceActiveFocus()
        else
            draft.forceActiveFocus()
    }

    Component.onCompleted: {
        if (inputReady)
            draft.forceActiveFocus()
    }

    Shortcut {
        sequences: [StandardKey.Cancel, "Ctrl+Shift+F8"]
        enabled: !root.positioning && !root.languageMenuOpen && !draft.inputMethodComposing
        onActivated: root.dismissed()
    }

    Shortcut {
        sequence: "F2"
        enabled: root.canMoveOverlay && !root.languageMenuOpen && !draft.inputMethodComposing
        onActivated: root.togglePositioning()
    }

    Shortcut {
        sequences: ["Ctrl+Return", "Ctrl+Enter"]
        enabled: root.inputReady && !root.positioning && !root.languageMenuOpen && !draft.inputMethodComposing
        autoRepeat: false
        onActivated: root.submitShortcut()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 4

        RowLayout {
            Label {
                text: qsTr("翻訳先")
                color: "#f4f7fa"
                style: Text.Outline
                styleColor: "#1b2430"
            }

            ComboBox {
                id: targetLanguage

                objectName: "outgoingTargetLanguage"
                Layout.preferredHeight: 28
                Accessible.name: qsTr("送信用の翻訳先")
                model: root.outgoing.targetLanguages
                currentIndex: root.outgoing.targetIndex
                enabled: root.inputReady && !root.outgoing.busy && !root.positioning && !draft.inputMethodComposing
                onActivated: function(index) {
                    root.insertWhenReady = false
                    root.outgoing.targetIndex = index
                    draft.forceActiveFocus()
                }
            }

            OverlayButton {
                id: positionButton

                visible: root.canMoveOverlay
                enabled: !draft.inputMethodComposing
                text: root.positioning ? qsTr("移動を終了") : qsTr("位置調整 (F2)")
                onClicked: root.togglePositioning()
                onActiveFocusChanged: {
                    if (!activeFocus)
                        root.positioning = false
                }

                Keys.enabled: root.positioning
                Keys.onLeftPressed: root.moveRequested(-16, 0)
                Keys.onRightPressed: root.moveRequested(16, 0)
                Keys.onUpPressed: root.moveRequested(0, -16)
                Keys.onDownPressed: root.moveRequested(0, 16)
                Keys.onReturnPressed: root.togglePositioning()
                Keys.onEnterPressed: root.togglePositioning()
                Keys.onEscapePressed: root.togglePositioning()
            }
        }

        TextField {
            id: draft

            objectName: "outgoingDraft"
            Layout.fillWidth: true
            placeholderText: qsTr("日本語のメッセージを入力")
            color: "#f4f7fa"
            placeholderTextColor: "#d4dce8"
            maximumLength: root.outgoing.maximumLength
            readOnly: !root.inputReady || root.outgoing.busy
            selectByMouse: true
            background: Rectangle {
                color: "#65233142"
                border.color: draft.activeFocus ? "#b6e0ff" : "#809bb0c5"
                radius: 3
            }
            onTextChanged: {
                root.insertWhenReady = false
                root.outgoing.clear()
            }
            onAccepted: {
                if (translateButton.enabled)
                    root.outgoing.translate(draft.text)
            }
        }

        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth

            TextArea {
                id: preview

                objectName: "outgoingPreview"
                text: root.outgoing.translation
                textFormat: TextEdit.PlainText
                placeholderText: qsTr("訳文のプレビュー")
                color: "#f4f7fa"
                placeholderTextColor: "#d4dce8"
                wrapMode: TextEdit.Wrap
                readOnly: true
                selectByMouse: true
                Keys.onPressed: function(event) {
                    if (event.matches(StandardKey.Copy))
                        event.accepted = root.outgoing.copyTranslation(selectionStart, selectionEnd)
                }
                background: Rectangle {
                    color: "#55233142"
                    border.color: "#809bb0c5"
                    radius: 3
                }
            }
        }

        Label {
            Layout.fillWidth: true
            visible: text.length > 0
            text: root.positioning ? qsTr("矢印キーで移動、Enterで入力に戻る")
                : !root.inputReady ? qsTr("入力欄を開き直してください。")
                : root.outgoing.busy ? qsTr("翻訳中…")
                : root.outgoing.errorMessage.length > 0 ? root.outgoing.errorMessage
                : root.statusMessage.length > 0 ? root.statusMessage
                : root.gameDraft ? qsTr("Ctrl+Enter でゲームの入力欄に貼り付け") : ""
            color: "#f4f7fa"
            style: Text.Outline
            styleColor: "#1b2430"
            wrapMode: Text.Wrap
        }

        RowLayout {
            Layout.fillWidth: true

            OverlayButton {
                objectName: "selectScreenRegion"
                visible: root.canSelectRegion
                text: qsTr("範囲選択")
                enabled: root.inputReady && !root.outgoing.busy && !root.positioning && !draft.inputMethodComposing
                onClicked: root.regionSelectionRequested()
            }
            OverlayButton {
                id: translateButton

                objectName: "translateOutgoing"
                text: qsTr("翻訳する")
                enabled: root.inputReady && !root.outgoing.busy && !draft.inputMethodComposing
                         && draft.text.trim().length > 0
                onClicked: root.outgoing.translate(draft.text)
            }
            Item {
                Layout.fillWidth: true
            }
            OverlayButton {
                id: copyButton

                objectName: "copyOutgoingTranslation"
                text: qsTr("コピーして閉じる")
                enabled: preview.text.length > 0
                ToolTip.visible: hovered
                ToolTip.text: qsTr("訳文をクリップボードにコピー")
                onClicked: root.copyTranslation()
            }
            OverlayButton {
                text: qsTr("閉じる")
                onClicked: root.dismissed()
            }
        }
    }
}
