import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1120
    height: 720
    minimumWidth: 760
    minimumHeight: 500
    visible: true
    title: "Omakit"
    color: theme.background
    font.family: theme.fontFamily
    font.pixelSize: theme.textSize

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft

    // Single mode property driving the right-pane StackLayout (0 = Manage, 1 = Walkthrough).
    property int mode: 0
    property bool contentReady: false
    property bool forceQuit: false

    // Single-key shortcuts are disabled whenever a text field or modal dialog owns input.
    readonly property bool typing: filterBar.searchFocused || dialogs.anyOpen

    // Keep root content hidden briefly until Hyprland finishes initial window sizing
    // (prevents first-frame layout jumps while staying instant offscreen).
    Timer {
        id: settleTimer
        interval: 40
        running: true
        repeat: false
        onTriggered: win.contentReady = true
    }
    onWidthChanged: if (!contentReady) settleTimer.restart()
    onHeightChanged: if (!contentReady) settleTimer.restart()

    onClosing: function(close) {
        if (!win.forceQuit && (backend.hasRunningJobs || backend.hasQueuedJobs)) {
            close.accepted = false
            dialogs.openQuitConfirm()
        }
    }

    function enterWalkthrough() {
        backend.startWalkthrough()
        win.mode = 1
    }

    function exitWalkthrough() {
        backend.stopWalkthrough()
        win.mode = 0
    }

    function requestQuit() {
        if (backend.hasRunningJobs || backend.hasQueuedJobs) {
            dialogs.openQuitConfirm()
        } else {
            win.forceQuit = true
            Qt.quit()
        }
    }

    // Shared reactive palette, typography ramp, and localized formatting helpers.
    QtObject {
        id: themeUi

        readonly property string lang: translator.language
        readonly property string uiFont: theme.fontFamily
        readonly property string monoFont: theme.fontFamily

        readonly property color surfaceColor: theme.colors.lighter_background !== undefined
                                              ? theme.colors.lighter_background
                                              : Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, theme.light ? 0.03 : 0.04)
        readonly property color cardColor: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, theme.light ? 0.03 : 0.035)
        readonly property color controlFill: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, theme.light ? 0.035 : 0.04)
        readonly property color controlBorder: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, theme.light ? 0.20 : 0.16)
        readonly property color recessedColor: theme.colors.dark_background !== undefined
                                               ? theme.colors.dark_background
                                               : Qt.rgba(0, 0, 0, theme.light ? 0.045 : 0.26)
        readonly property color borderColor: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, theme.light ? 0.14 : 0.12)
        readonly property color subtleFill: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, theme.light ? 0.055 : 0.065)
        readonly property color secondaryText: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.72)
        readonly property color tertiaryText: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.52)
        readonly property color greenColor: theme.colors.green !== undefined ? theme.colors.green : "#9ece6a"
        readonly property color redColor: theme.colors.red !== undefined ? theme.colors.red : "#f7768e"
        readonly property color yellowColor: theme.colors.yellow !== undefined ? theme.colors.yellow : "#e0af68"
        readonly property color cyanColor: theme.colors.cyan !== undefined ? theme.colors.cyan : "#7dcfff"
        readonly property color selectionColor: theme.colors.selection !== undefined
                                                ? theme.colors.selection
                                                : Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.22)
        readonly property int pillRadius: Math.min(4, theme.radius)
        readonly property real pillAlpha: theme.light ? 0.14 : 0.16

        readonly property int fontMicro: Math.max(9, theme.textSize - 2)
        readonly property int fontCaption: Math.max(10, theme.textSize - 1)
        readonly property int fontMono: theme.textSize
        readonly property int fontBody: theme.textSize
        readonly property int fontRowTitle: theme.textSize + 1
        readonly property int fontHeading: theme.textSize + 3
        readonly property int fontHero: theme.textSize + 7

        function alpha(c, a) {
            return Qt.rgba(c.r, c.g, c.b, a)
        }

        function contrastFor(c) {
            const lin = function(v) { return v <= 0.04045 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4) }
            const lum = 0.2126 * lin(c.r) + 0.7152 * lin(c.g) + 0.0722 * lin(c.b)
            return lum > 0.179 ? "#000000" : "#ffffff"
        }

        function formatNumber(n) {
            void themeUi.lang
            return Number(n).toLocaleString(Qt.locale(), "f", 0)
        }

        function formatTimestamp(iso) {
            void themeUi.lang
            if (!iso)
                return ""
            const dt = new Date(iso)
            if (isNaN(dt.getTime()))
                return iso
            return dt.toLocaleString(Qt.locale(), Locale.ShortFormat)
        }

        function categoryLabel(cat) {
            void themeUi.lang
            if (cat === "") return qsTr("All categories")
            if (cat === "packages") return qsTr("Packages")
            if (cat === "plugins") return qsTr("Plugins")
            if (cat === "binaries") return qsTr("Binaries")
            if (cat === "themes") return qsTr("Themes")
            if (cat === "configs") return qsTr("Configs")
            if (cat === "webapps") return qsTr("Web Apps")
            if (cat === "services") return qsTr("Services")
            if (cat === "defaults") return qsTr("Defaults")
            if (cat === "system") return qsTr("System")
            if (cat === "ai_agents") return qsTr("AI Models")
            if (cat === "hooks") return qsTr("Hooks")
            if (cat === "external_software") return qsTr("External")
            if (cat === "languages") return qsTr("Languages")
            if (cat === "composite_stacks") return qsTr("Composite Stack")
            return cat
        }

        function portabilityLabel(port) {
            void themeUi.lang
            if (port === "portable") return qsTr("Portable")
            if (port === "personal") return qsTr("Personal")
            if (port === "machine-specific") return qsTr("Machine")
            return port
        }

        function portabilityColor(port) {
            if (port === "portable") return theme.accent
            if (port === "personal") return themeUi.yellowColor
            return themeUi.cyanColor
        }

        function statusLabel(liveStatus, active, isStack) {
            void themeUi.lang
            if (!isStack && active === false && liveStatus === "installed")
                return qsTr("Inactive")
            if (liveStatus === "installed") return qsTr("Installed")
            if (liveStatus === "not_installed") return qsTr("Missing")
            if (liveStatus === "differs") return qsTr("Differs")
            if (liveStatus === "removed_from_stock") return qsTr("Removed")
            if (liveStatus === "manual_only") return qsTr("Manual")
            return qsTr("Unknown")
        }

        function statusColor(liveStatus, active, isStack) {
            if (!isStack && active === false && liveStatus === "installed")
                return themeUi.secondaryText
            if (liveStatus === "installed") return themeUi.greenColor
            if (liveStatus === "not_installed") return theme.accent
            if (liveStatus === "differs") return themeUi.yellowColor
            if (liveStatus === "removed_from_stock") return themeUi.redColor
            return themeUi.secondaryText
        }

        function actionLabel(kind) {
            void themeUi.lang
            if (kind === "install") return qsTr("Install")
            if (kind === "uninstall") return qsTr("Uninstall / Revert")
            if (kind === "disable") return qsTr("Disable")
            if (kind === "restore_stock") return qsTr("Restore Stock")
            return qsTr("Manual")
        }
    }

    // --- Window-Scoped Keyboard Shortcuts (never Qt.ApplicationShortcut) ---
    Shortcut { sequence: "J"; enabled: !win.typing; onActivated: itemListPane.moveSelection(1) }
    Shortcut { sequence: "Down"; enabled: !win.typing; onActivated: itemListPane.moveSelection(1) }
    Shortcut { sequence: "K"; enabled: !win.typing; onActivated: itemListPane.moveSelection(-1) }
    Shortcut { sequence: "Up"; enabled: !win.typing; onActivated: itemListPane.moveSelection(-1) }
    Shortcut { sequence: "G"; enabled: !win.typing; onActivated: itemListPane.jumpToEdge(false) }
    Shortcut { sequence: "Home"; enabled: !win.typing; onActivated: itemListPane.jumpToEdge(false) }
    Shortcut { sequence: "Shift+G"; enabled: !win.typing; onActivated: itemListPane.jumpToEdge(true) }
    Shortcut { sequence: "End"; enabled: !win.typing; onActivated: itemListPane.jumpToEdge(true) }

    Shortcut { sequence: "Space"; enabled: !win.typing; onActivated: itemListPane.toggleCurrentQueued() }
    Shortcut {
        sequence: "Return"
        enabled: !win.typing
        onActivated: win.mode === 0 ? detailPane.triggerPrimaryAction() : walkthroughCard.toggleInspect()
    }
    Shortcut {
        sequence: "Enter"
        enabled: !win.typing
        onActivated: win.mode === 0 ? detailPane.triggerPrimaryAction() : walkthroughCard.toggleInspect()
    }

    Shortcut {
        sequence: "/"
        enabled: !win.typing
        onActivated: {
            if (win.mode === 1)
                win.exitWalkthrough()
            filterBar.focusSearch()
        }
    }
    Shortcut {
        sequence: "Ctrl+F"
        enabled: !dialogs.anyOpen
        onActivated: {
            if (win.mode === 1)
                win.exitWalkthrough()
            filterBar.focusSearch()
        }
    }

    Shortcut { sequence: "1"; enabled: !win.typing; onActivated: backend.showPortable = !backend.showPortable }
    Shortcut { sequence: "2"; enabled: !win.typing; onActivated: backend.showPersonal = !backend.showPersonal }
    Shortcut { sequence: "3"; enabled: !win.typing; onActivated: backend.showMachineSpecific = !backend.showMachineSpecific }
    Shortcut { sequence: "0"; enabled: !win.typing; onActivated: backend.resetFilters() }
    Shortcut { sequence: "T"; enabled: !win.typing && win.mode === 0; onActivated: backend.stacksScope = !backend.stacksScope }
    Shortcut { sequence: "C"; enabled: !win.typing && win.mode === 0; onActivated: filterBar.openCategoryPopup() }

    Shortcut { sequence: "W"; enabled: !win.typing; onActivated: win.mode === 0 ? win.enterWalkthrough() : win.exitWalkthrough() }
    Shortcut { sequence: "S"; enabled: !win.typing && win.mode === 1; onActivated: backend.walkthroughSkipAndNext() }
    Shortcut { sequence: "I"; enabled: !win.typing && win.mode === 1; onActivated: walkthroughCard.toggleInspect() }
    Shortcut { sequence: "B"; enabled: !win.typing && win.mode === 1; onActivated: backend.walkthroughBack() }
    Shortcut { sequence: "Backspace"; enabled: !win.typing && win.mode === 1; onActivated: backend.walkthroughBack() }
    Shortcut { sequence: "R"; enabled: !win.typing && win.mode === 1 && backend.queuedCount > 0; onActivated: queueDrawer.expanded = true }

    Shortcut { sequence: "U"; enabled: !win.typing && win.mode === 0; onActivated: detailPane.toggleCommandTab() }
    Shortcut { sequence: "E"; enabled: !win.typing; onActivated: queueDrawer.expanded = !queueDrawer.expanded }
    Shortcut { sequence: "Ctrl+Return"; enabled: !dialogs.anyOpen; onActivated: queueDrawer.requestExecuteQueue() }

    Shortcut { sequence: "Ctrl+O"; enabled: !dialogs.anyOpen; onActivated: backend.openManifestDialog() }
    Shortcut { sequence: "Ctrl+E"; enabled: !dialogs.anyOpen; onActivated: backend.exportManifestDialog() }
    Shortcut { sequence: "Ctrl+R"; enabled: !dialogs.anyOpen; onActivated: backend.refreshLiveScan() }
    Shortcut { sequence: "Ctrl+L"; enabled: !dialogs.anyOpen && backend.importedMode; onActivated: backend.returnToLocalAudit() }

    Shortcut { sequence: "?"; enabled: !filterBar.searchFocused; onActivated: dialogs.toggleHelp() }
    Shortcut { sequence: "F1"; onActivated: dialogs.toggleHelp() }
    Shortcut {
        sequence: "Escape"
        enabled: !filterBar.searchFocused
        onActivated: {
            if (dialogs.closeTopPopup())
                return
            if (queueDrawer.preflightPending) {
                queueDrawer.cancelPreflight()
                return
            }
            if (win.mode === 1) {
                win.exitWalkthrough()
                return
            }
            if (queueDrawer.expanded)
                queueDrawer.expanded = false
        }
    }
    Shortcut { sequence: "Q"; enabled: !win.typing; onActivated: win.requestQuit() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: win.requestQuit() }

    // --- Mirrored Root Layout (follows Omarchy RTL languages live) ---
    Item {
        anchors.fill: parent
        opacity: win.contentReady ? 1 : 0
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // === Top Header Bar (48px) ===
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 48
                color: themeUi.surfaceColor

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    spacing: 10

                    // Source Context Pill (This Box vs Imported Manifest)
                    Rectangle {
                        implicitWidth: sourcePillRow.implicitWidth + 18
                        implicitHeight: 28
                        radius: themeUi.pillRadius
                        color: backend.importedMode ? themeUi.alpha(theme.accent, themeUi.pillAlpha) : themeUi.controlFill
                        border.width: 1
                        border.color: backend.importedMode ? themeUi.alpha(theme.accent, 0.45) : themeUi.controlBorder

                        RowLayout {
                            id: sourcePillRow
                            anchors.centerIn: parent
                            spacing: 6

                            Rectangle {
                                Layout.preferredWidth: 7
                                Layout.preferredHeight: 7
                                radius: 4
                                color: backend.importedMode ? theme.accent : themeUi.greenColor
                            }

                            Label {
                                objectName: "sourceContextLabel"
                                text: backend.importedMode
                                      ? qsTr("Manifest: %1").arg(backend.sourceHost)
                                      : qsTr("This Box: %1").arg(backend.sourceHost)
                                font.pixelSize: themeUi.fontCaption
                                font.weight: Font.DemiBold
                                color: theme.foreground
                            }

                            Label {
                                visible: backend.importedMode
                                text: "×"
                                font.pixelSize: themeUi.fontRowTitle
                                font.bold: true
                                color: themeUi.secondaryText

                                MouseArea {
                                    anchors.fill: parent
                                    anchors.margins: -4
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: backend.returnToLocalAudit()
                                }
                            }
                        }
                    }

                    // Segmented Mode Switcher: Manage | Walkthrough
                    Rectangle {
                        implicitWidth: modeSwitchRow.implicitWidth + 4
                        implicitHeight: 28
                        radius: themeUi.pillRadius
                        color: themeUi.recessedColor
                        border.width: 1
                        border.color: themeUi.controlBorder

                        RowLayout {
                            id: modeSwitchRow
                            anchors.centerIn: parent
                            spacing: 2

                            Rectangle {
                                objectName: "modeManageBtn"
                                implicitWidth: manageLbl.implicitWidth + 16
                                implicitHeight: 24
                                radius: themeUi.pillRadius
                                color: win.mode === 0 ? theme.accent : "transparent"

                                Label {
                                    id: manageLbl
                                    anchors.centerIn: parent
                                    text: qsTr("Manage")
                                    font.family: themeUi.uiFont
                                    font.pixelSize: themeUi.fontCaption
                                    font.weight: win.mode === 0 ? Font.DemiBold : Font.Normal
                                    color: win.mode === 0 ? theme.accentForeground : themeUi.secondaryText
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: win.exitWalkthrough()
                                }
                            }

                            Rectangle {
                                objectName: "modeWalkthroughBtn"
                                implicitWidth: wtLbl.implicitWidth + 16
                                implicitHeight: 24
                                radius: themeUi.pillRadius
                                color: win.mode === 1 ? theme.accent : "transparent"

                                Label {
                                    id: wtLbl
                                    anchors.centerIn: parent
                                    text: qsTr("Walkthrough")
                                    font.family: themeUi.uiFont
                                    font.pixelSize: themeUi.fontCaption
                                    font.weight: win.mode === 1 ? Font.DemiBold : Font.Normal
                                    color: win.mode === 1 ? theme.accentForeground : themeUi.secondaryText
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: win.enterWalkthrough()
                                }
                            }
                        }
                    }

                    Item { Layout.fillWidth: true }

                    // Right Toolbar Controls (sleek OmaControl hairline buttons, pixel-aligned)
                    OmakitButton {
                        id: scanButton
                        objectName: "scanButton"
                        compact: true
                        implicitHeight: 28
                        enabled: !backend.scanning
                        text: backend.scanning ? qsTr("Scanning…") : qsTr("Scan")
                        onClicked: backend.refreshLiveScan()
                    }

                    OmakitButton {
                        compact: true
                        implicitHeight: 28
                        text: qsTr("Open")
                        onClicked: backend.openManifestDialog()
                    }

                    OmakitButton {
                        compact: true
                        implicitHeight: 28
                        text: qsTr("Export")
                        onClicked: backend.exportManifestDialog()
                    }

                    OmakitButton {
                        visible: backend.recentBackups.length > 0
                        compact: true
                        implicitHeight: 28
                        text: qsTr("Backups (%1)").arg(themeUi.formatNumber(backend.recentBackups.length))
                        onClicked: dialogs.openBackups()
                    }

                    OmakitButton {
                        id: queueHeaderBtn
                        compact: true
                        implicitHeight: 28
                        highlighted: backend.queuedCount > 0 || backend.hasRunningJobs
                        text: backend.queuedCount > 0
                              ? qsTr("Queue (%1)").arg(themeUi.formatNumber(backend.queuedCount))
                              : qsTr("Queue")
                        onClicked: queueDrawer.expanded = !queueDrawer.expanded
                    }

                    OmakitButton {
                        id: helpHeaderBtn
                        objectName: "helpHeaderBtn"
                        compact: true
                        implicitWidth: 28
                        implicitHeight: 28
                        leftPadding: 0
                        rightPadding: 0
                        text: "?"
                        font.bold: true
                        onClicked: dialogs.toggleHelp()
                    }
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: themeUi.borderColor
                }
            }

            // Non-blocking 2px background scan indicator
            ProgressBar {
                Layout.fillWidth: true
                Layout.preferredHeight: 2
                visible: backend.scanning && backend.hasData
                indeterminate: true
            }

            // Error Banner (red)
            Rectangle {
                Layout.fillWidth: true
                visible: backend.errorBanner.length > 0
                implicitHeight: errBannerRow.implicitHeight + 14
                color: themeUi.alpha(themeUi.redColor, themeUi.pillAlpha)

                RowLayout {
                    id: errBannerRow
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 14
                    anchors.topMargin: 7
                    anchors.bottomMargin: 7
                    spacing: 10

                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        font.pixelSize: themeUi.fontCaption
                        color: themeUi.redColor
                        text: backend.errorBanner
                    }

                    OmakitButton {
                        visible: backend.importedMode
                        compact: true
                        implicitHeight: 24
                        text: qsTr("Back to This Box")
                        onClicked: backend.returnToLocalAudit()
                    }

                    OmakitButton {
                        compact: true
                        implicitHeight: 24
                        text: qsTr("Retry")
                        onClicked: backend.refreshLiveScan()
                    }

                    ToolButton {
                        implicitWidth: 24
                        implicitHeight: 24
                        padding: 0
                        text: "×"
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        onClicked: backend.dismissErrorBanner()
                    }
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: themeUi.alpha(themeUi.redColor, 0.35)
                }
            }

            // Notice Banner (green / accent)
            Rectangle {
                Layout.fillWidth: true
                visible: backend.noticeBanner.length > 0
                implicitHeight: noticeBannerRow.implicitHeight + 14
                color: themeUi.alpha(themeUi.greenColor, themeUi.pillAlpha)

                RowLayout {
                    id: noticeBannerRow
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 14
                    anchors.topMargin: 7
                    anchors.bottomMargin: 7
                    spacing: 10

                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        font.pixelSize: themeUi.fontCaption
                        color: themeUi.greenColor
                        text: backend.noticeBanner
                    }

                    ToolButton {
                        implicitWidth: 24
                        implicitHeight: 24
                        padding: 0
                        text: "×"
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        onClicked: backend.dismissNoticeBanner()
                    }
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: themeUi.alpha(themeUi.greenColor, 0.35)
                }
            }

            // === Two-Pane Main Workspace ===
            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                // Left Pane: Filters + Item/Stack/Walkthrough List
                Rectangle {
                    Layout.preferredWidth: 360
                    Layout.minimumWidth: 280
                    Layout.fillHeight: true
                    color: themeUi.surfaceColor

                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 0

                        OmakitFilterBar {
                            id: filterBar
                            visible: win.mode === 0
                            Layout.fillWidth: true
                            ui: themeUi
                            onSearchSubmitted: win.contentItem.forceActiveFocus()
                            onSearchCancelled: win.contentItem.forceActiveFocus()
                        }

                        OmakitItemList {
                            id: itemListPane
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            ui: themeUi
                            mode: win.mode
                            onActivateCurrent: detailPane.triggerPrimaryAction()
                        }
                    }
                }

                // Vertical hairline divider
                Rectangle {
                    Layout.preferredWidth: 1
                    Layout.fillHeight: true
                    color: themeUi.borderColor
                }

                // Right Pane: StackLayout driven strictly by win.mode
                StackLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    currentIndex: win.mode

                    // Mode 0: Rich Detail Inspector
                    Item {
                        OmakitDetailPane {
                            id: detailPane
                            objectName: "detailPane"
                            anchors.fill: parent
                            ui: themeUi
                            rightToLeft: win.rightToLeft
                            onRequestRunAction: function(id, isStack, actionKind, title) {
                                dialogs.openConfirmAction(id, isStack, actionKind, title)
                            }
                            onRequestOpenBackups: dialogs.openBackups()
                        }
                    }

                    // Mode 1: Guided Walkthrough Decision Card
                    Item {
                        OmakitWalkthroughCard {
                            id: walkthroughCard
                            objectName: "walkthroughCard"
                            anchors.fill: parent
                            ui: themeUi
                            rightToLeft: win.rightToLeft
                            onRequestOpenQueue: queueDrawer.expanded = true
                            onRequestExitWalkthrough: win.exitWalkthrough()
                        }
                    }
                }
            }

            // === Bottom Collapsible Non-Blocking Execution Queue Drawer ===
            OmakitQueueDrawer {
                id: queueDrawer
                objectName: "queueDrawer"
                Layout.fillWidth: true
                ui: themeUi
                rightToLeft: win.rightToLeft
            }
        }
    }

    // === Modal Overlays & Dialogs ===
    OmakitDialogs {
        id: dialogs
        ui: themeUi
        rightToLeft: win.rightToLeft
        onQuitConfirmed: {
            win.forceQuit = true
            Qt.quit()
        }
    }
}
