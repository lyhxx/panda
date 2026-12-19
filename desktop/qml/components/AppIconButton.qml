import QtQuick
import QtQuick.Controls

// A square, chromeless icon button with an attached tooltip.
//
// Used for window chrome, favourite toggles, preview/delete affordances and
// the theme switch, where a labelled button would be too heavy. Pointer
// hover/press, keyboard focus (visualFocus) and disabled states are distinct;
// the attached tooltip is fully wrapped/clamped by Tooltip.qml.
AbstractButton {
    id: control

    property string iconName: ""
    property int iconSize: 17
    property int size: 30
    property int radius: Theme.radiusSmall
    property string tooltip: ""
    property bool tooltipAbove: false
    property string accessibleName: ""
    property color iconColor: Theme.textSecondary
    property color iconColorActive: Theme.textPrimary
    property bool danger: false
    property bool iconFilled: false

    implicitWidth: size
    implicitHeight: size
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus

    readonly property color effectiveIconColor: {
        if (!enabled)
            return Theme.textDisabled
        if (danger)
            return control.down ? Theme.dangerHover
                 : (control.hovered ? Theme.danger : Theme.textSecondary)
        return (control.hovered || control.down || control.activeFocus)
                ? iconColorActive
                : iconColor
    }

    scale: control.down && control.enabled ? 0.9 : 1.0
    Behavior on scale {
        NumberAnimation { duration: Theme.durFast; easing.type: Theme.easing }
    }

    Accessible.role: Accessible.Button
    Accessible.name: control.accessibleName.length > 0
                     ? control.accessibleName
                     : (control.tooltip.length > 0 ? control.tooltip : control.iconName)
    Accessible.description: control.accessibleName.length > 0 ? control.tooltip : ""
    Accessible.focusable: true
    Accessible.focused: control.activeFocus
    Accessible.pressed: control.pressed

    HoverHandler {
        id: pointer
        enabled: control.enabled
        cursorShape: Qt.PointingHandCursor
    }

    background: Rectangle {
        radius: control.radius
        color: !control.enabled
               ? "transparent"
               : (control.down
                  ? Theme.pressedOverlay
                  : (control.hovered ? Theme.hoverOverlay : "transparent"))
        Behavior on color {
            ColorAnimation { duration: Theme.durFast }
        }
    }

    Icon {
        id: glyph
        anchors.centerIn: parent
        name: control.iconName
        color: control.effectiveIconColor
        filled: control.iconFilled || control.iconName === "play"
                || control.iconName === "stop" || control.iconName === "pause"
        implicitWidth: control.iconSize
        implicitHeight: control.iconSize
        Behavior on color {
            ColorAnimation { duration: Theme.durFast }
        }
    }

    // Framed focus ring for keyboard users only (visualFocus ignores mouse
    // clicks so a chosen button does not keep a ring behind).
    Rectangle {
        anchors.fill: parent
        radius: control.radius
        color: "transparent"
        border.width: 2
        border.color: Theme.accent
        visible: control.enabled && control.visualFocus
        opacity: 0.95
    }

    Tooltip {
        id: tip
        anchorItem: control
        text: control.tooltip
        above: control.tooltipAbove
    }
}