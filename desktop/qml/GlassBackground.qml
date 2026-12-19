import QtQuick

// The window backdrop: the same soft blue / pink / green light blobs as the
// previous UI, with two background-only changes requested by the user:
//   1. the purple light is now rose-pink (Theme.blobPurple carries pink);
//   2. the three colour lights are no longer tied to the corners: each one
//      travels a wide, slow path across the window, so the blue, pink and
//      green fields actually exchange the centre and edges over time.
// Nothing else was added: no spheres, no ribbon, no particles, no new layout.
Item {
    id: root

    // Set false when the window is hidden or minimized so a live conversion
    // never competes with an animation nobody can see.
    property bool ambientRunning: true

    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            GradientStop { position: 0.0; color: Theme.backgroundTop }
            GradientStop { position: 0.55; color: Theme.backgroundMid }
            GradientStop { position: 1.0; color: Theme.backgroundBottom }
        }
    }

    // Blue light: leaves the upper-left, glides through the middle, visits
    // the lower half and the right-hand side, then returns. All three lights
    // share an ~84 s round trip but use different routes and phases, so the
    // backdrop never settles into fixed corner colours.
    GlassBlob {
        anchors.fill: parent
        tint: Theme.blobAccent

        SequentialAnimation on cx {
            loops: Animation.Infinite
            running: root.ambientRunning
            NumberAnimation { from: 0.20; to: 0.47; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.47; to: 0.36; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.36; to: 0.12; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.12; to: 0.22; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.22; to: 0.20; duration: 18000; easing.type: Easing.InOutSine }
        }
        SequentialAnimation on cy {
            loops: Animation.Infinite
            running: root.ambientRunning
            NumberAnimation { from: 0.18; to: 0.34; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.34; to: 0.66; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.66; to: 0.40; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.40; to: 0.72; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.72; to: 0.18; duration: 18000; easing.type: Easing.InOutSine }
        }
        SequentialAnimation on radius {
            loops: Animation.Infinite
            running: root.ambientRunning
            NumberAnimation { from: 0.60; to: 0.68; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.68; to: 0.58; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.58; to: 0.67; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.67; to: 0.59; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.59; to: 0.60; duration: 18000; easing.type: Easing.InOutSine }
        }
    }

    // Rose-pink light (formerly purple): drifts inward from the upper-right
    // through the middle, across the lower middle and back out to the right.
    GlassBlob {
        anchors.fill: parent
        tint: Theme.blobPurple

        SequentialAnimation on cx {
            loops: Animation.Infinite
            running: root.ambientRunning
            NumberAnimation { from: 0.82; to: 0.62; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.62; to: 0.76; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.76; to: 0.48; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.48; to: 0.86; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.86; to: 0.82; duration: 18000; easing.type: Easing.InOutSine }
        }
        SequentialAnimation on cy {
            loops: Animation.Infinite
            running: root.ambientRunning
            NumberAnimation { from: 0.14; to: 0.38; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.38; to: 0.70; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.70; to: 0.82; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.82; to: 0.50; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.50; to: 0.14; duration: 18000; easing.type: Easing.InOutSine }
        }
        SequentialAnimation on radius {
            loops: Animation.Infinite
            running: root.ambientRunning
            NumberAnimation { from: 0.54; to: 0.63; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.63; to: 0.53; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.53; to: 0.63; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.63; to: 0.55; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.55; to: 0.54; duration: 18000; easing.type: Easing.InOutSine }
        }
    }

    // Green light: rises from the lower-right, sweeps through the middle and
    // upper half, visits the left side, then floats back to the lower-right.
    GlassBlob {
        anchors.fill: parent
        tint: Theme.blobTeal

        SequentialAnimation on cx {
            loops: Animation.Infinite
            running: root.ambientRunning
            NumberAnimation { from: 0.78; to: 0.56; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.56; to: 0.74; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.74; to: 0.42; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.42; to: 0.20; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.20; to: 0.78; duration: 18000; easing.type: Easing.InOutSine }
        }
        SequentialAnimation on cy {
            loops: Animation.Infinite
            running: root.ambientRunning
            NumberAnimation { from: 0.84; to: 0.64; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.64; to: 0.34; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.34; to: 0.18; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.18; to: 0.56; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.56; to: 0.84; duration: 18000; easing.type: Easing.InOutSine }
        }
        SequentialAnimation on radius {
            loops: Animation.Infinite
            running: root.ambientRunning
            NumberAnimation { from: 0.58; to: 0.67; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.67; to: 0.56; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.56; to: 0.66; duration: 16000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.66; to: 0.57; duration: 17000; easing.type: Easing.InOutSine }
            NumberAnimation { from: 0.57; to: 0.58; duration: 18000; easing.type: Easing.InOutSine }
        }
    }
}
