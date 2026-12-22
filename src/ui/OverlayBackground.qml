import QtQuick

Rectangle {
    required property var preferences
    property bool forMessage: false

    anchors.fill: parent
    color: forMessage ? "#bf223140" : "#17212c"
    radius: forMessage ? 3 : 0
    opacity: preferences.backgroundOpacity
    visible: opacity > 0 && (!forMessage || preferences.messageBackground)
}
