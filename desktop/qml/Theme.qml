pragma Singleton

import QtQuick

// Central design tokens for the whole application.
//
// Every colour, radius, spacing step and duration lives here so the dark and
// light themes stay in sync and no control hard-codes a value. `dark` is set
// once from ThemeManager (via Main.qml) and everything else follows.
QtObject {
    id: theme

    property bool dark: true

    // ---- Brand / accents -------------------------------------------------
    readonly property color accent: dark ? "#0A84FF" : "#007AFF"
    readonly property color accentHover: dark ? "#3D9BFF" : "#0066DC"
    readonly property color accentPressed: dark ? "#0A6FD8" : "#0056C4"
    readonly property color accentText: "#FFFFFF"
    readonly property color danger: dark ? "#FF453A" : "#E0332A"
    readonly property color dangerHover: dark ? "#FF6B61" : "#C72A22"
    readonly property color warning: dark ? "#FFD60A" : "#B25000"
    readonly property color success: dark ? "#30D158" : "#1E9E45"

    // ---- Surfaces --------------------------------------------------------
    readonly property color window: dark ? "#131316" : "#ECECF0"
    readonly property color sidebar: dark ? "#1B1B1F" : "#E4E4E9"
    readonly property color content: dark ? "#17171A" : "#F6F6F9"
    readonly property color card: dark ? "#202024" : "#FFFFFF"
    readonly property color cardHover: dark ? "#26262B" : "#FFFFFF"
    readonly property color cardBorder: dark ? "#2E2E34" : "#E2E2E7"
    readonly property color separator: dark ? "#29292F" : "#E7E7EB"
    readonly property color titleBar: dark ? "#1B1B1F" : "#EDEDF2"

    // ---- Controls --------------------------------------------------------
    readonly property color control: dark ? "#2A2A30" : "#FFFFFF"
    readonly property color controlHover: dark ? "#33333A" : "#F1F1F5"
    readonly property color controlPressed: dark ? "#3A3A42" : "#E8E8EE"
    readonly property color controlBorder: dark ? "#3B3B43" : "#D4D4DA"
    readonly property color controlDisabled: dark ? "#232328" : "#EFEFF3"

    // ---- Text ------------------------------------------------------------
    // Dark-mode text is deliberately brighter: the flat dark panels are
    // translucent over a colourful backdrop, so the old greys (#A0A0A8 /
    // #6C6C74 / #55555C) dropped to ~2-3:1 contrast. Hierarchy stays intact
    // (primary > secondary > tertiary > disabled) and light mode is untouched.
    readonly property color textPrimary: dark ? "#F7F7FA" : "#1C1C1E"
    readonly property color textSecondary: dark ? "#D2D4DC" : "#6C6C72"
    readonly property color textTertiary: dark ? "#B0B3C0" : "#909098"
    readonly property color textDisabled: dark ? "#8A8D9B" : "#B0B0B6"
    readonly property color mutedText: dark ? "#C4C6D0" : "#8A8A90"

    // ---- Overlays --------------------------------------------------------
    readonly property color hoverOverlay: dark ? "#1FFFFFFF" : "#0F000000"
    readonly property color pressedOverlay: dark ? "#2EFFFFFF" : "#17000000"
    readonly property color selectedOverlay: dark ? "#260A84FF" : "#1F007AFF"
    // Kept light in the light theme: the pastel backdrop should read as a
    // blurred window behind the sheet, not as grey mud under it.
    readonly property color scrim: dark ? "#A6000000" : "#40000000"
    readonly property color tooltip: dark ? "#2C2C33" : "#2C2C33"

    // ---- Liquid glass ----------------------------------------------------
    // Approved moving backdrop: blue / pink / green light blobs on the original
    // cool pastel base. These tokens are frozen for the flat UI pass; only
    // the foreground surface tokens below are used by the new cards/controls.
    readonly property color backgroundTop: dark ? "#0C0E18" : "#EAF0FA"
    readonly property color backgroundMid: dark ? "#111327" : "#F2F0FB"
    readonly property color backgroundBottom: dark ? "#090A12" : "#E9EEF8"
    readonly property color blobAccent: dark ? "#7A0A84FF" : "#3D0A84FF"
    // Formerly purple; now a soft rose-pink in both light and dark mode.
    // The token name is kept so sheets and the window share the same light.
    readonly property color blobPurple: dark ? "#66F47CB4" : "#42F47CB4"
    readonly property color blobTeal: dark ? "#4D30D158" : "#2B30D158"
    readonly property color glass: dark ? "#14FFFFFF" : "#96FFFFFF"
    readonly property color glassStrong: dark ? "#22FFFFFF" : "#C2FFFFFF"
    readonly property color glassBorder: dark ? "#1FFFFFFF" : "#2E000000"
    readonly property color glassHighlight: dark ? "#33FFFFFF" : "#D9FFFFFF"
    readonly property color glassPill: dark ? "#1AFFFFFF" : "#A6FFFFFF"

    // A floating sheet repeats the window's backdrop: the same light blobs
    // (blobAccent/Purple/Teal) over the backdrop's palette, painted opaque.
    // A popup cannot blur what sits under it, so letting the page show
    // through only puts sharp ghosts of the avatars behind the settings text;
    // the sheet borrows the backdrop's colours instead. The three stops run a
    // shade deeper than the window's own gradient, so a short popup still
    // reads as tinted glass once the lit top edge (`sheetSheen`) is laid over
    // it rather than washing back out to white.
    readonly property color sheetTop: dark ? "#0E1120" : "#E1EBFC"
    readonly property color sheetMid: dark ? "#141731" : "#EFE9FC"
    readonly property color sheetBottom: dark ? "#0A0C15" : "#DFF1F1"
    readonly property color sheetSheen: dark ? "#26FFFFFF" : "#33FFFFFF"

    // ---- Flat UI surfaces (blue / pink / green backdrop stays unchanged) ---
    // The approved moving backdrop keeps its own tokens above. The foreground
    // is a calm flat layer of soft white cards, pale inset wells, thin borders
    // and the existing blue accent. No glass gradients, no shadows, no extra
    // hue: only alpha is used so the backdrop glows faintly around/through the
    // cards while text stays crisp.
    readonly property color panel: dark ? "#D91A1D26" : "#B8FFFFFF"
    readonly property color panelStrong: dark ? "#F21B1E27" : "#E6FFFFFF"
    readonly property color sheetFlat: dark ? "#F21A1D27" : "#EDF6FAFF"
    readonly property color inset: dark ? "#D920242E" : "#C7FFFFFF"
    readonly property color tile: dark ? "#B81D212A" : "#99FFFFFF"
    readonly property color tileHover: dark ? "#D9262B36" : "#CCFFFFFF"
    readonly property color tileSelected: dark ? "#B8232E42" : "#CCE3F0FF"
    readonly property color flatButton: dark ? "#D0262A34" : "#E6FFFFFF"
    readonly property color flatButtonHover: dark ? "#E6303540" : "#F5FFFFFF"
    readonly property color flatButtonPressed: dark ? "#F0383D49" : "#EBF0F8FF"
    readonly property color flatBorder: dark ? "#33FFFFFF" : "#1A0A2540"
    readonly property color flatBorderStrong: dark ? "#55FFFFFF" : "#330A2540"
    readonly property color accentSoft: dark ? "#260A84FF" : "#1A007AFF"
    readonly property color accentTint: dark ? "#330A84FF" : "#1F007AFF"

    // ---- Radii -----------------------------------------------------------
    readonly property int radiusWindow: 30
    readonly property int radiusCard: 24
    readonly property int radiusControl: 14
    readonly property int radiusSmall: 10
    readonly property int radiusPill: 999

    // ---- Spacing ---------------------------------------------------------
    readonly property int space1: 4
    readonly property int space2: 8
    readonly property int space3: 12
    readonly property int space4: 16
    readonly property int space5: 20
    readonly property int space6: 24
    readonly property int space7: 32

    // ---- Typography ------------------------------------------------------
    readonly property int fontCaption: 11
    readonly property int fontSmall: 12
    readonly property int fontBody: 13
    readonly property int fontTitle: 15
    readonly property int fontHeading: 18
    readonly property int fontLargeTitle: 26

    readonly property string fontFamily: "Segoe UI Variable Text, Segoe UI, Microsoft YaHei UI"

    // ---- Motion ----------------------------------------------------------
    readonly property int durFast: 110
    readonly property int durNormal: 180
    readonly property int durSlow: 260
    readonly property int easing: Easing.OutCubic
}