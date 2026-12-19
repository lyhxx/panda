import QtQuick
import QtQuick.Controls

// iOS-style horizontal slider: a thin track, a filled portion and a round
// handle with a dot. Hover gently thickens the track and grows the handle;
// pressing thickens both further, and keyboard focus gets a visible ring.
Slider {
    id: control

    property string accessibleName: ""

    implicitWidth: 220
    implicitHeight: 28
    padding: 0
    stepSize: 1
    snapMode: Slider.SnapAlways
    hoverEnabled: true

    readonly property color activeColor: !control.enabled
        ? Theme.textDisabled
        : (control.pressed ? Theme.accentPressed
           : (control.hovered ? Theme.accentHover : Theme.accent))
    readonly property color trackColor: !control.enabled
        ? (Theme.dark ? "#2C2C33" : "#E4E4E9")
        : (Theme.dark ? (control.hovered || control.pressed ? "#45454F" : "#3A3A42")
                       : (control.hovered || control.pressed ? "#C7C7D0" : "#D6D6DC"))

    Accessible.name: control.accessibleName

    HoverHandler {
        cursorShape: control.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
    }

    background: Rectangle {
        id: track
        x: control.leftPadding
        y: control.topPadding + (control.availableHeight - height) / 2
        width: control.availableWidth
        height: control.pressed ? 7 : (control.hovered ? 6 : 5)
        radius: height / 2
        color: control.trackColor

        Behavior on height {
            NumberAnimation { duration: Theme.durFast; easing.type: Theme.easing }
        }
        Behavior on color {
            ColorAnimation { duration: Theme.durFast }
        }

        Rectangle {
            width: Math.max(0, Math.min(1, control.visualPosition)) * parent.width
            height: parent.height
            radius: parent.radius
            color: control.activeColor
            Behavior on color {
                ColorAnimation { duration: Theme.durFast }
            }
        }
    }

    handle: Rectangle {
        id: handle
        x: control.leftPadding + control.visualPosition * (control.availableWidth - width)
        y: control.topPadding + (control.availableHeight - height) / 2
        width: control.pressed ? 22 : (control.hovered ? 21 : 19)
        height: width
        radius: width / 2
        color: "#FFFFFF"
        opacity: control.enabled ? 1.0 : 0.55
        border.width: control.activeFocus ? 2 : 1
        border.color: control.activeFocus
                      ? Theme.accent
                      : (Theme.dark ? "#33000000" : "#22000000")

        Behavior on width {
            NumberAnimation { duration: Theme.durFast; easing.type: Theme.easing }
        }
        Behavior on border.color {
            ColorAnimation { duration: Theme.durFast }
        }

        Rectangle {
            anchors.centerIn: parent
            width: parent.width * 0.42
            height: width
            radius: width / 2
            color: control.enabled ? Theme.accent : Theme.textDisabled
        }

        Rectangle {
            anchors.fill: parent
            anchors.margins: -3
            radius: width / 2
            color: "transparent"
            border.width: 2
            border.color: Theme.accent
            visible: control.enabled && control.visualFocus
        }
    }
}