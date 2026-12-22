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
    required property var outgoing
    property bool composerOpen: false
    property bool composerInputReady: false
    property bool composerGameDraft: false
    property string composerStatus: ""
    readonly property bool canDrag: preferences.editing || preferences.moving
    readonly property bool separateControls: Qt.platform.os === "windows"
    readonly property bool hasControls: windowManager.hasInputRegions || separateControls
    readonly property OutgoingComposer composerContent: composer.item as OutgoingComposer
    readonly property rect controlsInputRect: controls.visible
        ? Qt.rect(controls.x, controls.y, controls.width, controls.height) : Qt.rect(0, 0, 0, 0)
    readonly property rect composerInputRect: composerContent && composerContent.languageMenuOpen
        ? Qt.rect(0, 0, width, height)
        : composerOpen ? Qt.rect(composer.x, composer.y, composer.width, composer.height) : Qt.rect(0, 0, 0, 0)

    onControlsInputRectChanged: windowManager.updateInputRegion(root)
    onComposerInputRectChanged: windowManager.updateInputRegion(root)
    onCanDragChanged: windowManager.updateInputRegion(root)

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
           | (windowManager.hasInputRegions ? Qt.WindowDoesNotAcceptFocus
                 : canDrag || composerOpen || preferences.historyMode ? 0
                   : Qt.WindowTransparentForInput | Qt.WindowDoesNotAcceptFocus)
    color: "transparent"

    Rectangle {
        objectName: "overlayBackground"
        anchors.fill: parent
        color: "#17212c"
        opacity: root.preferences.backgroundOpacity
        visible: opacity > 0
    }

    // Keep the game clickable through the chat surface on Windows. Only the
    // control strip has its own non-activating input window in normal mode.
    Loader {
        id: strip
        active: root.separateControls
        sourceComponent: Window {
            objectName: "overlayControlWindow"
            transientParent: root
            x: root.x + 4
            y: root.y + 2
            width: controls.width
            height: controls.height
            color: "transparent"
            flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowDoesNotAcceptFocus
                   | (root.preferences.alwaysOnTop ? Qt.WindowStaysOnTopHint : 0)
            visible: root.visible && root.visibility !== Window.Minimized && !root.canDrag
        }
    }

    OverlayControls {
        id: controls

        parent: strip.item ? strip.item.contentItem : root.contentItem
        x: strip.item ? 0 : 4
        y: strip.item ? 0 : 2
        visible: root.hasControls && !root.canDrag
        overlay: root
        windowManager: root.windowManager
        windowNumber: root.windowNumber
        composerOpen: root.composerOpen
        alwaysOnTop: root.preferences.alwaysOnTop
        historyMode: root.preferences.historyMode
        onHistoryToggled: root.preferences.historyMode = !root.preferences.historyMode
        onOverlayMoved: {
            if (root.composerContent && root.composerContent.positioning)
                root.composerContent.togglePositioning()
        }
    }

    Rectangle {
        id: dragBar
        objectName: "overlayDragBar"
        visible: root.canDrag
        height: visible ? 32 : 0
        width: parent.width
        color: "#233751"

        OverlayDragArea {
            objectName: "overlayDragHandle"
            overlay: root
            windowManager: root.windowManager

            anchors {
                top: parent.top
                bottom: parent.bottom
                left: parent.left
                right: done.visible ? done.left : parent.right
            }
            onDragFinished: function(moved) {
                if (moved && root.preferences.moving)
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
        windowManager: root.windowManager
        overlay: root

        anchors {
            top: dragBar.bottom
            bottom: composer.top
            left: parent.left
            right: parent.right
            margins: 4
            topMargin: controls.visible ? 32 : 4
        }
    }

    Loader {
        id: composer

        active: root.composerOpen
        height: active ? 178 : 0
        anchors {
            left: parent.left
            right: parent.right
            bottom: footer.top
            leftMargin: 4
            rightMargin: 4
            bottomMargin: active ? 4 : 0
        }
        sourceComponent: OutgoingComposer {
            id: editor

            outgoing: root.outgoing
            inputReady: root.composerInputReady
            canMoveOverlay: root.hasControls && root.composerInputReady
            canSelectRegion: root.windowManager.canSelectRegion
            gameDraft: root.composerGameDraft
            pasteAfterTranslation: root.hasControls
            statusMessage: root.composerStatus
            onDismissed: root.windowManager.closeComposer()
            onInsertRequested: root.windowManager.insertGameDraft()
            onRegionSelectionRequested: root.windowManager.beginRegionSelection()
            onPositioningChanged: root.windowManager.setComposerPositioning(root, editor.positioning)
            onMoveRequested: function(dx, dy) {
                root.windowManager.setWindowPosition(root, root.x + dx, root.y + dy)
            }
        }
    }

    Rectangle {
        id: footer
        visible: root.preferences.editing || root.preferences.historyMode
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
                enabled: history.count > 0 && (root.preferences.historyMode || !history.atYEnd)
                onClicked: history.goToLatest()
            }

            Button {
                text: qsTr("通常表示")
                visible: root.preferences.historyMode && !root.hasControls
                onClicked: root.preferences.historyMode = false
            }

            Item {
                Layout.fillWidth: true
            }

            Text {
                objectName: "overlayResizeGrip"
                visible: root.preferences.editing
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
