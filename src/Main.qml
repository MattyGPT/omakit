import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: backend.windowWidth
    height: backend.windowHeight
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

    // Single-key shortcuts are disabled whenever a text field, dropdown, or modal owns input.
    readonly property bool typing: filterBar.searchFocused
                                   || detailPane.noteFocused
                                   || filterBar.popupOpen
                                   || overviewPopup.opened
                                   || dialogs.anyOpen

    // Keep root content hidden briefly until Hyprland finishes initial window sizing
    // (prevents first-frame layout jumps while staying instant offscreen).
    Timer {
        id: settleTimer
        interval: 40
        running: true
        repeat: false
        onTriggered: win.contentReady = true
    }

    // Debounced layout geometry persistence so drags write preferences.ini once.
    Timer {
        id: layoutSaveTimer
        interval: 260
        repeat: false
        onTriggered: {
            if (!win.contentReady)
                return
            if (win.width >= 760)
                backend.windowWidth = Math.round(win.width)
            if (win.height >= 500)
                backend.windowHeight = Math.round(win.height)
            if (leftPane.width >= 260)
                backend.sidebarWidth = Math.round(leftPane.width)
            if (queueDrawer.expanded && queueDrawer.height > queueDrawer.chromeHeight + 100)
                backend.queueDrawerHeight = Math.round(queueDrawer.height - queueDrawer.chromeHeight)
        }
    }

    onWidthChanged: {
        if (!contentReady)
            settleTimer.restart()
        else
            layoutSaveTimer.restart()
    }
    onHeightChanged: {
        if (!contentReady)
            settleTimer.restart()
        else
            layoutSaveTimer.restart()
    }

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
        readonly property color rawGreenColor: theme.colors.green !== undefined ? theme.colors.green : "#9ece6a"
        readonly property color rawRedColor: theme.colors.red !== undefined ? theme.colors.red : "#f7768e"
        readonly property color rawYellowColor: theme.colors.yellow !== undefined ? theme.colors.yellow : "#e0af68"
        readonly property color rawCyanColor: theme.colors.cyan !== undefined ? theme.colors.cyan : "#7dcfff"
        readonly property color greenColor: readableSemantic(rawGreenColor)
        readonly property color redColor: readableSemantic(rawRedColor)
        readonly property color yellowColor: readableSemantic(rawYellowColor)
        readonly property color cyanColor: readableSemantic(rawCyanColor)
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

        function readableSemantic(c) {
            if (!theme.light)
                return c
            const lin = function(v) { return v <= 0.04045 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4) }
            const lum = 0.2126 * lin(c.r) + 0.7152 * lin(c.g) + 0.0722 * lin(c.b)
            if (lum > 0.34)
                return Qt.darker(c, 1.38)
            if (lum > 0.24)
                return Qt.darker(c, 1.18)
            return c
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

        function formatBytes(bytes) {
            void themeUi.lang
            const b = Number(bytes || 0)
            if (b < 1024)
                return qsTr("%1 B").arg(formatNumber(b))
            if (b < 1024 * 1024)
                return qsTr("%1 KB").arg((b / 1024).toLocaleString(Qt.locale(), "f", 1))
            if (b < 1024 * 1024 * 1024)
                return qsTr("%1 MB").arg((b / (1024 * 1024)).toLocaleString(Qt.locale(), "f", 1))
            return qsTr("%1 GB").arg((b / (1024 * 1024 * 1024)).toLocaleString(Qt.locale(), "f", 2))
        }

        function formatDurationMs(ms) {
            void themeUi.lang
            const v = Number(ms || 0)
            if (v <= 0)
                return ""
            if (v < 1000)
                return qsTr("<1s")
            if (v < 10000)
                return qsTr("%1s").arg((v / 1000).toLocaleString(Qt.locale(), "f", 1))
            const secs = Math.round(v / 1000)
            if (secs < 60)
                return qsTr("%1s").arg(formatNumber(secs))
            const mins = Math.floor(secs / 60)
            const rem = secs % 60
            return qsTr("%1m %2s").arg(formatNumber(mins)).arg(formatNumber(rem))
        }

        function colorToHex(c) {
            const ch = function(v) {
                const n = Math.max(0, Math.min(255, Math.round(v * 255)))
                return (n < 16 ? "0" : "") + n.toString(16)
            }
            return "#" + ch(c.r) + ch(c.g) + ch(c.b)
        }

        function blendHex(base, tint, ratio) {
            const r = base.r * (1 - ratio) + tint.r * ratio
            const g = base.g * (1 - ratio) + tint.g * ratio
            const b = base.b * (1 - ratio) + tint.b * ratio
            return colorToHex(Qt.rgba(r, g, b, 1))
        }

        function escapeHtml(s) {
            return String(s)
                   .replace(/&/g, "&amp;")
                   .replace(/</g, "&lt;")
                   .replace(/>/g, "&gt;")
                   .replace(/"/g, "&quot;")
        }

        function diffToRichHtml(diffText, maxLines) {
            if (!diffText)
                return ""
            const rawLines = String(diffText).split("\n")
            const limit = (maxLines && maxLines > 0 && rawLines.length > maxLines) ? maxLines : rawLines.length
            const base = theme.background
            const addBg = blendHex(base, themeUi.rawGreenColor, theme.light ? 0.14 : 0.16)
            const delBg = blendHex(base, themeUi.rawRedColor, theme.light ? 0.14 : 0.16)
            const addFg = colorToHex(themeUi.greenColor)
            const delFg = colorToHex(themeUi.redColor)
            const hunkFg = colorToHex(themeUi.cyanColor)
            const hdrFg = colorToHex(themeUi.secondaryText)
            const normFg = colorToHex(theme.foreground)

            const parts = []
            for (let i = 0; i < limit; ++i) {
                const line = rawLines[i]
                const safe = line.length === 0 ? "&nbsp;" : escapeHtml(line)
                if (line.startsWith("+") && !line.startsWith("+++")) {
                    parts.push("<div style=\"white-space:pre-wrap;background-color:" + addBg + ";color:" + addFg + ";padding:0 4px;\">" + safe + "</div>")
                } else if (line.startsWith("-") && !line.startsWith("---")) {
                    parts.push("<div style=\"white-space:pre-wrap;background-color:" + delBg + ";color:" + delFg + ";padding:0 4px;\">" + safe + "</div>")
                } else if (line.startsWith("@@")) {
                    parts.push("<div style=\"white-space:pre-wrap;color:" + hunkFg + ";font-weight:600;padding:1px 4px;\">" + safe + "</div>")
                } else if (line.startsWith("---") || line.startsWith("+++")) {
                    parts.push("<div style=\"white-space:pre-wrap;color:" + hdrFg + ";font-weight:600;padding:0 4px;\">" + safe + "</div>")
                } else {
                    parts.push("<div style=\"white-space:pre-wrap;color:" + normFg + ";padding:0 4px;\">" + safe + "</div>")
                }
            }
            return parts.join("")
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

        function formatRelativeTime(iso) {
            void themeUi.lang
            if (!iso)
                return ""
            const dt = new Date(iso)
            if (isNaN(dt.getTime()))
                return iso
            const now = new Date()
            const diffMs = now.getTime() - dt.getTime()
            if (diffMs < 0)
                return dt.toLocaleDateString(Qt.locale(), Locale.ShortFormat)
            const mins = Math.floor(diffMs / 60000)
            if (mins < 2)
                return qsTr("Just now")
            if (mins < 60)
                return qsTr("%Ln min ago", "", mins)
            const hours = Math.floor(mins / 60)
            if (hours < 24)
                return qsTr("%Ln hr ago", "", hours)
            const days = Math.floor(hours / 24)
            if (days === 1)
                return qsTr("Yesterday")
            if (days < 14)
                return qsTr("%Ln days ago", "", days)
            if (dt.getFullYear() === now.getFullYear())
                return Qt.formatDate(dt, "MMM d")
            return dt.toLocaleDateString(Qt.locale(), Locale.ShortFormat)
        }

        function formatDeltaBadge(machineIso, manifestIso, driftDir) {
            void themeUi.lang
            if (driftDir === "in_sync")
                return qsTr("In sync")
            const m1 = machineIso ? new Date(machineIso) : null
            const m2 = manifestIso ? new Date(manifestIso) : null
            let span = ""
            if (m1 && m2 && !isNaN(m1.getTime()) && !isNaN(m2.getTime())) {
                const absMins = Math.max(1, Math.round(Math.abs(m1.getTime() - m2.getTime()) / 60000))
                if (absMins < 60)
                    span = qsTr("%1m").arg(formatNumber(absMins))
                else if (absMins < 1440)
                    span = qsTr("%1h").arg(formatNumber(Math.round(absMins / 60)))
                else if (absMins < 1440 * 21)
                    span = qsTr("%1d").arg(formatNumber(Math.round(absMins / 1440)))
                else
                    span = qsTr("%1w").arg(formatNumber(Math.round(absMins / (1440 * 7))))
            }
            if (driftDir === "machine_newer")
                return span ? qsTr("Machine newer (+%1)").arg(span) : qsTr("Machine newer")
            if (driftDir === "manifest_newer")
                return span ? qsTr("Manifest newer (+%1)").arg(span) : qsTr("Manifest newer")
            if (driftDir === "only_machine")
                return qsTr("Only on machine")
            if (driftDir === "only_manifest")
                return qsTr("Only in manifest")
            return ""
        }

        function sortModeLabel(mode) {
            void themeUi.lang
            if (mode === "machine_modified") return qsTr("Machine Modified")
            if (mode === "machine_added") return qsTr("Machine Added")
            if (mode === "manifest_updated") return qsTr("Manifest Updated")
            if (mode === "manifest_order") return qsTr("Manifest Order")
            if (mode === "status") return qsTr("Status / Drift")
            if (mode === "category") return qsTr("Category")
            if (mode === "name") return qsTr("Name")
            if (mode === "risk") return qsTr("Impact / Risk")
            if (mode === "source") return qsTr("Source")
            return mode
        }

        function sectionGroupLabel(key) {
            void themeUi.lang
            if (key === "") return ""
            if (key === "today") return qsTr("Today")
            if (key === "yesterday") return qsTr("Yesterday")
            if (key === "this_week") return qsTr("This Week")
            if (key === "this_month") return qsTr("This Month")
            if (key === "older") return qsTr("Older")
            if (key === "unrecorded") return qsTr("Unrecorded")
            if (key === "high_risk") return qsTr("High Risk")
            if (key === "manual") return qsTr("Manual")
            if (key === "elevated") return qsTr("Elevated (root)")
            if (key === "safe") return qsTr("Standard")
            if (key === "installed" || key === "not_installed" || key === "differs"
                || key === "removed_from_stock" || key === "manual_only" || key === "unknown")
                return statusLabel(key, true, false)
            const catLbl = categoryLabel(key)
            if (catLbl !== key)
                return catLbl
            return sourceTypeLabel(key)
        }

        function timestampSourceLabel(src) {
            void themeUi.lang
            if (src === "pacman_log_install") return qsTr("Installed via pacman")
            if (src === "pacman_log_upgrade") return qsTr("Upgraded via pacman")
            if (src === "pacman_log_remove") return qsTr("Removed via pacman")
            if (src === "pacman_db") return qsTr("Pacman package database")
            if (src === "file_mtime") return qsTr("File modified time")
            if (src === "git_head_mtime") return qsTr("Git repository HEAD")
            if (src === "git_dirty_mtime") return qsTr("Uncommitted local git edit")
            if (src === "systemd_wants_symlink") return qsTr("Systemd unit enabled")
            if (src === "mise_install_dir") return qsTr("Mise runtime directory")
            return qsTr("Detected locally")
        }

        function sourceTypeLabel(src) {
            void themeUi.lang
            if (src === "pacman-arch") return qsTr("Arch Repo")
            if (src === "pacman-omarchy") return qsTr("Omarchy Repo")
            if (src === "pacman-aur") return qsTr("AUR")
            if (src === "omarchy-config") return qsTr("Config File")
            if (src === "omarchy-default") return qsTr("Omarchy Default")
            if (src === "git-plugin") return qsTr("Git Plugin")
            if (src === "local-plugin") return qsTr("Local Plugin")
            if (src === "git-theme") return qsTr("Git Theme")
            if (src === "local-theme") return qsTr("Local Theme")
            if (src === "systemd-user") return qsTr("User Service")
            if (src === "systemd-system") return qsTr("System Service")
            if (src === "mise") return qsTr("Mise Runtime")
            if (src === "local-binary") return qsTr("Local Binary")
            if (src === "webapp") return qsTr("Web App")
            if (src === "hook") return qsTr("Hook")
            if (src === "flatpak") return qsTr("Flatpak")
            if (src === "user-font") return qsTr("User Font")
            return src
        }

        function subcategoryLabel(sub) {
            void themeUi.lang
            if (sub === "arch-repo") return qsTr("Arch Repo")
            if (sub === "omarchy-repo") return qsTr("Omarchy Repo")
            if (sub === "aur") return qsTr("AUR")
            if (sub === "removed-stock") return qsTr("Removed Stock")
            if (sub === "legacy-omarchy-iso") return qsTr("Legacy ISO")
            if (sub === "git-plugin") return qsTr("Git Plugin")
            if (sub === "local-plugin") return qsTr("Local Plugin")
            if (sub === "git-theme") return qsTr("Git Theme")
            if (sub === "local-theme") return qsTr("Local Theme")
            if (sub === "user") return qsTr("User")
            if (sub === "system") return qsTr("System")
            if (sub === "flatpak") return qsTr("Flatpak")
            if (sub === "user-font") return qsTr("User Font")
            return sub
        }

        function localizedSubtitle(isStack, category, subcategory, version, stockVal, currentVal,
                                   installedCount, memberCount, fallbackSubtitle) {
            void themeUi.lang
            if (isStack) {
                if (memberCount > 0)
                    return qsTr("Stack · %1 / %2").arg(formatNumber(installedCount)).arg(formatNumber(memberCount))
                return qsTr("Composite Stack")
            }
            const arrow = win.rightToLeft ? "←" : "→"
            if (category === "defaults" && stockVal && currentVal)
                return qsTr("%1 · %2 %3 %4").arg(categoryLabel(category)).arg(stockVal).arg(arrow).arg(currentVal)
            if (version && subcategory)
                return qsTr("%1 · %2").arg(subcategoryLabel(subcategory)).arg(version)
            if (subcategory)
                return qsTr("%1 · %2").arg(categoryLabel(category)).arg(subcategoryLabel(subcategory))
            if (category)
                return categoryLabel(category)
            return fallbackSubtitle || ""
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
            if (cat === "fonts") return qsTr("Fonts")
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
    Shortcut { sequence: "PgDown"; enabled: !win.typing; onActivated: itemListPane.moveSelection(8) }
    Shortcut { sequence: "PgUp"; enabled: !win.typing; onActivated: itemListPane.moveSelection(-8) }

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
    Shortcut { sequence: "O"; enabled: !win.typing && win.mode === 0; onActivated: filterBar.openSortPopup() }
    Shortcut { sequence: "Shift+O"; enabled: !win.typing && win.mode === 0; onActivated: backend.toggleSortDirection() }

    Shortcut { sequence: "W"; enabled: !win.typing; onActivated: win.mode === 0 ? win.enterWalkthrough() : win.exitWalkthrough() }
    Shortcut { sequence: "S"; enabled: !win.typing && win.mode === 1; onActivated: backend.walkthroughSkipAndNext() }
    Shortcut { sequence: "I"; enabled: !win.typing && win.mode === 1; onActivated: walkthroughCard.toggleInspect() }
    Shortcut { sequence: "B"; enabled: !win.typing && win.mode === 1; onActivated: backend.walkthroughBack() }
    Shortcut { sequence: "Backspace"; enabled: !win.typing && win.mode === 1; onActivated: backend.walkthroughBack() }
    Shortcut { sequence: "R"; enabled: !win.typing && win.mode === 1 && backend.queuedCount > 0; onActivated: queueDrawer.expanded = true }

    Shortcut { sequence: "U"; enabled: !win.typing && win.mode === 0; onActivated: detailPane.toggleCommandTab() }
    Shortcut { sequence: "Y"; enabled: !win.typing && win.mode === 0; onActivated: detailPane.copyCommands() }
    Shortcut { sequence: "Ctrl+A"; enabled: !win.typing && win.mode === 0; onActivated: backend.selectAllVisible() }
    Shortcut { sequence: "H"; enabled: !win.typing; onActivated: dialogs.openHistoryBackups(backend.recentBackups.length > 0 ? 0 : 1, "") }
    Shortcut { sequence: "E"; enabled: !win.typing; onActivated: queueDrawer.expanded = !queueDrawer.expanded }
    Shortcut { sequence: "Ctrl+Return"; enabled: !dialogs.anyOpen; onActivated: queueDrawer.requestExecuteQueue() }

    Shortcut { sequence: "Ctrl+O"; enabled: !dialogs.anyOpen; onActivated: backend.openManifestDialog() }
    Shortcut { sequence: "Ctrl+E"; enabled: !dialogs.anyOpen; onActivated: dialogs.openExportSheet() }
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
            if (overviewPopup.opened) {
                overviewPopup.close()
                return
            }
            if (filterBar.popupOpen) {
                filterBar.closePopups()
                return
            }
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

                    // Source Context Pill (This Box vs Imported Manifest) — clickable for Machine Overview
                    Rectangle {
                        id: sourcePill
                        objectName: "sourceContextPill"
                        Layout.maximumWidth: Math.max(180, Math.min(340, win.width - 540))
                        implicitWidth: Math.min(Layout.maximumWidth, sourcePillRow.implicitWidth + 18)
                        implicitHeight: 28
                        radius: themeUi.pillRadius
                        color: {
                            if (overviewPopup.opened)
                                return themeUi.alpha(theme.accent, themeUi.pillAlpha + 0.06)
                            if (backend.importedMode)
                                return sourcePillHover.hovered
                                       ? themeUi.alpha(theme.accent, themeUi.pillAlpha + 0.04)
                                       : themeUi.alpha(theme.accent, themeUi.pillAlpha)
                            return sourcePillHover.hovered ? themeUi.subtleFill : themeUi.controlFill
                        }
                        border.width: 1
                        border.color: (backend.importedMode || overviewPopup.opened)
                                      ? themeUi.alpha(theme.accent, 0.45)
                                      : themeUi.controlBorder

                        HoverHandler { id: sourcePillHover }

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: overviewPopup.opened ? overviewPopup.close() : overviewPopup.open()
                        }

                        ToolTip.visible: sourcePillHover.hovered && !overviewPopup.opened
                        ToolTip.delay: 450
                        ToolTip.text: backend.sourceTimestamp
                                      ? qsTr("Machine overview · %1").arg(themeUi.formatTimestamp(backend.sourceTimestamp))
                                      : qsTr("Click for machine overview")

                        RowLayout {
                            id: sourcePillRow
                            anchors.fill: parent
                            anchors.leftMargin: 9
                            anchors.rightMargin: 9
                            spacing: 6

                            Rectangle {
                                Layout.preferredWidth: 7
                                Layout.preferredHeight: 7
                                radius: 4
                                color: (backend.importedMode && backend.manifestDirty)
                                       ? themeUi.yellowColor
                                       : (backend.importedMode ? theme.accent : themeUi.greenColor)
                            }

                            Label {
                                objectName: "sourceContextLabel"
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                                text: backend.importedMode
                                      ? qsTr("Manifest: %1").arg(backend.sourceHost)
                                      : qsTr("This Box: %1").arg(backend.sourceHost)
                                font.pixelSize: themeUi.fontCaption
                                font.weight: Font.DemiBold
                                color: theme.foreground
                            }

                            // Compact Bundle indicator pill when viewing a .omakit-bundle.tar.zst archive
                            Rectangle {
                                objectName: "bundleModeBadge"
                                visible: backend.importedMode && backend.isBundleMode
                                implicitWidth: bdlLbl.implicitWidth + 8
                                implicitHeight: 16
                                radius: themeUi.pillRadius
                                color: themeUi.alpha(themeUi.cyanColor, themeUi.pillAlpha)
                                border.width: 1
                                border.color: themeUi.alpha(themeUi.cyanColor, 0.4)

                                Label {
                                    id: bdlLbl
                                    anchors.centerIn: parent
                                    text: qsTr("Bundle")
                                    font.pixelSize: themeUi.fontMicro
                                    font.weight: Font.DemiBold
                                    color: themeUi.cyanColor
                                }
                            }

                            // Subtle unsaved changes dot when local tweaks were pulled into open manifest
                            Label {
                                visible: backend.importedMode && backend.manifestDirty
                                text: "●"
                                font.pixelSize: themeUi.fontMicro
                                color: themeUi.yellowColor
                            }

                            Label {
                                visible: backend.sourceTimestamp.length > 0 && win.width >= 960
                                text: themeUi.formatRelativeTime(backend.sourceTimestamp)
                                font.pixelSize: themeUi.fontMicro
                                color: themeUi.tertiaryText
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
                                    onClicked: function(mouse) {
                                        mouse.accepted = true
                                        overviewPopup.close()
                                        backend.returnToLocalAudit()
                                    }
                                }
                            }
                        }
                    }

                    // Crisp Save Manifest CTA when imported manifest/bundle has pulled updates
                    OmakitButton {
                        id: saveManifestHeaderBtn
                        objectName: "saveManifestHeaderBtn"
                        visible: backend.importedMode && backend.manifestDirty
                        compact: true
                        highlighted: true
                        implicitHeight: 28
                        text: qsTr("Save Manifest")
                        onClicked: backend.saveOpenManifest()
                        ToolTip.visible: hovered
                        ToolTip.delay: 400
                        ToolTip.text: qsTr("Write pulled machine changes back to the open manifest")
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
                        ToolTip.visible: hovered
                        ToolTip.delay: 450
                        ToolTip.text: qsTr("Re-scan live system (Ctrl+R)")
                    }

                    OmakitButton {
                        compact: true
                        implicitHeight: 28
                        text: qsTr("Open")
                        onClicked: backend.openManifestDialog()
                        ToolTip.visible: hovered
                        ToolTip.delay: 450
                        ToolTip.text: qsTr("Open manifest (.json) or setup bundle (.tar.zst) (Ctrl+O)")
                    }

                    OmakitButton {
                        objectName: "exportHeaderBtn"
                        compact: true
                        implicitHeight: 28
                        text: qsTr("Export")
                        onClicked: dialogs.openExportSheet()
                        ToolTip.visible: hovered
                        ToolTip.delay: 450
                        ToolTip.text: qsTr("Export manifest or portable setup bundle (Ctrl+E)")
                    }

                    OmakitButton {
                        id: historyHeaderBtn
                        objectName: "historyHeaderBtn"
                        compact: true
                        implicitHeight: 28
                        text: backend.recentBackups.length > 0
                              ? qsTr("History (%1)").arg(themeUi.formatNumber(backend.recentBackups.length))
                              : qsTr("History")
                        onClicked: dialogs.openHistoryBackups(backend.recentBackups.length > 0 ? 0 : 1, "")
                        ToolTip.visible: hovered
                        ToolTip.delay: 450
                        ToolTip.text: qsTr("Backups & activity history (H)")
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
                        ToolTip.visible: hovered
                        ToolTip.delay: 450
                        ToolTip.text: qsTr("Expand or collapse Execution Queue (E)")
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
                        ToolTip.visible: hovered
                        ToolTip.delay: 450
                        ToolTip.text: qsTr("Keyboard shortcuts (?)")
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

            // === Resizable Two-Pane Workspace + Resizable Queue Drawer (SplitView) ===
            SplitView {
                id: workspaceSplit
                Layout.fillWidth: true
                Layout.fillHeight: true
                orientation: Qt.Vertical

                handle: Rectangle {
                    implicitHeight: queueDrawer.expanded ? 5 : 1
                    color: "transparent"

                    Rectangle {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width
                        height: 1
                        color: (queueDrawer.expanded && (SplitHandle.hovered || SplitHandle.pressed))
                               ? theme.accent
                               : themeUi.borderColor
                    }
                }

                SplitView {
                    id: mainSplit
                    SplitView.fillHeight: true
                    SplitView.minimumHeight: 180
                    orientation: Qt.Horizontal

                    handle: Rectangle {
                        implicitWidth: 5
                        color: "transparent"

                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: 1
                            height: parent.height
                            color: (SplitHandle.hovered || SplitHandle.pressed)
                                   ? theme.accent
                                   : themeUi.borderColor
                        }
                    }

                    // Left Pane: Filters + Item/Stack/Walkthrough List
                    Rectangle {
                        id: leftPane
                        SplitView.preferredWidth: backend.sidebarWidth
                        SplitView.minimumWidth: 280
                        SplitView.maximumWidth: 560
                        color: themeUi.surfaceColor
                        onWidthChanged: if (win.contentReady) layoutSaveTimer.restart()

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

                    // Right Pane: StackLayout driven strictly by win.mode
                    StackLayout {
                        SplitView.fillWidth: true
                        SplitView.minimumWidth: 400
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
                                onRequestOpenBackups: dialogs.openHistoryBackups(0, "")
                                onRequestPreviewBackup: function(backupId) {
                                    dialogs.openHistoryBackups(0, backupId)
                                }
                                onNoteEditingDone: win.contentItem.forceActiveFocus()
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
                    SplitView.preferredHeight: expanded ? (chromeHeight + backend.queueDrawerHeight) : chromeHeight
                    SplitView.minimumHeight: expanded ? (chromeHeight + 140) : chromeHeight
                    SplitView.maximumHeight: expanded
                                             ? Math.max(chromeHeight + 160, Math.min(chromeHeight + 560, workspaceSplit.height - 180))
                                             : chromeHeight
                    ui: themeUi
                    rightToLeft: win.rightToLeft
                    onHeightChanged: if (win.contentReady && expanded) layoutSaveTimer.restart()
                }
            }
        }
    }

    // === Machine Overview Popover (triggered by clicking top-left Source Pill) ===
    Popup {
        id: overviewPopup
        objectName: "overviewPopup"
        x: win.rightToLeft ? Math.max(12, win.width - width - 12) : 12
        y: 52
        width: Math.min(440, win.width - 24)
        modal: false
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: 16
        font.family: themeUi.uiFont

        readonly property var ov: backend.overviewSummary || ({})
        readonly property var categoryRows: {
            const byCat = ov.byCategory || ({})
            const rows = []
            for (const key in byCat) {
                if (byCat[key] > 0)
                    rows.push({ id: key, count: byCat[key] })
            }
            rows.sort(function(a, b) {
                if (b.count !== a.count)
                    return b.count - a.count
                return a.id < b.id ? -1 : (a.id > b.id ? 1 : 0)
            })
            return rows
        }

        background: Rectangle {
            color: theme.background
            border.color: themeUi.selectionColor
            border.width: 1
            radius: theme.radius
        }

        contentItem: ColumnLayout {
            spacing: 12
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            // Header: Host + Omarchy Version / Channel
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2

                    Label {
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        text: backend.importedMode
                              ? qsTr("Manifest: %1").arg(backend.sourceHost)
                              : qsTr("This Box: %1").arg(backend.sourceHost)
                        font.pixelSize: themeUi.fontHeading
                        font.weight: Font.DemiBold
                        color: theme.foreground
                    }

                    Label {
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        visible: text.length > 0
                        font.pixelSize: themeUi.fontCaption
                        color: themeUi.secondaryText
                        text: {
                            const parts = []
                            if (backend.omarchyVersion)
                                parts.push(qsTr("Omarchy %1").arg(backend.omarchyVersion))
                            if (backend.omarchyChannel)
                                parts.push(backend.omarchyChannel)
                            if (backend.sourceTimestamp)
                                parts.push(themeUi.formatTimestamp(backend.sourceTimestamp))
                            return parts.join(" · ")
                        }
                    }
                }

                OmakitButton {
                    visible: backend.importedMode
                    compact: true
                    text: qsTr("Back to This Box")
                    onClicked: {
                        overviewPopup.close()
                        backend.returnToLocalAudit()
                    }
                }
            }

            // Manifest path chip (when viewing an external manifest)
            Rectangle {
                visible: backend.importedMode && backend.sourceManifestPath.length > 0
                Layout.fillWidth: true
                implicitHeight: manifestPathLbl.implicitHeight + 10
                radius: themeUi.pillRadius
                color: themeUi.recessedColor
                border.width: 1
                border.color: themeUi.borderColor

                Label {
                    id: manifestPathLbl
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 8
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideMiddle
                    font.family: themeUi.monoFont
                    font.pixelSize: themeUi.fontMicro
                    color: themeUi.secondaryText
                    LayoutMirroring.enabled: false
                    text: backend.sourceManifestPath
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: backend.revealPath(backend.sourceManifestPath)
                }
            }

            // Parity Progress Meter & Bi-Directional Sync Controls (Imported Mode)
            Rectangle {
                id: overviewParityBox
                visible: backend.importedMode
                Layout.fillWidth: true
                readonly property var ps: backend.paritySummary || ({})
                implicitHeight: ovParityCol.implicitHeight + 16
                radius: themeUi.pillRadius
                color: themeUi.recessedColor
                border.width: 1
                border.color: themeUi.borderColor

                ColumnLayout {
                    id: ovParityCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 8
                    spacing: 6

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        Label {
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            font.pixelSize: themeUi.fontCaption
                            font.weight: Font.DemiBold
                            color: theme.foreground
                            text: qsTr("%1 / %2 portable matched (%3%) · %4 remaining")
                                  .arg(themeUi.formatNumber(Number(overviewParityBox.ps.matchedPortable || 0)))
                                  .arg(themeUi.formatNumber(Number(overviewParityBox.ps.totalPortable || 0)))
                                  .arg(themeUi.formatNumber(Number(overviewParityBox.ps.percentComplete || 0)))
                                  .arg(themeUi.formatNumber(Number(overviewParityBox.ps.remainingPortable || 0)))
                        }

                        Label {
                            visible: backend.isBundleMode
                            font.pixelSize: themeUi.fontMicro
                            font.weight: Font.DemiBold
                            color: themeUi.cyanColor
                            text: qsTr("Bundle")
                        }
                    }

                    ProgressBar {
                        Layout.fillWidth: true
                        from: 0
                        to: 100
                        value: Number(overviewParityBox.ps.percentComplete || 0)
                    }

                    Flow {
                        Layout.fillWidth: true
                        spacing: 6

                        OmakitButton {
                            visible: backend.differsCount > 0
                            compact: true
                            text: qsTr("Pull All Drifted (%1)").arg(themeUi.formatNumber(backend.differsCount))
                            onClicked: backend.absorbAllDriftedToManifest()
                        }

                        OmakitButton {
                            visible: backend.manifestDirty
                            compact: true
                            highlighted: true
                            text: qsTr("Save Manifest")
                            onClicked: backend.saveOpenManifest()
                        }

                        OmakitButton {
                            visible: Number(overviewParityBox.ps.manualRemaining || 0) > 0
                            compact: true
                            text: qsTr("Manual Checklist (%1)").arg(themeUi.formatNumber(Number(overviewParityBox.ps.manualRemaining || 0)))
                            onClicked: {
                                overviewPopup.close()
                                backend.exportManualChecklistDialog()
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: themeUi.borderColor
            }

            // Plain-language totals & recent activity metrics
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Repeater {
                    model: [
                        {
                            value: Number(overviewPopup.ov.totalCount || backend.totalItemCount),
                            label: qsTr("Customizations"),
                            color: theme.foreground
                        },
                        {
                            value: Number(overviewPopup.ov.changedTodayCount || 0),
                            label: qsTr("Today"),
                            color: Number(overviewPopup.ov.changedTodayCount || 0) > 0 ? theme.accent : themeUi.secondaryText
                        },
                        {
                            value: Number(overviewPopup.ov.changedThisWeekCount || 0),
                            label: qsTr("This Week"),
                            color: Number(overviewPopup.ov.changedThisWeekCount || 0) > 0 ? themeUi.greenColor : themeUi.secondaryText
                        },
                        {
                            value: Number(overviewPopup.ov.highRiskCount || 0),
                            label: qsTr("High Risk"),
                            color: Number(overviewPopup.ov.highRiskCount || 0) > 0 ? themeUi.yellowColor : themeUi.secondaryText
                        }
                    ]

                    delegate: Rectangle {
                        required property var modelData
                        Layout.fillWidth: true
                        implicitHeight: 48
                        radius: themeUi.pillRadius
                        color: themeUi.recessedColor
                        border.width: 1
                        border.color: themeUi.borderColor

                        ColumnLayout {
                            anchors.centerIn: parent
                            spacing: 1

                            Label {
                                Layout.alignment: Qt.AlignHCenter
                                text: themeUi.formatNumber(modelData.value)
                                font.pixelSize: themeUi.fontHeading
                                font.weight: Font.DemiBold
                                color: modelData.color
                            }
                            Label {
                                Layout.alignment: Qt.AlignHCenter
                                text: modelData.label
                                font.pixelSize: themeUi.fontMicro
                                color: themeUi.secondaryText
                            }
                        }
                    }
                }
            }

            // Most recent change highlight
            Label {
                Layout.fillWidth: true
                visible: Boolean(overviewPopup.ov.mostRecentItemName && overviewPopup.ov.mostRecentChangeAt)
                wrapMode: Text.Wrap
                font.pixelSize: themeUi.fontCaption
                color: themeUi.secondaryText
                text: qsTr("Latest change: %1 (%2)")
                      .arg(String(overviewPopup.ov.mostRecentItemName || ""))
                      .arg(themeUi.formatRelativeTime(String(overviewPopup.ov.mostRecentChangeAt || "")))
            }

            // Status Breakdown (clickable to filter)
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 6

                Label {
                    text: qsTr("By Status")
                    font.pixelSize: themeUi.fontMicro
                    font.weight: Font.DemiBold
                    font.capitalization: Font.AllUppercase
                    font.letterSpacing: 0.8
                    color: themeUi.tertiaryText
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: 5

                    Repeater {
                        model: [
                            { id: "not_installed", label: qsTr("Missing"), count: backend.missingCount, color: theme.accent },
                            { id: "differs", label: qsTr("Differs"), count: backend.differsCount, color: themeUi.yellowColor },
                            { id: "installed", label: qsTr("Installed"), count: backend.installedCount, color: themeUi.greenColor },
                            { id: "removed_from_stock", label: qsTr("Removed"), count: backend.removedStockCount, color: themeUi.redColor },
                            { id: "manual_only", label: qsTr("Manual"), count: backend.manualCount, color: themeUi.secondaryText }
                        ]

                        delegate: Rectangle {
                            required property var modelData
                            visible: modelData.count > 0
                            implicitWidth: ovStLbl.implicitWidth + 12
                            implicitHeight: 22
                            radius: themeUi.pillRadius
                            color: ovStHover.hovered
                                   ? themeUi.alpha(modelData.color, themeUi.pillAlpha + 0.08)
                                   : themeUi.alpha(modelData.color, themeUi.pillAlpha)
                            border.width: 1
                            border.color: themeUi.alpha(modelData.color, 0.4)

                            HoverHandler { id: ovStHover }

                            Label {
                                id: ovStLbl
                                anchors.centerIn: parent
                                text: qsTr("%1 %2").arg(modelData.label).arg(themeUi.formatNumber(modelData.count))
                                font.pixelSize: themeUi.fontCaption
                                color: modelData.color
                            }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    if (win.mode === 1)
                                        win.exitWalkthrough()
                                    backend.statusFilter = modelData.id
                                    overviewPopup.close()
                                }
                            }
                        }
                    }
                }
            }

            // Category Breakdown (clickable to filter)
            ColumnLayout {
                Layout.fillWidth: true
                visible: overviewPopup.categoryRows.length > 0
                spacing: 6

                Label {
                    text: qsTr("By Category")
                    font.pixelSize: themeUi.fontMicro
                    font.weight: Font.DemiBold
                    font.capitalization: Font.AllUppercase
                    font.letterSpacing: 0.8
                    color: themeUi.tertiaryText
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: 5

                    Repeater {
                        model: overviewPopup.categoryRows

                        delegate: Rectangle {
                            required property var modelData
                            implicitWidth: ovCatLbl.implicitWidth + 12
                            implicitHeight: 22
                            radius: themeUi.pillRadius
                            color: ovCatHover.hovered ? themeUi.subtleFill : themeUi.controlFill
                            border.width: 1
                            border.color: themeUi.borderColor

                            HoverHandler { id: ovCatHover }

                            Label {
                                id: ovCatLbl
                                anchors.centerIn: parent
                                text: qsTr("%1 (%2)").arg(themeUi.categoryLabel(modelData.id)).arg(themeUi.formatNumber(modelData.count))
                                font.pixelSize: themeUi.fontCaption
                                color: theme.foreground
                            }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    if (win.mode === 1)
                                        win.exitWalkthrough()
                                    backend.stacksScope = false
                                    backend.categoryFilter = modelData.id
                                    overviewPopup.close()
                                }
                            }
                        }
                    }
                }
            }

            // Portability Footer Summary
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Label {
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    font.pixelSize: themeUi.fontMicro
                    color: themeUi.tertiaryText
                    text: qsTr("Portable %1 · Personal %2 · Machine %3")
                          .arg(themeUi.formatNumber(backend.portableCount))
                          .arg(themeUi.formatNumber(backend.personalCount))
                          .arg(themeUi.formatNumber(backend.machineSpecificCount))
                }

                Label {
                    visible: backend.totalStackCount > 0
                    font.pixelSize: themeUi.fontMicro
                    color: theme.accent
                    text: qsTr("Stacks (%1)").arg(themeUi.formatNumber(backend.totalStackCount))

                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -3
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (win.mode === 1)
                                win.exitWalkthrough()
                            backend.stacksScope = true
                            overviewPopup.close()
                        }
                    }
                }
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
