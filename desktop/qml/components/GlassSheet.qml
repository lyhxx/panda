import QtQuick

// Flat floating surface used by dialogs, popups and confirmations. The approved
// moving blue/pink/green backdrop lives behind the window; floating surfaces
// are calm, nearly-white flat cards with a thin cool border and generous
// rounded corners. No gradients, blobs, sheen or shadows here.
Rectangle {
    id: sheet

    radius: Theme.radiusCard
    color: Theme.sheetFlat
    border.width: 1
    border.color: Theme.flatBorder
}
