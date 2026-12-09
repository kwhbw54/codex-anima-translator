import QtQuick
import QtQuick.Controls.Basic

ListView {
    id: root

    required property var preferences
    property bool browsingHistory: false

    clip: true
    spacing: 2
    boundsBehavior: Flickable.StopAtBounds
    model: preferences
    interactive: preferences.editing
    activeFocusOnTab: preferences.editing

    function jumpToLatest() {
        browsingHistory = false
        positionViewAtEnd()
    }

    function followNewMessages() {
        if (preferences.autoFollow && !browsingHistory && !scrollBar.pressed && !moving && !atYEnd) {
            forceLayout()
            positionViewAtEnd()
        }
    }

    function scrollBy(delta) {
        const end = originY + Math.max(0, contentHeight - height)
        const next = Math.max(originY, Math.min(end, contentY + delta))
        cancelFlick()
        browsingHistory = next < end - 1
        if (!browsingHistory)
            positionViewAtEnd()
        else
            contentY = next
    }

    delegate: ChatEntry {
        id: entry
        width: entry.ListView.view.width - (preferences.editing ? 14 : 0)
        preferences: entry.ListView.view.model
    }

    ScrollBar.vertical: ScrollBar {
        id: scrollBar
        objectName: "chatHistoryScrollBar"
        policy: root.preferences.editing ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
        onPressedChanged: root.browsingHistory = pressed || !root.atYEnd
    }

    Keys.onUpPressed: root.scrollBy(-36)
    Keys.onDownPressed: root.scrollBy(36)
    Keys.onPressed: function(event) {
        switch (event.key) {
        case Qt.Key_PageUp:
            root.scrollBy(-root.height)
            break
        case Qt.Key_PageDown:
            root.scrollBy(root.height)
            break
        case Qt.Key_Home:
            root.browsingHistory = true
            root.positionViewAtBeginning()
            break
        case Qt.Key_End:
            root.jumpToLatest()
            break
        default:
            return
        }
        event.accepted = true
    }
    onMovementStarted: browsingHistory = true
    onMovementEnded: browsingHistory = !atYEnd
    onCountChanged: Qt.callLater(root.followNewMessages)
    onContentHeightChanged: Qt.callLater(root.followNewMessages)
    onHeightChanged: Qt.callLater(root.followNewMessages)
    Component.onCompleted: Qt.callLater(root.followNewMessages)

    Connections {
        target: root.preferences

        function onAutoFollowChanged() {
            if (root.preferences.autoFollow)
                Qt.callLater(root.jumpToLatest)
        }
    }

    WheelHandler {
        target: null
        enabled: root.preferences.editing
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        onWheel: function(event) {
            const steps = event.angleDelta.y / 120
            const delta = event.pixelDelta.y || steps * Application.styleHints.wheelScrollLines * 24
            root.scrollBy(-delta)
        }
    }
}
