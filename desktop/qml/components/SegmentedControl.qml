import QtQuick
import QtQuick.Layouts

// Segmented control. Each option is { value, icon?, label?, tooltip? }.
// The active segment is an accent pill. Mouse hover/press tint the pill, and
// the whole control is one keyboard stop: Left/Right change the selection,
// Space/Enter re-activates it, and a keyboard-only ring marks the active pill.
Item {
    id: root

    property var options: []
    property string currentValue: ""
    property string accessibleName: ""
    property bool keyboardFocus: false
    property bool _pointerFocus: false
    signal activated(string value)

    readonly property int currentIndex: {
        for (let i = 0; i < options.length; ++i) {
            if (options[i] && options[i].value === currentValue)
                return i
        }
        return -1
    }
    readonly property int highlightedIndex: currentIndex >= 0 ? currentIndex : 0

    function activateIndex(index) {
        if (!options || options.length === 0)
            return
        const count = options.length
        const next = ((index % count) + count) % count
        const option = options[next]
        if (!option)
            return
        if (root.currentValue !== option.value) {
            root.currentValue = option.value
            root.activated(option.value)
        }
    }

    implicitHeight: 42
    implicitWidth: content.implicitWidth + 8
    activeFocusOnTab: true

    Accessible.role: Accessible.Grouping
    Accessible.name: root.accessibleName.length > 0 ? root.accessibleName : qsTr("选项")
    Accessible.focusable: true
    Accessible.focused: root.activeFocus

    onActiveFocusChanged: {
        if (!root.activeFocus)
            root.keyboardFocus = false
        else
            root.keyboardFocus = !root._pointerFocus
    }

    Keys.onPressed: function(event) {
        if (!root.activeFocus)
            return
        if (event.key === Qt.Key_Left || event.key === Qt.Key_Up) {
            root.keyboardFocus = true
            root.activateIndex(root.highlightedIndex - 1)
            event.accepted = true
        } else if (event.key === Qt.Key_Right || event.key === Qt.Key_Down) {
            root.keyboardFocus = true
            root.activateIndex(root.highlightedIndex + 1)
            event.accepted = true
        } else if (event.key === Qt.Key_Space || event.key === Qt.Key_Return
                   || event.key === Qt.Key_Enter) {
            root.keyboardFocus = true
            if (root.currentIndex >= 0)
                root.activated(root.options[root.currentIndex].value)
            event.accepted = true
        }
    }

    Rectangle {
        anchors.fill: parent
        radius: height / 2
        color: Theme.flatButton
        border.width: 1
        border.color: Theme.flatBorder
    }

    RowLayout {
        id: content
        anchors.centerIn: parent
        spacing: 3

        Repeater {
            model: root.options

            delegate: Item {
                id: segment
                required property var modelData
                required property int index

                readonly property bool selected: root.currentValue === modelData.value
                readonly property bool hovered: segmentMouse.containsMouse
                readonly property bool ringed: root.keyboardFocus
                                                 && root.highlightedIndex === segment.index

                implicitWidth: segmentRow.implicitWidth + 28
                implicitHeight: 34

                Rectangle {
                    anchors.fill: parent
                    radius: height / 2
                    color: segment.selected
                           ? (segmentMouse.pressed ? Theme.accentPressed
                              : (segment.hovered ? Theme.accentHover : Theme.accent))
                           : (segmentMouse.pressed
                              ? Theme.pressedOverlay
                              : (segment.hovered ? Theme.hoverOverlay : "transparent"))
                    border.width: 0
                    Behavior on color {
                        ColorAnimation { duration: Theme.durFast }
                    }
                }

                RowLayout {
                    id: segmentRow
                    anchors.centerIn: parent
                    spacing: 6

                    Icon {
                        visible: segment.modelData.icon !== undefined
                                 && segment.modelData.icon.length > 0
                        name: segment.modelData.icon !== undefined
                              ? segment.modelData.icon : ""
                        color: segment.selected ? Theme.accentText : Theme.textSecondary
                        Layout.preferredWidth: 15
                        Layout.preferredHeight: 15
                        Layout.alignment: Qt.AlignVCenter
                    }

                    Text {
                        visible: segment.modelData.label !== undefined
                                 && segment.modelData.label.length > 0
                        text: segment.modelData.label !== undefined
                              ? segment.modelData.label : ""
                        color: segment.selected ? Theme.accentText : Theme.textSecondary
                        font.pixelSize: Theme.fontBody
                        font.weight: segment.selected ? Font.DemiBold : Font.Normal
                        font.family: Theme.fontFamily
                        Layout.alignment: Qt.AlignVCenter
                    }
                }

                Rectangle {
                    anchors.fill: parent
                    anchors.margins: -2
                    radius: height / 2
                    color: "transparent"
                    border.width: 2
                    border.color: Theme.accent
                    visible: segment.ringed
                }

                MouseArea {
                    id: segmentMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onPressed: root._pointerFocus = true
                    onReleased: root._pointerFocus = false
                    onClicked: {
                        root._pointerFocus = true
                        root.currentValue = segment.modelData.value
                        root.activated(segment.modelData.value)
                        root.forceActiveFocus()
                        root.keyboardFocus = false
                        root._pointerFocus = false
                    }
                }

                Tooltip {
                    anchorItem: segmentMouse
                    showOnFocus: false
                    text: segment.modelData.tooltip !== undefined
                          ? segment.modelData.tooltip : ""
                }
            }
        }
    }
}