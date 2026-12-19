import QtQuick
import QtQuick.Controls

// Themed single-line text field with an optional leading icon and an inline
// clear button. The field never clears its own text binding: it emits
// clearRequested() so the owner can update the bound model/filter.
TextField {
    id: control

    property string leadingIcon: ""
    property int radius: Theme.radiusControl
    property bool clearable: false
    property string clearTooltip: qsTr("清空搜索")
    property string accessibleName: ""

    signal clearRequested()

    placeholderTextColor: Theme.textTertiary
    color: Theme.textPrimary
    font.pixelSize: Theme.fontBody
    font.family: Theme.fontFamily
    selectByMouse: true
    selectionColor: Theme.accent
    selectedTextColor: Theme.accentText
    hoverEnabled: true

    leftPadding: leadingIcon.length > 0 ? 34 : 12
    // Reserve the trailing room whenever clearing is offered so the first
    // typed character does not shift the text area under the cursor.
    rightPadding: control.clearable ? 38 : 12
    topPadding: 8
    bottomPadding: 8

    implicitHeight: 38
    implicitWidth: 200

    Accessible.name: control.accessibleName.length > 0
                     ? control.accessibleName : control.placeholderText
    Accessible.description: control.clearable ? control.clearTooltip : ""

    Keys.onEscapePressed: function(event) {
        if (control.enabled && control.clearable && control.text.length > 0) {
            control.clearRequested()
            event.accepted = true
        }
    }

    Icon {
        visible: control.leadingIcon.length > 0
        anchors.left: parent.left
        anchors.leftMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        name: control.leadingIcon
        color: control.activeFocus ? Theme.accent : Theme.textTertiary
        implicitWidth: 15
        implicitHeight: 15
        Behavior on color {
            ColorAnimation { duration: Theme.durFast }
        }
    }

    AppIconButton {
        id: clearButton
        visible: control.enabled && control.clearable && control.text.length > 0
        anchors.right: parent.right
        anchors.rightMargin: 7
        anchors.verticalCenter: parent.verticalCenter
        size: 24
        radius: 12
        iconSize: 12
        iconName: "x"
        tooltip: control.clearTooltip
        accessibleName: control.clearTooltip
        iconColor: Theme.textTertiary
        iconColorActive: Theme.textPrimary
        onClicked: control.clearRequested()
    }

    background: Rectangle {
        radius: control.radius
        color: !control.enabled
               ? Theme.controlDisabled
               : ((control.hovered || control.activeFocus)
                  ? Theme.flatButtonHover : Theme.flatButton)
        border.width: control.activeFocus ? 1.5 : 1
        border.color: control.activeFocus
                      ? Theme.accent
                      : (control.hovered && control.enabled
                         ? Theme.flatBorderStrong : Theme.flatBorder)
        Behavior on border.color {
            ColorAnimation { duration: Theme.durFast }
        }
        Behavior on color {
            ColorAnimation { duration: Theme.durFast }
        }
    }
}