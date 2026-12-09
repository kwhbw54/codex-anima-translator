pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Window {
    id: root

    required property var preferences
    required property var windowManager
    required property int windowNumber
    required property bool syntheticInput
    readonly property bool canDrag: preferences.editing || preferences.moving

    title: syntheticInput ? qsTr("CACT · 合成チャット %1").arg(windowNumber)
                          : qsTr("CACT · 受信チャット %1").arg(windowNumber)
    width: 460
    height: 440
    minimumWidth: 320
    minimumHeight: 240
    maximumWidth: 8192
    maximumHeight: 8192
    // A window-manager frame can intercept clicks even when the X11 client's input shape is empty.
    flags: Qt.Tool | Qt.FramelessWindowHint
           | (windowManager.x11 ? Qt.BypassWindowManagerHint : 0)
           | (preferences.alwaysOnTop ? Qt.WindowStaysOnTopHint : 0)
           | (canDrag ? 0 : Qt.WindowTransparentForInput | Qt.WindowDoesNotAcceptFocus)
    color: Qt.rgba(23 / 255, 33 / 255, 44 / 255, preferences.backgroundOpacity)

    Rectangle {
        id: dragBar
        objectName: "overlayDragBar"
        visible: root.canDrag
        height: visible ? 32 : 0
        width: parent.width
        color: "#233751"

        MouseArea {
            objectName: "overlayDragHandle"
            property point pressedAt
            property point initialPosition
            property bool dragged: false

            anchors {
                top: parent.top
                bottom: parent.bottom
                left: parent.left
                right: done.visible ? done.left : parent.right
            }
            cursorShape: Qt.SizeAllCursor

            onPressed: function(mouse) {
                dragged = false
                if (root.windowManager.x11) {
                    pressedAt = mapToGlobal(mouse.x, mouse.y)
                    initialPosition = Qt.point(root.x, root.y)
                } else {
                    dragged = root.windowManager.moveWindow(root)
                }
            }
            onPositionChanged: function(mouse) {
                if (pressed && root.windowManager.x11) {
                    const position = mapToGlobal(mouse.x, mouse.y)
                    const nextX = initialPosition.x + Math.round(position.x - pressedAt.x)
                    const nextY = initialPosition.y + Math.round(position.y - pressedAt.y)
                    dragged = dragged || nextX !== initialPosition.x || nextY !== initialPosition.y
                    root.x = nextX
                    root.y = nextY
                }
            }
            onReleased: {
                if (dragged && root.preferences.moving)
                    root.preferences.moving = false
            }

            Text {
                anchors.centerIn: parent
                text: qsTr("ここをつかんで移動")
                color: "#f4f7fa"
                font.pixelSize: 12
            }
        }

        Button {
            id: done
            objectName: "finishOverlayMove"
            visible: root.preferences.moving
            text: qsTr("移動を終了")

            anchors {
                right: parent.right
                rightMargin: 4
                verticalCenter: parent.verticalCenter
            }

            onClicked: root.preferences.moving = false
        }
    }

    ChatList {
        id: history
        objectName: "chatHistoryView"
        preferences: root.preferences

        anchors {
            top: dragBar.bottom
            bottom: footer.top
            left: parent.left
            right: parent.right
            margins: 4
        }
    }

    Rectangle {
        id: footer
        visible: root.preferences.editing
        height: visible ? 26 : 0
        color: "#233751"

        anchors {
            left: parent.left
            right: parent.right
            bottom: parent.bottom
        }

        RowLayout {
            anchors.fill: parent

            Button {
                objectName: "jumpToLatest"
                text: qsTr("最新へ")
                enabled: history.count > 0 && !history.atYEnd
                onClicked: history.jumpToLatest()
            }

            Item {
                Layout.fillWidth: true
            }

            Text {
                objectName: "overlayResizeGrip"
                text: qsTr("サイズ変更 ◢")
                color: "#f4f7fa"
                font.pixelSize: 12

                Layout.rightMargin: 6

                MouseArea {
                    property point pressedAt
                    property size initialSize

                    anchors.fill: parent
                    cursorShape: Qt.SizeFDiagCursor
                    onPressed: function(mouse) {
                        if (root.windowManager.x11) {
                            pressedAt = mapToGlobal(mouse.x, mouse.y)
                            initialSize = Qt.size(root.width, root.height)
                        } else {
                            root.windowManager.resizeWindow(root)
                        }
                    }
                    onPositionChanged: function(mouse) {
                        if (pressed && root.windowManager.x11) {
                            const position = mapToGlobal(mouse.x, mouse.y)
                            const width = initialSize.width + Math.round(position.x - pressedAt.x)
                            const height = initialSize.height + Math.round(position.y - pressedAt.y)
                            root.windowManager.setWindowSize(root, width, height)
                        }
                    }
                }
            }
        }
    }
}
