import QtQuick
import QtQuick.Controls

// Fully custom combo box: themed field plus a popup list with hover highlight
// and a check mark on the current entry. It keeps the standard ComboBox API
// (textRole / valueRole / indexOfValue / currentValue / activated) used by the
// pages, so only the visuals are replaced.
ComboBox {
    id: control

    // The value to display, re-resolved whenever it or the model changes.
    // ComboBox writes currentIndex itself when the model is (re)assigned, which
    // breaks a plain currentIndex binding; syncing explicitly avoids a combo
    // that silently stops following the state.
    property var desiredValue
    property string accessibleName: ""

    function syncCurrentIndex() {
        if (desiredValue === undefined || desiredValue === null) {
            return
        }
        const index = indexOfValue(desiredValue)
        if (index >= 0 && index !== currentIndex) {
            currentIndex = index
        }
    }

    onDesiredValueChanged: syncCurrentIndex()
    onCountChanged: syncCurrentIndex()
    // Re-assigning a model with the same count (a device rescan that only
    // renumbers) fires no countChanged, but ComboBox still rewrites
    // currentIndex itself -- leaving the field blank until the next real
    // change. Re-sync here too; the function is idempotent.
    onModelChanged: syncCurrentIndex()
    Component.onCompleted: syncCurrentIndex()

    font.pixelSize: Theme.fontBody
    font.family: Theme.fontFamily
    implicitHeight: 38
    implicitWidth: 200
    padding: 0
    hoverEnabled: true

    Accessible.name: control.accessibleName.length > 0
                     ? control.accessibleName : control.displayText
    Accessible.focusable: true
    Accessible.focused: control.activeFocus

    HoverHandler {
        cursorShape: control.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
    }

    background: Rectangle {
        radius: Theme.radiusControl
        color: !control.enabled
               ? Theme.controlDisabled
               : (control.down ? Theme.flatButtonPressed
                  : (control.hovered && !control.popup.visible ? Theme.flatButtonHover : Theme.flatButton))
        border.width: control.activeFocus || control.popup.visible ? 1.5 : 1
        border.color: control.activeFocus || control.popup.visible
                      ? Theme.accent
                      : (control.hovered && control.enabled ? Theme.flatBorderStrong : Theme.flatBorder)
        Behavior on color {
            ColorAnimation { duration: Theme.durFast }
        }
        Behavior on border.color {
            ColorAnimation { duration: Theme.durFast }
        }
    }

    contentItem: Text {
        leftPadding: 12
        rightPadding: 32
        text: control.displayText
        color: control.enabled ? Theme.textPrimary : Theme.textDisabled
        font: control.font
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    indicator: Icon {
        x: control.width - width - 11
        y: (control.height - height) / 2
        name: "chevron"
        color: control.enabled ? Theme.textSecondary : Theme.textDisabled
        implicitWidth: 15
        implicitHeight: 15
        rotation: control.popup.visible ? 180 : 0
        Behavior on rotation {
            NumberAnimation { duration: Theme.durFast }
        }
    }

    delegate: ItemDelegate {
        id: entry
        required property int index
        required property var model

        width: control.width
        height: 36
        padding: 0
        hoverEnabled: true
        highlighted: control.highlightedIndex === index

        HoverHandler {
            cursorShape: control.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        }

        // Qt's default ComboBox delegate wires selection + activated(); with a
        // custom delegate that wiring is lost, so clicking an entry changed the
        // highlight but never told the app (and thus the worker) about it.
        onClicked: {
            control.currentIndex = index
            control.activated(index)
            control.popup.close()
        }

        contentItem: Text {
            leftPadding: 12
            rightPadding: 30
            text: control.textAt(entry.index)
            color: Theme.textPrimary
            font.pixelSize: Theme.fontBody
            font.family: Theme.fontFamily
            font.weight: control.currentIndex === entry.index ? Font.DemiBold : Font.Normal
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }

        background: Rectangle {
            radius: Theme.radiusSmall
            color: (entry.highlighted || entry.hovered) ? Theme.hoverOverlay : "transparent"
        }

        Icon {
            anchors.right: parent.right
            anchors.rightMargin: 11
            anchors.verticalCenter: parent.verticalCenter
            name: "check"
            visible: control.currentIndex === entry.index
            color: Theme.accent
            implicitWidth: 14
            implicitHeight: 14
        }
    }

    popup: Popup {
        y: control.height + 6
        width: control.width
        implicitHeight: Math.min(contentItem.implicitHeight + 10, 320)
        padding: 5
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        background: GlassSheet {
            radius: Theme.radiusControl
        }

        contentItem: ListView {
            clip: true
            implicitHeight: contentHeight
            model: control.popup.visible ? control.delegateModel : null
            currentIndex: control.highlightedIndex
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar { }
        }

        enter: Transition {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.durFast }
        }
        exit: Transition {
            NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Theme.durFast }
        }
    }
}
