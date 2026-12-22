import QtQuick

Rectangle {
    required property bool pressed
    required property bool hovered
    property bool highlighted: false

    color: pressed ? "#a0335878" : hovered ? "#78335069" : "#50314255"
    border.color: highlighted ? "#b6e0ff" : "#809bb0c5"
    radius: 3
}
