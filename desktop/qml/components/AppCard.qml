import QtQuick
import QtQuick.Layouts

// Flat grouped block used by Settings. Same pale-white surface, thin border
// and rounded shape as the main window's library/console cards; children are
// laid out in a padded column so pages only provide content.
Rectangle {
    id: card

    default property alias contentData: content.data

    property int padding: Theme.space5
    property int contentSpacing: Theme.space3
    property color surface: Theme.panelStrong

    color: surface
    radius: Theme.radiusCard
    border.width: 1
    border.color: Theme.flatBorder

    implicitWidth: content.implicitWidth + padding * 2
    implicitHeight: content.implicitHeight + padding * 2

    ColumnLayout {
        id: content
        anchors.fill: parent
        anchors.margins: card.padding
        spacing: card.contentSpacing
    }
}
