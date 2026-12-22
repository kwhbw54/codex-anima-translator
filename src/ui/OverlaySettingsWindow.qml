pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts

ApplicationWindow {
    id: root

    required property var preferences
    required property var windowManager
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

    ColorDialog {
        id: channelColor
        property int channel: 0

        title: qsTr("%1の色").arg(root.preferences.channels[channel].label)
        onAccepted: root.preferences.setChannelColor(channel, selectedColor)
    }

    ColorDialog {
        id: textColor
        property bool translation: false

        title: translation ? qsTr("訳文の文字色") : qsTr("原文の文字色")
        onAccepted: {
            if (translation)
                root.preferences.translationColor = selectedColor
            else
                root.preferences.originalColor = selectedColor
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
                text: qsTr("ChatGPT連携")
                visible: root.windowManager.canConfigureOpenAi
                onClicked: root.windowManager.showOpenAiConnection()
            }

            Label {
                Layout.fillWidth: true
                visible: text.length > 0
                text: root.windowManager.receiveStatus
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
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
                title: qsTr("チャンネル")
                Layout.fillWidth: true

                GridLayout {
                    anchors.fill: parent
                    columns: 2
                    columnSpacing: 12
                    rowSpacing: 4

                    Repeater {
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
                            Button {
                                text: channelRow.modelData.color.toString()
                                Layout.preferredWidth: 76
                                Accessible.name: qsTr("%1の色").arg(channelRow.modelData.label)
                                onClicked: {
                                    channelColor.channel = channelRow.index
                                    channelColor.selectedColor = channelRow.modelData.color
                                    channelColor.open()
                                }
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
                    Button {
                        text: qsTr("原文の色 %1").arg(root.preferences.originalColor.toString())
                        onClicked: {
                            textColor.translation = false
                            textColor.selectedColor = root.preferences.originalColor
                            textColor.open()
                        }
                    }
                    Button {
                        text: qsTr("訳文の色 %1").arg(root.preferences.translationColor.toString())
                        onClicked: {
                            textColor.translation = true
                            textColor.selectedColor = root.preferences.translationColor
                            textColor.open()
                        }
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
