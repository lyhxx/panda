import QtQuick

// Compact flat voice-pack tile: a quietly rounded card carrying only a circular
// avatar and its name, vertically balanced inside the card. Selection adds the
// pale blue wash, blue outline and check seal. Preview/delete are small round
// floating buttons tucked into the tile's top-right corner and appear only on
// pointer hover, keyboard focus or while this pack is the active preview.
// Nothing is reserved below the name, and no type caption is shown on screen;
// type semantics live only in the accessible description.
Item {
    id: root

    required property string packId
    required property string displayName
    required property string packVersion
    required property string engine
    required property string kind
    required property string folderPath
    required property string iconPath
    required property string referencePath

    signal deleteRequested(string packId, string packName)

    // True only for keyboard-driven focus so a mouse click does not pin the
    // hover actions open after the pointer leaves.
    property bool keyboardFocus: false
    property bool _pointerFocus: false
    property bool _hoverLatch: false

    readonly property bool selected: AppState.selectedPack === folderPath
    readonly property bool hovered: mouse.containsMouse
    readonly property bool pressed: mouse.pressed
    readonly property bool canInteract: !realtimeController.running

    // previewing is true only while actually playing; a paused preview keeps
    // previewPaused=true and previewPath/previewName pointing at this pack.
    // Prefer the exact previewPath (safe with duplicate names) and only fall
    // back to previewName when the backend has no path loaded.
    readonly property bool previewingThis: (realtimeController.previewing
                                             || realtimeController.previewPaused)
        && (realtimeController.previewPath.length > 0
            ? realtimeController.previewPath === root.referencePath
            : realtimeController.previewName === root.displayName)
    readonly property bool previewPausedThis: root.previewingThis
                                              && realtimeController.previewPaused
    readonly property string previewIconName: root.previewingThis && !root.previewPausedThis
                                               ? "pause" : "play"
    readonly property string previewHint: root.previewPausedThis
        ? qsTr("继续试听") : (root.previewingThis ? qsTr("暂停试听") : qsTr("试听"))

    // Kept for screen readers only; no type caption is rendered on the card.
    readonly property string kindDescription: root.kind === "fine-tuned"
        ? qsTr("微调音色：在基础音色上微调，更贴近目标音色。")
        : qsTr("即用音色：无需单独训练，使用参考声纹即可变声。")

    readonly property bool pointerInside: root.hovered
        || previewButton.hovered || deleteButton.hovered || deleteSlotPointer.hovered
    readonly property bool focusInside: root.keyboardFocus
        || previewButton.visualFocus || deleteButton.visualFocus
    readonly property bool actionsVisible: root._hoverLatch || root.focusInside
                                           || root.previewingThis
    // Long names are elided inside the tile; the tooltip recovers the full one.
    readonly property bool nameTruncated: nameLabel.implicitWidth > nameLabel.width + 0.5

    function selectCard() {
        AppState.selectedPack = root.folderPath
    }

    onActiveFocusChanged: {
        if (!root.activeFocus)
            root.keyboardFocus = false
        else
            root.keyboardFocus = !root._pointerFocus
    }
    onPointerInsideChanged: {
        if (root.pointerInside) {
            hoverReleaseTimer.stop()
            root._hoverLatch = true
        } else if (root._hoverLatch) {
            hoverReleaseTimer.restart()
        }
    }

    // Short release delay keeps the corner actions steady when the pointer
    // crosses from the tile onto the floating preview/delete buttons.
    Timer {
        id: hoverReleaseTimer
        interval: 160
        onTriggered: root._hoverLatch = false
    }

    activeFocusOnTab: true
    Accessible.role: Accessible.RadioButton
    Accessible.name: root.displayName
    Accessible.description: root.kindDescription
    Accessible.checkable: true
    Accessible.checked: root.selected
    Accessible.focusable: true
    Accessible.focused: root.activeFocus
    Accessible.pressed: root.pressed
    Accessible.onPressAction: root.selectCard()

    Keys.onPressed: function(event) {
        if (!root.activeFocus)
            return
        if (event.key === Qt.Key_Space || event.key === Qt.Key_Return
                || event.key === Qt.Key_Enter) {
            root.keyboardFocus = true
            root.selectCard()
            event.accepted = true
        }
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: {
            root.selectCard()
            root._pointerFocus = true
            root.forceActiveFocus()
            root.keyboardFocus = false
            root._pointerFocus = false
        }
    }

    Rectangle {
        id: tile
        anchors.fill: parent
        anchors.margins: 6
        radius: Theme.radiusCard
        color: root.selected
               ? Theme.tileSelected
               : (root.hovered || root._hoverLatch ? Theme.tileHover : Theme.tile)
        border.width: root.selected ? 2 : 1
        border.color: root.selected ? Theme.accent : Theme.flatBorder

        Behavior on color {
            ColorAnimation { duration: Theme.durNormal; easing.type: Theme.easing }
        }
        Behavior on border.color {
            ColorAnimation { duration: Theme.durNormal; easing.type: Theme.easing }
        }
    }

    // Keyboard focus ring on the card itself; action buttons draw their own.
    Rectangle {
        anchors.fill: tile
        anchors.margins: -2
        radius: tile.radius + 2
        color: "transparent"
        border.width: 2
        border.color: Theme.accent
        visible: root.keyboardFocus
        z: 5
    }

    // 86px avatar + 7px gap + name (~18px), with 12px above and ~13px below
    // inside the 136px tile (148px grid cell including the 6px card margin).
    Item {
        id: avatarArea
        width: 86
        height: 86
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: tile.top
        anchors.topMargin: 12
        scale: root.selected ? 1.035 : ((root.hovered || root._hoverLatch) ? 1.02 : 1.0)
        Behavior on scale {
            NumberAnimation { duration: Theme.durNormal; easing.type: Theme.easing }
        }

        // Thin flat ring: the pale backdrop suggests a selected ring before
        // the stronger blue one appears.
        Rectangle {
            anchors.fill: parent
            radius: width / 2
            color: "transparent"
            border.width: root.selected ? 2.5 : ((root.hovered || root._hoverLatch) ? 1.2 : 0)
            border.color: Theme.accent
        }

        Rectangle {
            anchors.centerIn: parent
            width: 76
            height: 76
            radius: width / 2
            color: root.selected
                   ? Theme.accent
                   : (Theme.dark ? "#2B3242" : "#DEE5EF")
            border.width: root.selected ? 0 : 1
            border.color: Theme.flatBorder

            Text {
                anchors.centerIn: parent
                text: root.displayName.length > 0
                      ? root.displayName.substring(0, 1)
                      : "?"
                color: root.selected
                       ? Theme.accentText
                       : (Theme.dark ? "#EDF2FA" : "#263244")
                font.pixelSize: 30
                font.weight: Font.DemiBold
                font.family: Theme.fontFamily
            }
        }

        Image {
            anchors.centerIn: parent
            width: 76
            height: 76
            visible: root.iconPath.length > 0
            source: root.iconPath.length > 0
                    ? "file:///" + root.iconPath.replace(/\\/g, "/")
                    : ""
            sourceSize.width: 152
            sourceSize.height: 152
            fillMode: Image.PreserveAspectFit
            smooth: true
            mipmap: true
        }

        Rectangle {
            visible: root.selected
            width: 22
            height: 22
            radius: 11
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.rightMargin: -1
            anchors.bottomMargin: -1
            color: Theme.accent
            border.width: 2
            border.color: Theme.panelStrong

            Icon {
                anchors.centerIn: parent
                name: "check"
                color: Theme.accentText
                implicitWidth: 11
                implicitHeight: 11
                strokeWidth: 2.2
            }
        }
    }

    Text {
        id: nameLabel
        anchors.top: avatarArea.bottom
        anchors.topMargin: 7
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: 12
        anchors.rightMargin: 12
        text: root.displayName
        color: root.selected ? Theme.accent : Theme.textPrimary
        font.pixelSize: Theme.fontBody
        font.weight: Font.DemiBold
        font.family: Theme.fontFamily
        horizontalAlignment: Text.AlignHCenter
        elide: Text.ElideRight
    }

    // Full-name tooltip only when the compact tile had to elide the label.
    Tooltip {
        id: nameTip
        anchorItem: nameLabel
        active: root.nameTruncated
        showOnFocus: false
        showDelay: 500
        maxWidth: 260
        text: root.displayName
    }

    // Floating corner actions: out of the document flow so the tile stays a
    // compact avatar + name card. They sit inside the tile's top-right corner,
    // clear of the name, the blue selection outline and the check seal.
    Column {
        id: actionColumn
        z: 10
        spacing: 4
        anchors.top: tile.top
        anchors.topMargin: 8
        anchors.right: tile.right
        anchors.rightMargin: 8
        visible: root.actionsVisible
        opacity: root.actionsVisible ? 1 : 0

        Behavior on opacity {
            NumberAnimation { duration: Theme.durFast; easing.type: Theme.easing }
        }

        Item {
            id: previewSlot
            width: 24
            height: 24

            Rectangle {
                anchors.fill: parent
                radius: 12
                color: root.previewingThis ? Theme.accentSoft : Theme.flatButton
                border.width: 1
                border.color: root.previewingThis ? Theme.accent : Theme.flatBorderStrong

                Behavior on color {
                    ColorAnimation { duration: Theme.durFast }
                }
            }

            AppIconButton {
                id: previewButton
                anchors.fill: parent
                size: 24
                radius: 12
                iconSize: 13
                iconName: root.previewIconName
                iconColor: root.previewingThis ? Theme.accent : Theme.textSecondary
                iconColorActive: root.previewingThis ? Theme.accentHover : Theme.textPrimary
                tooltip: root.previewHint
                tooltipAbove: true
                accessibleName: root.previewHint + " " + root.displayName
                enabled: root.canInteract
                focusPolicy: Qt.StrongFocus
                onClicked: realtimeController.togglePreview(
                    root.referencePath,
                    root.displayName
                )
            }
        }

        // Delete is disabled while realtime conversion is running so the
        // worker never keeps using a removed pack. The wrapper stays
        // hoverable to explain why with a tooltip and a forbidden cursor.
        Item {
            id: deleteSlot
            width: 24
            height: 24

            Rectangle {
                anchors.fill: parent
                radius: 12
                color: Theme.flatButton
                border.width: 1
                border.color: Theme.flatBorderStrong
                opacity: root.canInteract ? 1.0 : 0.72
            }

            HoverHandler {
                id: deleteSlotPointer
                cursorShape: root.canInteract ? Qt.PointingHandCursor : Qt.ForbiddenCursor
            }

            AppIconButton {
                id: deleteButton
                anchors.fill: parent
                size: 24
                radius: 12
                iconSize: 13
                iconName: "trash"
                danger: true
                enabled: root.canInteract
                tooltip: qsTr("删除")
                accessibleName: qsTr("删除") + " " + root.displayName
                focusPolicy: Qt.StrongFocus
                onClicked: {
                    if (root.previewingThis)
                        realtimeController.stopPreview()
                    root.deleteRequested(root.packId, root.displayName)
                }
            }

            Tooltip {
                anchorItem: deleteSlot
                showDelay: 220
                showOnFocus: false
                text: root.canInteract ? "" : qsTr("正在变声中，请先停止变声再删除")
            }
        }
    }
}