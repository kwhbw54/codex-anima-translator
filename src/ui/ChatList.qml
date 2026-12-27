import QtQuick
import QtQuick.Controls.Basic

ListView {
    id: root

    required property var preferences
    required property var windowManager
    required property Window overlay
    property bool browsingHistory: false
    readonly property bool canScroll: preferences.editing || preferences.historyMode

    clip: true
    spacing: 2
    boundsBehavior: Flickable.StopAtBounds
    model: preferences
    interactive: canScroll
    activeFocusOnTab: canScroll

    function jumpToLatest() {
        browsingHistory = false
        forceLayout()
        positionViewAtEnd()
    }

    function goToLatest() {
        // The archive is a snapshot, not the live source model.
        // Leaving history mode reconnects the overlay to incoming chat.
        if (preferences.historyMode)
            preferences.historyMode = false
        jumpToLatest()
    }

    function followNewMessages() {
        if (!preferences.historyMode && preferences.autoFollow
                && !(canScroll && (browsingHistory || scrollBar.pressed || moving)))
            jumpToLatest()
    }

    function scrollBy(delta) {
        cancelFlick()
        if (preferences.historyMode && ((delta < 0 && atYBeginning) || (delta > 0 && atYEnd))) {
            const older = delta < 0
            const anchor = windowManager.loadAdjacentHistory(overlay, older)
            if (anchor >= 0) {
                forceLayout()
                positionViewAtIndex(anchor, older ? ListView.Beginning : ListView.End)
            }
        }
        const end = originY + Math.max(0, contentHeight - height)
        const next = Math.max(originY, Math.min(end, contentY + delta))
        browsingHistory = next < end - 1
        if (!browsingHistory)
            positionViewAtEnd()
        else
            contentY = next
    }

    delegate: ChatEntry {
        id: entry
        width: entry.ListView.view.width - (root.canScroll ? 14 : 0)
        preferences: entry.ListView.view.model
    }

    ScrollBar.vertical: ScrollBar {
        id: scrollBar
        objectName: "chatHistoryScrollBar"
        policy: root.canScroll ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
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
            root.goToLatest()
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
    onCanScrollChanged: {
        if (!canScroll)
            Qt.callLater(root.followNewMessages)
    }
    Component.onCompleted: Qt.callLater(root.followNewMessages)

    Connections {
        target: root.preferences

        // The oldest row can be removed in the same layout pass that adds a new one.
        function onRowsInserted() {
            Qt.callLater(root.followNewMessages)
        }

        function onAutoFollowChanged() {
            if (root.preferences.autoFollow && !root.preferences.historyMode)
                Qt.callLater(root.jumpToLatest)
        }

        function onHistoryModeChanged() {
            Qt.callLater(root.jumpToLatest)
        }
    }

    Connections {
        target: root.windowManager

        function onHistoryReloaded(window) {
            if (window === root.overlay)
                Qt.callLater(root.jumpToLatest)
        }
    }

    WheelHandler {
        target: null
        enabled: root.canScroll
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        onWheel: function(event) {
            const steps = event.angleDelta.y / 120
            const delta = event.pixelDelta.y || steps * Application.styleHints.wheelScrollLines * 24
            root.scrollBy(-delta)
        }
    }
}
