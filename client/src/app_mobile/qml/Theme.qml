// M136: shared theme tokens for the mobile QML UI.
//
// Mirrors client/src/app_desktop/design_tokens.h so a single visual change
// can be made in two trivially-diffable files. Each page accesses tokens
// via `theme.<name>` where `theme` is the Theme instance hung off the root
// ApplicationWindow in Main.qml.
//
// Dark mode is gated by `darkMode` — set true to flip every token below
// to its dark counterpart in one place. Main.qml reads the same
// `TELEGRAM_LIKE_THEME=dark` env var the desktop app uses, and toggles
// `darkMode` accordingly so the desktop preview and the Android APK pick
// up the same theme without the QML files knowing how the choice was made.

import QtQuick

QtObject {
    id: root

    // ---- toggle ----
    property bool darkMode: false

    // ---- light palette (Telegram-like baseline; matches desktop kLightTheme) ----
    readonly property color lightAppBackground:      "#ffffff"
    readonly property color lightSurface:            "#ffffff"
    readonly property color lightSurfaceMuted:       "#f1f1f1"
    readonly property color lightChatArea:           "#dbddbb"
    readonly property color lightBorder:             "#e7e7e7"
    readonly property color lightBorderSubtle:       "#f1f1f1"
    readonly property color lightSelectionTint:      "#419fd9"
    readonly property color lightHover:              "#f1f1f1"
    readonly property color lightTextPrimary:        "#000000"
    readonly property color lightTextSecondary:      "#999999"
    readonly property color lightTextMuted:          "#999999"
    readonly property color lightOwnBubbleTop:       "#effdde"
    readonly property color lightOwnBubbleBottom:    "#effdde"
    readonly property color lightOwnBubbleText:      "#000000"
    readonly property color lightPeerBubble:         "#ffffff"
    readonly property color lightPeerBubbleText:     "#000000"
    readonly property color lightTickUnread:         "#6db566"
    readonly property color lightTickRead:           "#6db566"

    // ---- dark palette (matches desktop kDarkTheme) ----
    readonly property color darkAppBackground:       "#17212b"
    readonly property color darkSurface:             "#17212b"
    readonly property color darkSurfaceMuted:        "#232e3c"
    readonly property color darkChatArea:            "#0e1621"
    readonly property color darkBorder:              "#111921"
    readonly property color darkBorderSubtle:        "#232e3c"
    readonly property color darkSelectionTint:       "#2b5278"
    readonly property color darkHover:               "#232e3c"
    readonly property color darkTextPrimary:         "#f5f5f5"
    readonly property color darkTextSecondary:       "#708499"
    readonly property color darkTextMuted:           "#708499"
    readonly property color darkOwnBubbleTop:        "#2b5278"
    readonly property color darkOwnBubbleBottom:     "#2b5278"
    readonly property color darkOwnBubbleText:       "#e4ecf2"
    readonly property color darkPeerBubble:          "#182533"
    readonly property color darkPeerBubbleText:      "#f5f5f5"
    readonly property color darkTickUnread:          "#7da8d3"
    readonly property color darkTickRead:            "#7da8d3"

    // ---- accent colors for each palette ----
    readonly property color primary:                 darkMode ? "#2f6ea5" : "#40a7e3"
    readonly property color primaryHover:            darkMode ? "#3476ab" : "#39a5db"

    // ---- active palette (resolved from darkMode so consumers stay simple) ----
    readonly property color appBackground:    darkMode ? darkAppBackground   : lightAppBackground
    readonly property color surface:          darkMode ? darkSurface         : lightSurface
    readonly property color surfaceMuted:     darkMode ? darkSurfaceMuted    : lightSurfaceMuted
    readonly property color chatArea:         darkMode ? darkChatArea        : lightChatArea
    readonly property color border:           darkMode ? darkBorder          : lightBorder
    readonly property color borderSubtle:     darkMode ? darkBorderSubtle    : lightBorderSubtle
    readonly property color selectionTint:    darkMode ? darkSelectionTint   : lightSelectionTint
    readonly property color hover:            darkMode ? darkHover           : lightHover
    readonly property color textPrimary:      darkMode ? darkTextPrimary     : lightTextPrimary
    readonly property color textSecondary:    darkMode ? darkTextSecondary   : lightTextSecondary
    readonly property color textMuted:        darkMode ? darkTextMuted       : lightTextMuted
    readonly property color ownBubbleTop:     darkMode ? darkOwnBubbleTop    : lightOwnBubbleTop
    readonly property color ownBubbleBottom:  darkMode ? darkOwnBubbleBottom : lightOwnBubbleBottom
    readonly property color ownBubbleMetaText: darkMode ? "#e6f1ff" : "#64a85a"
    readonly property color ownBubbleAccentText: darkMode ? "#cee9ff" : "#4f9f4e"
    readonly property color ownBubbleText:    darkMode ? darkOwnBubbleText   : lightOwnBubbleText
    readonly property color peerBubble:       darkMode ? darkPeerBubble      : lightPeerBubble
    readonly property color peerBubbleText:   darkMode ? darkPeerBubbleText  : lightPeerBubbleText
    readonly property color tickUnread:       darkMode ? darkTickUnread      : lightTickUnread
    readonly property color tickRead:         darkMode ? darkTickRead        : lightTickRead
}
