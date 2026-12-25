pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

ApplicationWindow {
    id: root
    required property bool failed
    required property string message
    title: qsTr("CACT · 設定の移行")
    width: 540
    height: 460
    minimumWidth: 360
    minimumHeight: 280
    flags: Qt.Window | Qt.WindowStaysOnTopHint
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 22
        spacing: 16
        Label {
            font.bold: true
            font.pixelSize: 19
            text: root.failed ? qsTr("設定を移行できませんでした") : qsTr("設定を v0.1 系から v0.2.0 に移行しました")
            Layout.fillWidth: true
            wrapMode: Text.Wrap
        }
        ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            Label {
                width: scroll.availableWidth
                text: root.message
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                lineHeight: 1.25
            }
        }
        Button {
            Layout.alignment: Qt.AlignRight
            text: root.failed ? qsTr("終了") : qsTr("閉じる")
            onClicked: root.close()
        }
    }
}
