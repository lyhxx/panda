import QtQuick
import QtQuick.Controls

// Circular flat action button used in the floating control bar.
AbstractButton {
    id: root

    property string iconName: ""
    property bool active: false
    property string tooltip: ""
    property bool tooltipAbove: false
    property int diameter: 56

    implicitWidth: diameter
    implicitHeight: diameter
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus

    scale: root.down && root.enabled ? 0.94 : 1.0
    Behavior on scale {
        NumberAnimation { duration: Theme.durFast; easing.type: Theme.easing }
    }

    Accessible.role: Accessible.Button
    Accessible.name: root.tooltip.length > 0 ? root.tooltip : root.iconName
    Accessible.focusable: true
    Accessible.focused: root.activeFocus
    Accessible.pressed: root.pressed

    HoverHandler {
        cursorShape: root.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
    }

    background: Rectangle {
        anchors.fill: parent
        radius: width / 2
        color: !root.enabled
               ? Theme.controlDisabled
               : (root.active
                  ? (root.down ? Theme.accentPressed
                     : (root.hovered ? Theme.accentHover : Theme.accent))
                  : (root.down
                     ? Theme.pressedOverlay
                     : (root.hovered ? Theme.hoverOverlay : Theme.flatButton))) 
        border.width: 1
        border.color: root.active ? Theme.accent : Theme.flatBorder
        Behavior on color {
            ColorAnimation { duration: Theme.durFast }
        }
    }

    contentItem: Item { }

    Icon {
        anchors.centerIn: parent
        name: root.iconName
        color: !root.enabled ? Theme.textDisabled
               : (root.active ? Theme.accentText : Theme.textPrimary)
        implicitWidth: 22
        implicitHeight: 22
    }

    Rectangle {
        anchors.fill: parent
        radius: width / 2
        color: "transparent"
        border.width: 2
        border.color: Theme.accent
        visible: root.enabled && root.visualFocus
    }

    Tooltip { anchorItem: root; text: root.tooltip; above: root.tooltipAbove }
}