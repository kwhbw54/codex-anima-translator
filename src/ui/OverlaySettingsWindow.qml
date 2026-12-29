pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts

ApplicationWindow {
    id: root

    required property var preferences
    required property var windowManager
    required property var outgoingStyle
    required property int windowNumber
    required property bool syntheticInput
    readonly property var fontOptions: [qsTr("システム既定")].concat(Qt.fontFamilies())

    title: qsTr("CACT · オーバーレイ %1 の設定").arg(windowNumber)
    width: 520
    height: 670
    minimumWidth: 460
    minimumHeight: 380
    flags: Qt.Window

    onClosing: function(event) {
        event.accepted = false
        root.showMinimized()
    }

    component ColorButton: Button {
        id: button
        required property color currentColor
        required property string dialogTitle

        signal colorSelected(color value)

        onClicked: {
            colorPicker.targetButton = button
            colorPicker.title = dialogTitle
            colorPicker.selectedColor = currentColor
            colorPicker.open()
        }
    }

    ColorDialog {
        id: colorPicker

        objectName: "overlayColorPicker"
        property ColorButton targetButton
        options: ColorDialog.DontUseNativeDialog
        onAccepted: {
            if (targetButton)
                targetButton.colorSelected(selectedColor)
        }
    }

    ScrollView {
        id: scroll
        anchors.fill: parent
        anchors.margins: 16
        contentWidth: availableWidth
        ScrollBar.vertical.policy: ScrollBar.AlwaysOn

        ColumnLayout {
            spacing: 12
            width: scroll.availableWidth

            Button {
                objectName: "moveOverlay"
                text: qsTr("ドラッグで移動")
                onClicked: root.windowManager.beginMove(root.windowNumber)
            }

            Button {
                objectName: "openOutgoingFromSettings"
                text: qsTr("送信用翻訳を開く")
                visible: root.windowManager.canTranslateOutgoing && !root.windowManager.hasOverlayControls
                onClicked: root.windowManager.toggleComposer(root.windowNumber)
            }

            Button {
                objectName: "openAiConnectionSettings"
                text: qsTr("翻訳サービス連携")
                visible: root.windowManager.canConfigureOpenAi
                onClicked: root.windowManager.showOpenAiConnection()
            }

            Button {
                objectName: "openFriendChat"
                text: qsTr("フレンドの個人チャットを翻訳")
                visible: root.windowManager.canTranslateOutgoing
                onClicked: root.windowManager.showFriendChat()
            }

            Button {
                id: editStyle
                objectName: "editOutgoingStyle"
                visible: !!root.outgoingStyle
                checkable: true
                text: checked ? qsTr("送信用の話し方を閉じる") : qsTr("送信用の話し方")
            }

            Loader {
                Layout.fillWidth: true
                active: editStyle.checked && !!root.outgoingStyle
                visible: active
                sourceComponent: OutgoingStylePanel { profile: root.outgoingStyle }
            }

            Label {
                Layout.fillWidth: true
                visible: text.length > 0
                text: root.windowManager.receiveStatus
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }

            Loader {
                Layout.fillWidth: true
                active: !!root.windowManager.screenReader
                visible: active
                sourceComponent: ColumnLayout {
                    id: ocr
                    readonly property var reader: root.windowManager.screenReader
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        text: qsTr("一般は［一般］の行を自動翻訳します。告知は読み取った後に本文を確認できます。クラウド利用時は翻訳する本文を送信します。")
                    }
                    RowLayout {
                        Button {
                            objectName: "selectGeneralArea"
                            text: ocr.reader.reading ? qsTr("一般の読み取りを停止") : qsTr("一般の範囲を選ぶ")
                            onClicked: ocr.reader.reading ? ocr.reader.stop() : ocr.reader.selectArea(root, true)
                        }
                        Button {
                            objectName: "selectNoticeArea"
                            text: qsTr("運営告知の範囲を選ぶ")
                            onClicked: ocr.reader.selectArea(root, false)
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: text.length > 0
                        text: ocr.reader.status
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                    }
                    ScrollView {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 98
                        visible: ocr.reader.preview.length > 0
                        TextArea {
                            id: notice
                            objectName: "noticePreview"
                            text: ocr.reader.preview
                            textFormat: Text.PlainText
                            wrapMode: TextEdit.Wrap
                            selectByMouse: true
                        }
                    }
                    RowLayout {
                        visible: ocr.reader.preview.length > 0
                        Button {
                            text: qsTr("この本文を翻訳")
                            enabled: notice.text.trim().length > 0
                            onClicked: ocr.reader.translateNotice(notice.text)
                        }
                        Button {
                            text: qsTr("破棄")
                            onClicked: ocr.reader.discardPreview()
                        }
                    }
                }
            }

            CheckBox {
                objectName: "historyModeSetting"
                text: qsTr("履歴モード")
                checked: root.preferences.historyMode
                onToggled: root.preferences.historyMode = checked
            }

            CheckBox {
                objectName: "editOverlay"
                text: qsTr("オーバーレイの位置・サイズを編集")
                checked: root.preferences.editing
                onToggled: root.preferences.editing = checked
            }
            Label {
                visible: root.preferences.editing
                text: qsTr("オーバーレイの上下に移動とサイズ変更の操作部が表示されます。設定を最小化すると通常表示に戻ります。")
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }

            RowLayout {
                Button {
                    objectName: "openOverlayWindow"
                    text: qsTr("オーバーレイを追加")
                    onClicked: root.windowManager.addOverlay()
                }
                Button {
                    objectName: "appendSyntheticSample"
                    text: qsTr("合成メッセージを追加")
                    visible: root.syntheticInput
                    onClicked: root.windowManager.addSample()
                }
            }

            GroupBox {
                title: qsTr("チャンネル（表示・翻訳）")
                Layout.fillWidth: true

                GridLayout {
                    anchors.fill: parent
                    columns: 2
                    columnSpacing: 12
                    rowSpacing: 4

                    Label {
                        Layout.columnSpan: 2
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        text: qsTr("どれか1つの画面でオンにすると翻訳します。クラウド利用時はPT・ギルド・ささやき・個別チャットの本文も送信対象です。")
                    }
                    Repeater {
                        objectName: "channelRows"
                        model: root.preferences.channels

                        delegate: RowLayout {
                            id: channelRow
                            required property int index
                            required property var modelData
                            Layout.fillWidth: true

                            CheckBox {
                                text: channelRow.modelData.label
                                checked: channelRow.modelData.visible
                                Layout.fillWidth: true
                                onToggled: root.preferences.setChannelVisible(channelRow.index, checked)
                            }
                            ColorButton {
                                objectName: "channelColorButton"
                                currentColor: channelRow.modelData.color
                                dialogTitle: qsTr("%1の色").arg(channelRow.modelData.label)
                                text: currentColor.toString()
                                Layout.preferredWidth: 76
                                Accessible.name: dialogTitle
                                onColorSelected: value => root.preferences.setChannelColor(channelRow.index, value)
                            }
                        }
                    }
                }
            }

            GroupBox {
                title: qsTr("表示")
                Layout.fillWidth: true

                GridLayout {
                    anchors.fill: parent
                    columns: 2

                    CheckBox {
                        text: qsTr("原文を表示")
                        checked: root.preferences.showOriginal
                        onToggled: root.preferences.showOriginal = checked
                    }
                    CheckBox {
                        text: qsTr("新着に自動追従")
                        checked: root.preferences.autoFollow
                        onToggled: root.preferences.autoFollow = checked
                    }
                    Label {
                        text: opacitySlider.value === 0 ? qsTr("背景の不透明度  0%（透明）")
                            : qsTr("背景の不透明度  %1%").arg(Math.round(opacitySlider.value * 100))
                    }
                    Slider {
                        id: opacitySlider
                        objectName: "overlayBackgroundOpacity"
                        from: 0.0
                        to: 1.0
                        stepSize: 0.05
                        snapMode: Slider.SnapAlways
                        value: root.preferences.backgroundOpacity
                        Accessible.name: qsTr("背景の不透明度")
                        Layout.fillWidth: true
                        onMoved: root.preferences.backgroundOpacity = value
                    }
                    CheckBox {
                        objectName: "messageBackgroundSetting"
                        text: qsTr("メッセージごとの背景を表示")
                        enabled: opacitySlider.value > 0
                        checked: root.preferences.messageBackground
                        Layout.columnSpan: 2
                        onToggled: root.preferences.messageBackground = checked
                    }
                    Label {
                        text: qsTr("書体")
                    }
                    ComboBox {
                        model: root.fontOptions
                        currentIndex: Math.max(0, root.fontOptions.indexOf(root.preferences.fontFamily))
                        Accessible.name: qsTr("書体")
                        Layout.fillWidth: true
                        onActivated: root.preferences.fontFamily = currentIndex === 0 ? "" : currentText
                    }
                    Label {
                        text: qsTr("原文の文字サイズ (px)")
                    }
                    SpinBox {
                        from: 8
                        to: 32
                        editable: true
                        value: root.preferences.originalFontSize
                        Accessible.name: qsTr("原文の文字サイズ (px)")
                        onValueModified: root.preferences.originalFontSize = value
                    }
                    Label {
                        text: qsTr("訳文の文字サイズ (px)")
                    }
                    SpinBox {
                        from: 8
                        to: 32
                        editable: true
                        value: root.preferences.translationFontSize
                        Accessible.name: qsTr("訳文の文字サイズ (px)")
                        onValueModified: root.preferences.translationFontSize = value
                    }
                    ColorButton {
                        objectName: "originalColorButton"
                        currentColor: root.preferences.originalColor
                        dialogTitle: qsTr("原文の文字色")
                        text: qsTr("原文の色 %1").arg(currentColor.toString())
                        onColorSelected: value => root.preferences.originalColor = value
                    }
                    ColorButton {
                        objectName: "translationColorButton"
                        currentColor: root.preferences.translationColor
                        dialogTitle: qsTr("訳文の文字色")
                        text: qsTr("訳文の色 %1").arg(currentColor.toString())
                        onColorSelected: value => root.preferences.translationColor = value
                    }
                }
            }

            GroupBox {
                title: qsTr("ウィンドウ")
                Layout.fillWidth: true

                ColumnLayout {
                    anchors.fill: parent

                    CheckBox {
                        text: qsTr("最前面")
                        checked: root.preferences.alwaysOnTop
                        onToggled: root.preferences.alwaysOnTop = checked
                    }
                    Button {
                        text: qsTr("このオーバーレイを閉じる")
                        onClicked: root.windowManager.closeWindow(root.windowNumber)
                    }
                }
            }

            Button {
                text: qsTr("アプリを終了")
                Layout.alignment: Qt.AlignRight
                onClicked: root.windowManager.quit()
            }
        }
    }
}
