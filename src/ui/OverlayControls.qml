pragma ComponentBehavior: Bound

import QtQuick

Row {
    id: root

    required property Window overlay
    required property var windowManager
    required property int windowNumber
    required property bool composerOpen
    required property bool alwaysOnTop
    required property bool historyMode

    signal overlayMoved()
    signal historyToggled()

    objectName: "overlayControls"
    spacing: 3

    HoverHandler {
        onHoveredChanged: {
            if (hovered && root.alwaysOnTop)
                root.overlay.raise()
        }
    }

    Rectangle {
        width: 60
        height: 26
        color: drag.pressed ? "#a0335878" : drag.containsMouse ? "#78335069" : "#50314255"
        border.color: "#809bb0c5"
        radius: 3

        OverlayDragArea {
            id: drag

            objectName: "directOverlayDrag"
            overlay: root.overlay
            windowManager: root.windowManager
            anchors.fill: parent
            hoverEnabled: true
            onDragFinished: function(moved) {
                if (moved)
                    root.overlayMoved()
            }
            Accessible.role: Accessible.Grip
            Accessible.name: qsTr("オーバーレイをドラッグして移動")

            Text {
                anchors.centerIn: parent
                color: "#f4f7fa"
                font.pixelSize: 12
                style: Text.Outline
                styleColor: "#1b2430"
                text: qsTr("⠿ 移動")
            }
        }
    }

    OverlayButton {
        objectName: "toggleHistoryMode"
        height: 26
        focusPolicy: Qt.NoFocus
        text: root.historyMode ? qsTr("通常表示") : qsTr("履歴")
        onClicked: root.historyToggled()
    }

    OverlayButton {
        objectName: "openOutgoingComposer"
        height: 26
        visible: root.windowManager ? root.windowManager.canTranslateOutgoing : false
        focusPolicy: Qt.NoFocus
        text: root.composerOpen ? qsTr("入力欄を閉じる") : qsTr("送信用翻訳")
        onClicked: root.windowManager.toggleComposer(root.windowNumber)
    }
}
