pragma ComponentBehavior: Bound

import QtQuick

Window {
    id: root

    required property var windowManager
    property point startPoint: Qt.point(0, 0)
    property point endPoint: startPoint
    readonly property rect region: Qt.rect(Math.min(startPoint.x, endPoint.x),
        Math.min(startPoint.y, endPoint.y), Math.abs(endPoint.x - startPoint.x), Math.abs(endPoint.y - startPoint.y))
    readonly property color shade: "#70000000"

    objectName: "regionSelector"
    title: qsTr("CACT · 範囲選択")
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.BypassWindowManagerHint | Qt.WindowStaysOnTopHint
           | Qt.WindowDoesNotAcceptFocus
    color: "transparent"

    onVisibleChanged: {
        startPoint = Qt.point(0, 0)
        endPoint = startPoint
        if (visible)
            input.forceActiveFocus()
    }

    FocusScope {
        id: input

        anchors.fill: parent
        focus: true
        Keys.onEscapePressed: root.windowManager.cancelRegionSelection()

        Rectangle {
            width: parent.width
            height: root.region.y
            color: root.shade
        }
        Rectangle {
            y: root.region.y + root.region.height
            width: parent.width
            height: parent.height - y
            color: root.shade
        }
        Rectangle {
            y: root.region.y
            width: root.region.x
            height: root.region.height
            color: root.shade
        }
        Rectangle {
            x: root.region.x + root.region.width
            y: root.region.y
            width: parent.width - x
            height: root.region.height
            color: root.shade
        }
        Rectangle {
            x: root.region.x
            y: root.region.y
            width: root.region.width
            height: root.region.height
            color: "transparent"
            border.color: "#b6e0ff"
            border.width: 2
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            y: 12
            text: qsTr("ドラッグして範囲選択 · Esc または右クリックでキャンセル")
            font.pixelSize: 16
            color: "#f4f7fa"
            style: Text.Outline
            styleColor: "#10171f"
        }

        MouseArea {
            objectName: "regionDragArea"
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            cursorShape: Qt.CrossCursor

            onPressed: function(mouse) {
                if (mouse.button === Qt.LeftButton) {
                    root.startPoint = Qt.point(mouse.x, mouse.y)
                    root.endPoint = root.startPoint
                }
            }
            onPositionChanged: function(mouse) {
                if ((pressedButtons & Qt.LeftButton) !== 0) {
                    root.endPoint = Qt.point(Math.max(0, Math.min(mouse.x, width)),
                                             Math.max(0, Math.min(mouse.y, height)))
                }
            }
            onReleased: function(mouse) {
                if (mouse.button === Qt.LeftButton) {
                    root.endPoint = Qt.point(Math.max(0, Math.min(mouse.x, width)),
                                             Math.max(0, Math.min(mouse.y, height)))
                    root.windowManager.submitRegionSelection(root.region)
                } else {
                    root.windowManager.cancelRegionSelection()
                }
            }
            onCanceled: root.windowManager.cancelRegionSelection()
        }
    }
}
