pragma ComponentBehavior: Bound

import QtQuick

MouseArea {
    id: root

    required property Window overlay
    required property var windowManager
    property point pressedAt
    property point initialPosition
    property bool moved: false
    readonly property bool manualDrag: !!windowManager && (windowManager.x11 || windowManager.separateControlWindow)

    signal dragFinished(bool moved)

    cursorShape: Qt.SizeAllCursor

    onPressed: function(mouse) {
        moved = false
        if (manualDrag) {
            pressedAt = mapToGlobal(mouse.x, mouse.y)
            initialPosition = Qt.point(overlay.x, overlay.y)
        } else {
            moved = windowManager.moveWindow(overlay)
        }
    }
    onPositionChanged: function(mouse) {
        if (pressed && manualDrag) {
            const position = mapToGlobal(mouse.x, mouse.y)
            const nextX = initialPosition.x + Math.round(position.x - pressedAt.x)
            const nextY = initialPosition.y + Math.round(position.y - pressedAt.y)
            moved = moved || nextX !== initialPosition.x || nextY !== initialPosition.y
            windowManager.setWindowPosition(overlay, nextX, nextY)
        }
    }
    onReleased: dragFinished(moved)
}
