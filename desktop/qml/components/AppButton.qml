import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Flat, macOS-flavoured button with four variants.
//
//   primary   - solid accent fill, used for the single main action
//   secondary - subtle filled surface with a hairline border
//   ghost     - transparent until hovered
//   danger    - solid red, used for destructive confirmation
//
// `busy` swaps the leading icon for a small spinner and shows `busyText`
// while keeping the active colour; callers should also disable the button
// while busy so repeated clicks cannot enqueue the same action.
Button {
    id: control

    property string variant: "secondary"
    property string iconName: ""
    property int minHeight: 36
    property int radius: Theme.radiusControl
    property bool busy: false
    property string busyText: ""
    property string tooltip: ""

    readonly property bool interactive: enabled && !busy
    readonly property color foreground: {
        if (busy)
            return (variant === "primary" || variant === "danger")
                    ? Theme.accentText : Theme.textPrimary
        if (!enabled)
            return Theme.textDisabled
        if (variant === "primary" || variant === "danger")
            return Theme.accentText
        return Theme.textPrimary
    }

    readonly property color backgroundColor: {
        if (!enabled && !busy)
            return Theme.controlDisabled
        if (busy) {
            switch (variant) {
            case "primary": return Theme.accent
            case "danger": return Theme.danger
            case "ghost": return "transparent"
            default: return Theme.flatButton
            }
        }
        switch (variant) {
        case "primary":
            return down ? Theme.accentPressed : (hovered ? Theme.accentHover : Theme.accent)
        case "danger":
            return down ? Theme.danger : (hovered ? Theme.dangerHover : Theme.danger)
        case "ghost":
            return down ? Theme.pressedOverlay : (hovered ? Theme.hoverOverlay : "transparent")
        default:
            return down ? Theme.flatButtonPressed : (hovered ? Theme.flatButtonHover : Theme.flatButton)
        }
    }

    readonly property color borderColor: {
        if (variant === "primary" || variant === "danger" || variant === "ghost")
            return "transparent"
        if (!enabled && !busy)
            return "transparent"
        return Theme.flatBorder
    }

    hoverEnabled: true
    leftPadding: 18
    rightPadding: 18
    topPadding: 8
    bottomPadding: 8
    font.pixelSize: Theme.fontBody
    font.family: Theme.fontFamily

    implicitHeight: Math.max(minHeight, contentItem.implicitHeight + topPadding + bottomPadding)
    implicitWidth: contentItem.implicitWidth + leftPadding + rightPadding

    scale: interactive && down ? 0.98 : 1.0
    Behavior on scale {
        NumberAnimation { duration: Theme.durFast; easing.type: Theme.easing }
    }

    Accessible.role: Accessible.Button
    Accessible.name: control.busy && control.busyText.length > 0
                     ? control.busyText : control.text
    Accessible.description: control.tooltip
    Accessible.focusable: true
    Accessible.focused: control.activeFocus
    Accessible.pressed: control.pressed

    HoverHandler {
        cursorShape: control.busy ? Qt.BusyCursor
                     : (control.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor)
    }

    contentItem: RowLayout {
        width: control.availableWidth
        height: control.availableHeight
        spacing: (control.iconName.length > 0 || control.busy) ? 7 : 0

        Item { Layout.fillWidth: true }

        Item {
            visible: control.busy
            Layout.preferredWidth: 16
            Layout.preferredHeight: 16
            Layout.alignment: Qt.AlignVCenter

            Icon {
                anchors.centerIn: parent
                name: "refresh"
                color: control.foreground
                implicitWidth: 16
                implicitHeight: 16
                NumberAnimation on rotation {
                    from: 0
                    to: 360
                    duration: 900
                    loops: Animation.Infinite
                    running: control.busy
                }
            }
        }

        Icon {
            visible: !control.busy && control.iconName.length > 0
            name: control.iconName
            color: control.foreground
            Layout.preferredWidth: 16
            Layout.preferredHeight: 16
            Layout.alignment: Qt.AlignVCenter
        }

        Text {
            text: control.busy && control.busyText.length > 0
                  ? control.busyText : control.text
            color: control.foreground
            font.pixelSize: control.font.pixelSize
            font.family: control.font.family
            font.weight: control.variant === "primary" ? Font.DemiBold : Font.Normal
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            Layout.alignment: Qt.AlignVCenter
        }

        Item { Layout.fillWidth: true }
    }

    background: Rectangle {
        radius: control.radius
        color: control.backgroundColor
        border.width: control.borderColor.a > 0 ? 1 : 0
        border.color: control.borderColor

        Behavior on color {
            ColorAnimation { duration: Theme.durFast; easing.type: Theme.easing }
        }

        // Keyboard-only focus ring, slightly outside the control silhouette.
        Rectangle {
            anchors.fill: parent
            anchors.margins: -3
            radius: control.radius + 3
            color: "transparent"
            border.width: 2
            border.color: Theme.accent
            visible: control.enabled && control.visualFocus
        }
    }

    Tooltip {
        id: tip
        anchorItem: control
        text: control.tooltip
    }
}