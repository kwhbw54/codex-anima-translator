pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls.Basic

Button {
    id: control

    font.pixelSize: 12
    padding: 5
    leftPadding: 9
    rightPadding: 9

    contentItem: Text {
        text: control.text
        font: control.font
        color: control.enabled ? "#f4f7fa" : "#abb5c3"
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        style: Text.Outline
        styleColor: "#1b2430"
    }

    background: Rectangle {
        color: control.down ? "#a0335878" : control.hovered ? "#78335069" : "#50314255"
        border.color: control.activeFocus ? "#b6e0ff" : "#809bb0c5"
        radius: 3
    }
}
