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
    readonly property var fontOptions: [qsTr("システム既定")].concat(Qt.fontFamilies())

    title: qsTr("CACT · オーバーレイ %1 の設定").arg(windowNumber)
    width: 520
    height: 670
    minimumWidth: 460
    minimumHeight: 380
    flags: Qt.Window | Qt.WindowStaysOnTopHint

    ColorDialog {
        id: channelColor
        property int channel: 0

        title: qsTr("%1の色").arg(root.preferences.channels[channel].label)
        onAccepted: root.preferences.setChannelColor(channel, selectedColor)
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
                        text: qsTr("背景の不透明度")
                    }
                    Slider {
                        from: 0.2
                        to: 1.0
                        stepSize: 0.05
                        value: root.preferences.backgroundOpacity
                        Accessible.name: qsTr("背景の不透明度")
                        Layout.fillWidth: true
                        onMoved: root.preferences.backgroundOpacity = value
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
                        text: qsTr("文字サイズ")
                    }
                    SpinBox {
                        from: 10
                        to: 36
                        value: root.preferences.fontSize
                        Accessible.name: qsTr("文字サイズ")
                        onValueModified: root.preferences.fontSize = value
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
                    CheckBox {
                        text: qsTr("位置を固定")
                        checked: root.preferences.positionLocked
                        onToggled: root.preferences.positionLocked = checked
                    }
                    CheckBox {
                        text: qsTr("クリック透過")
                        checked: root.preferences.clickThrough
                        onToggled: root.preferences.clickThrough = checked
                    }
                    Label {
                        visible: root.preferences.clickThrough
                        text: qsTr("この設定ウィンドウを閉じるとクリック透過が解除されます。")
                        wrapMode: Text.Wrap
                        Layout.fillWidth: true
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
