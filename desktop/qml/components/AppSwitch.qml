import QtQuick
import QtQuick.Controls

// macOS-style switch used for the on/off pipeline options, with a hover/press
// track tint, a gently pressed knob and a keyboard-only focus ring.
Switch {
    id: control

    property string accessibleName: ""

    spacing: 8
    font.pixelSize: Theme.fontBody
    font.family: Theme.fontFamily
    hoverEnabled: true

    readonly property color trackColor: {
        if (!control.enabled)
            return Theme.controlDisabled
        if (control.checked)
            return control.down ? Theme.accentPressed
                 : (control.hovered ? Theme.accentHover : Theme.accent)
        if (control.down)
            return Theme.dark ? "#303038" : "#C7C7CF"
        if (control.hovered)
            return Theme.dark ? "#464650" : "#C6C6CE"
        return Theme.dark ? "#3A3A42" : "#D2D2D8"
    }

    Accessible.role: Accessible.CheckBox
    Accessible.name: control.accessibleName.length > 0
                     ? control.accessibleName : control.text
    Accessible.checkable: true
    Accessible.checked: control.checked
    Accessible.focusable: true
    Accessible.focused: control.activeFocus
    Accessible.pressed: control.pressed

    HoverHandler {
        cursorShape: control.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
    }

    indicator: Rectangle {
        implicitWidth: 42
        implicitHeight: 26
        radius: height / 2
        x: control.text.length > 0
           ? (control.mirrored ? control.width - width - control.rightPadding : control.leftPadding)
           : control.leftPadding + (control.availableWidth - width) / 2
        y: (control.height - height) / 2

        color: control.trackColor
        Behavior on color {
            ColorAnimation { duration: Theme.durFast }
        }

        Rectangle {
            id: knob
            width: 22
            height: 22
            radius: height / 2
            y: (parent.height - height) / 2
            x: control.checked ? parent.width - width - 2 : 2
            color: "#FFFFFF"
            opacity: control.enabled ? 1.0 : 0.6
            border.width: 1
            border.color: "#33000000"
            scale: control.down ? 1.06 : 1.0

            Behavior on x {
                NumberAnimation { duration: Theme.durNormal; easing.type: Theme.easing }
            }
            Behavior on scale {
                NumberAnimation { duration: Theme.durFast; easing.type: Theme.easing }
            }
            Behavior on opacity {
                NumberAnimation { duration: Theme.durFast }
            }
        }

        Rectangle {
            anchors.fill: parent
            anchors.margins: -3
            radius: height / 2
            color: "transparent"
            border.width: 2
            border.color: Theme.accent
            visible: control.enabled && control.visualFocus
        }
    }

    contentItem: Text {
        leftPadding: control.indicator && !control.mirrored ? control.indicator.width + control.spacing : 0
        rightPadding: control.indicator && control.mirrored ? control.indicator.width + control.spacing : 0
        text: control.text
        font: control.font
        color: control.enabled ? Theme.textPrimary : Theme.textDisabled
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}