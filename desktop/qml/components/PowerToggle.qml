import QtQuick
import QtQuick.Shapes

// Large pill switch for the primary action, modelled on the reference control
// bar. When off the handle sits on the left and covers the mic icon; when on
// the track turns accent and the handle slides right. While the engine is
// loading it shows a spinner and a "正在启动…" label. Hover and press tint
// the pill for immediate feedback; keyboard users can Tab to it and press
// Space/Enter. The pill itself is the tooltip anchor.
Item {
    id: root

    property bool on: false
    property bool busy: false
    property string icon: "mic"
    property string onText: qsTr("关闭变声")
    property string offText: qsTr("开启变声")
    property string busyText: qsTr("正在启动…")
    property bool tooltipAbove: false
    signal toggled()

    readonly property bool hovered: mouse.containsMouse || pointer.hovered
    readonly property bool pressed: mouse.pressed
    readonly property string labelText: root.busy
        ? root.busyText : (root.on ? root.onText : root.offText)
    property bool keyboardFocus: false
    property bool _pointerFocus: false

    implicitWidth: 200
    implicitHeight: 56
    activeFocusOnTab: true

    Accessible.role: Accessible.Button
    Accessible.name: root.labelText
    Accessible.checkable: true
    Accessible.checked: root.on
    Accessible.focusable: true
    Accessible.focused: root.activeFocus
    Accessible.pressed: root.pressed
    Accessible.onPressAction: root.toggled()

    onActiveFocusChanged: {
        if (!root.activeFocus)
            root.keyboardFocus = false
        else
            root.keyboardFocus = !root._pointerFocus
    }

    Keys.onPressed: function(event) {
        if (event.key === Qt.Key_Space || event.key === Qt.Key_Return
                || event.key === Qt.Key_Enter) {
            if (!event.isAutoRepeat) {
                root.keyboardFocus = true
                root.toggled()
            }
            event.accepted = true
        }
    }

    scale: root.pressed ? 0.985 : 1.0
    Behavior on scale {
        NumberAnimation { duration: Theme.durFast; easing.type: Theme.easing }
    }

    HoverHandler {
        id: pointer
        cursorShape: Qt.PointingHandCursor
    }

    Rectangle {
        anchors.fill: parent
        radius: height / 2
        color: root.on
               ? (root.pressed ? Theme.accentPressed
                  : (root.hovered ? Theme.accentHover : Theme.accent))
               : (root.pressed ? Theme.flatButtonPressed
                  : (root.hovered ? Theme.flatButtonHover : Theme.flatButton))
        border.width: 1
        border.color: root.on ? Theme.accent : Theme.flatBorder
        Behavior on color {
            ColorAnimation { duration: Theme.durNormal }
        }
    }

    Icon {
        anchors.left: parent.left
        anchors.leftMargin: 20
        anchors.verticalCenter: parent.verticalCenter
        name: root.icon
        color: root.on ? Theme.accentText
                        : (root.hovered ? Theme.textPrimary : Theme.textSecondary)
        implicitWidth: 22
        implicitHeight: 22
        Behavior on color {
            ColorAnimation { duration: Theme.durFast }
        }
    }

    Text {
        anchors.left: parent.left
        anchors.leftMargin: 54
        anchors.right: parent.right
        anchors.rightMargin: 56
        anchors.verticalCenter: parent.verticalCenter
        text: root.labelText
        color: root.on ? Theme.accentText : Theme.textPrimary
        font.pixelSize: Theme.fontBody
        font.weight: Font.DemiBold
        font.family: Theme.fontFamily
        elide: Text.ElideRight
    }

    Rectangle {
        id: handle
        width: 44
        height: 44
        radius: height / 2
        y: (parent.height - height) / 2
        x: root.on ? parent.width - width - 6 : 6
        color: root.on ? "#FFFFFF"
                         : (Theme.dark ? (root.hovered ? "#3A3F4A" : "#323640")
                                       : (root.hovered ? "#FFFFFF" : "#F2F5FA"))
        border.width: root.on ? 0 : 1
        border.color: Theme.flatBorder
        Behavior on x {
            NumberAnimation { duration: Theme.durNormal; easing.type: Theme.easing }
        }
        Behavior on color {
            ColorAnimation { duration: Theme.durFast }
        }

        Row {
            anchors.centerIn: parent
            spacing: 2
            visible: !root.busy
            Repeater {
                model: 3
                delegate: Rectangle {
                    width: 3
                    height: 14
                    radius: 1.5
                    color: root.on ? Theme.accent : Theme.textSecondary
                }
            }
        }

        Shape {
            anchors.centerIn: parent
            width: 24
            height: 24
            visible: root.busy
            preferredRendererType: Shape.CurveRenderer

            transform: Rotation {
                origin.x: 12
                origin.y: 12
                angle: 0
                NumberAnimation on angle {
                    from: 0
                    to: 360
                    duration: 900
                    loops: Animation.Infinite
                    running: root.busy
                }
            }

            ShapePath {
                strokeColor: Theme.accent
                strokeWidth: 2.6
                fillColor: "transparent"
                capStyle: ShapePath.RoundCap
                startX: 12
                startY: 3
                PathAngleArc {
                    centerX: 12
                    centerY: 12
                    radiusX: 9
                    radiusY: 9
                    startAngle: -90
                    sweepAngle: 280
                }
            }
        }
    }

    // Keyboard-only focus ring so the primary action is obvious after Tab.
    Rectangle {
        anchors.fill: parent
        anchors.margins: -3
        radius: height / 2
        color: "transparent"
        border.width: 2
        border.color: Theme.accent
        visible: root.keyboardFocus
        z: 5
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onPressed: root._pointerFocus = true
        onReleased: root._pointerFocus = false
        onClicked: {
            root._pointerFocus = true
            root.forceActiveFocus()
            root.keyboardFocus = false
            root._pointerFocus = false
            root.toggled()
        }
    }

    Tooltip {
        anchorItem: root
        text: root.labelText
        above: root.tooltipAbove
    }
}