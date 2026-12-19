import QtQuick
import QtQuick.Controls

// Flat dark tooltip attached to a control or an item.
//
// Long text wraps at a readable maximum width (320 logical px by default) while
// short hints stay on one line. The popup is positioned in overlay coordinates,
// flips above/below depending on the window space around the anchor and is
// clamped inside the window bounds, so it is never cut off by a window edge.
// It opens on hover, on keyboard focus (never on mouse-click focus) and while
// the anchor is held down (touch long-press). The popup never takes focus.
Popup {
    id: root

    property Item anchorItem: null
    property string text: ""
    property int showDelay: 400
    property int pressDelay: 260
    // Preferred side; the tooltip flips to the other side when it does not fit.
    property bool above: false
    property bool showOnFocus: true
    property bool active: true
    property int maxWidth: 320
    property int gap: 8
    property int windowMargin: 8
    property int padX: 10
    property int padY: 6

    readonly property bool hasText: text.trim().length > 0
    readonly property bool anchorUsable: anchorItem !== null
                                        && anchorItem.visible
                                        && anchorItem.enabled !== false
    readonly property bool fallbackHovered: anchorUsable
        && (anchorItem.hovered === true || anchorItem.containsMouse === true)
    readonly property bool anchorHovered: hoverHandler.hovered || fallbackHovered
    readonly property bool anchorPressed: anchorUsable
        && (anchorItem.pressed === true || anchorItem.down === true)
    readonly property bool anchorFocused: anchorUsable && anchorItem.activeFocus === true
    readonly property bool canShow: active && anchorUsable && hasText

    // ---- Metrics --------------------------------------------------------
    readonly property real maxTextWidth: Math.max(48, availableMaxWidth - padX * 2)
    readonly property real availableMaxWidth: Math.max(96,
        Math.min(maxWidth, (overlayWidth > 0 ? overlayWidth : maxWidth) - windowMargin * 2))
    readonly property real naturalTextWidth: textMetrics.advanceWidth
    readonly property bool wraps: naturalTextWidth > maxTextWidth
    readonly property real labelWidth: Math.min(Math.ceil(naturalTextWidth) + 1, maxTextWidth)
    readonly property real bubbleWidth: labelWidth + padX * 2
    readonly property real bubbleHeight: label.implicitHeight + padY * 2

    // ---- Placement ------------------------------------------------------
    // mapToItem() is not a reactive binding, and an anchor inside a layout or
    // a scrolled view moves without changing its own width/height. Geometry is
    // therefore sampled imperatively on open and polled lightly while visible
    // (60 ms) so the bubble follows layout, scrolling and window resizes.
    property real _anchorX: 0
    property real _anchorY: 0
    property real _winWidth: 0
    property real _winHeight: 0
    readonly property real overlayWidth: _winWidth
    readonly property real overlayHeight: _winHeight
    readonly property real anchorCenterX: _anchorX + (anchorItem ? anchorItem.width : 0) / 2
    readonly property real anchorTop: _anchorY
    readonly property real anchorBottom: _anchorY + (anchorItem ? anchorItem.height : 0)
    readonly property bool roomBelow: _winHeight > 0
        && anchorBottom + gap + height + windowMargin <= _winHeight
    readonly property bool roomAbove: _winHeight > 0
        && anchorTop - gap - height - windowMargin >= 0
    readonly property bool placeAbove: above ? (roomAbove || !roomBelow)
                                            : (!roomBelow && roomAbove)
    readonly property real desiredX: Math.round(anchorCenterX - width / 2)
    readonly property real desiredY: placeAbove
        ? anchorTop - gap - height : anchorBottom + gap

    function refreshGeometry() {
        if (!root.anchorItem)
            return
        const mapped = root.anchorItem.mapToItem(null, 0, 0)
        root._anchorX = mapped.x
        root._anchorY = mapped.y
        const overlay = Overlay.overlay
        const bounds = overlay ? overlay : root.parent
        if (bounds) {
            root._winWidth = bounds.width
            root._winHeight = bounds.height
        }
    }

    // ---- Popup geometry ------------------------------------------------
    parent: Overlay.overlay
    padding: 0
    background: null
    focus: false
    modal: false
    closePolicy: Popup.NoAutoClose
    width: contentItem.implicitWidth
    height: contentItem.implicitHeight
    x: overlayWidth > 0
       ? Math.max(windowMargin,
                  Math.min(overlayWidth - width - windowMargin, desiredX))
       : desiredX
    y: overlayHeight > 0
       ? Math.max(windowMargin,
                  Math.min(overlayHeight - height - windowMargin, desiredY))
       : desiredY

    contentItem: Rectangle {
        id: bubble
        color: Theme.tooltip
        radius: 8
        border.width: 1
        border.color: "#1FFFFFFF"
        implicitWidth: root.bubbleWidth
        implicitHeight: root.bubbleHeight

        Text {
            id: label
            x: root.padX
            y: root.padY
            width: root.labelWidth
            text: root.text
            color: "#F7F7FA"
            font.pixelSize: Theme.fontSmall
            font.family: Theme.fontFamily
            wrapMode: root.wraps ? Text.WrapAtWordBoundaryOrAnywhere : Text.NoWrap
            lineHeight: 1.12
            textFormat: Text.PlainText
        }
    }

    TextMetrics {
        id: textMetrics
        font.pixelSize: Theme.fontSmall
        font.family: Theme.fontFamily
        text: root.text
    }

    // ---- State ----------------------------------------------------------
    property real _createdAt: Date.now()
    property real _lastPressAt: 0
    property bool _keyboardFocusShown: false
    property bool _pressShown: false

    function showNow() {
        if (!root.canShow || root.opened)
            return
        root.refreshGeometry()
        root.open()
    }

    function tryOpen() {
        root.showNow()
    }

    function hideNow() {
        showTimer.stop()
        pressTimer.stop()
        root._pressShown = false
        if (root.opened)
            root.close()
    }

    function handleHoverChanged() {
        if (root.anchorHovered) {
            if (!root.opened && root.canShow)
                showTimer.restart()
        } else {
            showTimer.stop()
            if (!root._keyboardFocusShown && !root.anchorPressed && !root._pressShown)
                root.hideNow()
        }
    }

    onAnchorHoveredChanged: handleHoverChanged()
    onAnchorPressedChanged: {
        if (root.anchorPressed) {
            root._lastPressAt = Date.now()
            root._keyboardFocusShown = false
            if (!root.opened && root.canShow)
                pressTimer.restart()
        } else {
            pressTimer.stop()
            if (root._pressShown) {
                root._pressShown = false
                if (!root.anchorHovered && !root._keyboardFocusShown)
                    root.hideNow()
            } else if (!root.anchorHovered && !root._keyboardFocusShown) {
                root.hideNow()
            }
        }
    }
    onAnchorFocusedChanged: {
        if (root.anchorFocused) {
            const pointerFocus = root.anchorPressed || (Date.now() - root._lastPressAt) < 450
            const justCreated = (Date.now() - root._createdAt) < 600
            if (root.showOnFocus && !pointerFocus && !justCreated) {
                root._keyboardFocusShown = true
                root.showNow()
            }
        } else {
            root._keyboardFocusShown = false
            if (!root.anchorHovered && !root.anchorPressed)
                root.hideNow()
        }
    }
    onCanShowChanged: {
        if (!root.canShow) {
            root.hideNow()
        } else if (root.anchorHovered && !root.opened && !pressTimer.running) {
            showTimer.restart()
        }
    }
    onTextChanged: {
        if (!root.hasText)
            root.hideNow()
    }
    onOpened: {
        root.refreshGeometry()
        geometryTimer.restart()
    }
    onClosed: {
        geometryTimer.stop()
        root._keyboardFocusShown = false
        root._pressShown = false
    }
    onAnchorItemChanged: hideNow()

    HoverHandler {
        id: hoverHandler
        parent: root.anchorItem
        enabled: root.active && root.anchorItem !== null
    }

    Timer {
        id: showTimer
        interval: root.showDelay
        onTriggered: {
            if (root.anchorHovered)
                root.tryOpen()
        }
    }

    Timer {
        id: geometryTimer
        interval: 60
        repeat: true
        onTriggered: root.refreshGeometry()
    }

    Timer {
        id: pressTimer
        interval: root.pressDelay
        onTriggered: {
            if (root.anchorPressed && root.canShow) {
                root._pressShown = !root.opened
                root.showNow()
            }
        }
    }
}