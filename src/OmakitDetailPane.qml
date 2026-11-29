import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Item {
    id: root

    required property var ui
    required property bool rightToLeft

    signal requestRunAction(string id, bool isStack, string actionKind, string title)
    signal requestOpenBackups()

    // 0 = Install, 1 = Uninstall / Revert. Flipped by U shortcut.
    property int commandTab: 0
    property bool diffExpanded: false
    property bool copiedFlash: false

    readonly property var detail: backend.selectedDetail || ({})
    readonly property bool hasSelection: Boolean(detail && detail.id && String(detail.id).length > 0)
    readonly property bool isStack: Boolean(detail && detail.isStack)
    readonly property bool rowActive: isStack ? true : (detail.active !== undefined ? Boolean(detail.active) : true)
    readonly property string primaryAction: detail.primaryAction ? String(detail.primaryAction) : "manual"
    readonly property bool primaryIsDestructive: primaryAction === "uninstall" || primaryAction === "disable"
    readonly property bool isAur: detail.subcategory === "aur" || detail.sourceType === "pacman-aur"

    readonly property var installCmds: (detail && detail.installCommands) ? detail.installCommands : []
    readonly property var uninstallCmds: (detail && detail.uninstallCommands) ? detail.uninstallCommands : []
    readonly property var tier1Cmds: (detail && detail.uninstallTier1Commands) ? detail.uninstallTier1Commands : []
    readonly property var activeCommands: commandTab === 0 ? installCmds : uninstallCmds
    readonly property string activeNotes: commandTab === 0
                                          ? (detail.installNotes ? String(detail.installNotes) : "")
                                          : (detail.uninstallNotes ? String(detail.uninstallNotes) : "")

    readonly property var itemBackups: {
        const list = backend.recentBackups || []
        const target = detail && detail.id ? String(detail.id) : ""
        if (!target)
            return []
        const out = []
        for (let i = 0; i < list.length; ++i) {
            if (list[i].itemId === target)
                out.push(list[i])
        }
        return out
    }

    readonly property var diffLinesAll: {
        const txt = detail && detail.diffText ? String(detail.diffText) : ""
        return txt.length > 0 ? txt.split("\n") : []
    }
    readonly property var diffLinesShown: diffExpanded ? diffLinesAll : diffLinesAll.slice(0, 40)

    readonly property var warningLines: {
        const out = []
        const w = (detail && detail.warnings) ? detail.warnings : []
        for (let i = 0; i < w.length; ++i)
            out.push(String(w[i]))
        if (backend.importedMode && detail.portability && detail.portability !== "portable")
            out.push(qsTr("Tagged as %1 on source host %2 — verify before applying on this machine.")
                     .arg(ui.portabilityLabel(String(detail.portability)))
                     .arg(backend.sourceHost))
        if (detail.backupPaths && detail.backupPaths.length > 0)
            out.push(qsTr("Automatic backup snapshot will be saved to %1 before destructive edits.").arg(backend.defaultBackupDir))
        return out
    }

    readonly property var localModLines: (detail && detail.localModifications) ? detail.localModifications : []
    readonly property bool hasHighRiskWarning: {
        if (localModLines.length > 0)
            return true
        for (let i = 0; i < warningLines.length; ++i) {
            const s = warningLines[i].toLowerCase()
            if (s.indexOf("/etc") >= 0 || s.indexOf("pam") >= 0 || s.indexOf("bar host") >= 0 || s.indexOf("destructive") >= 0)
                return true
        }
        return false
    }

    function toggleCommandTab() {
        commandTab = commandTab === 0 ? 1 : 0
    }

    function triggerPrimaryAction() {
        if (!hasSelection)
            return
        if (primaryAction === "manual") {
            if (activeCommands.length > 0) {
                copyCommands()
            } else if (detail.sourceUrl && String(detail.sourceUrl).length > 0) {
                backend.openUrl(String(detail.sourceUrl))
            }
            return
        }
        const needsConfirm = primaryIsDestructive
                             || Boolean(detail.installRequiresElevation)
                             || Boolean(detail.uninstallRequiresElevation)
                             || isStack
        if (needsConfirm)
            root.requestRunAction(String(detail.id), isStack, primaryAction, String(detail.name || detail.id))
        else
            backend.runSingleNow(String(detail.id), isStack, primaryAction)
    }

    function copyCommands() {
        if (activeCommands.length === 0)
            return
        backend.copyToClipboard(activeCommands.join("\n"))
        copiedFlash = true
        copiedTimer.restart()
    }

    Timer {
        id: copiedTimer
        interval: 1400
        onTriggered: root.copiedFlash = false
    }

    Connections {
        target: backend
        function onSelectionChanged() {
            root.diffExpanded = false
            root.commandTab = backend.importedMode ? 0 : 1
        }
        function onStateChanged() {
            root.commandTab = backend.importedMode ? 0 : 1
        }
    }

    // Empty / Scanning / Clean Stock fallback state.
    ColumnLayout {
        anchors.centerIn: parent
        width: Math.min(parent.width - 64, 460)
        spacing: 14
        visible: !root.hasSelection

        BusyIndicator {
            Layout.alignment: Qt.AlignHCenter
            visible: backend.scanning && !backend.hasData
            running: visible
        }

        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            font.pixelSize: ui.fontHeading
            font.weight: Font.DemiBold
            color: backend.cleanStockBox ? ui.greenColor : theme.foreground
            text: {
                if (backend.scanning && !backend.hasData)
                    return qsTr("Scanning Omarchy customizations…")
                if (backend.cleanStockBox)
                    return qsTr("This machine matches stock Omarchy.")
                return qsTr("Select an item or stack")
            }
        }

        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            font.pixelSize: ui.fontBody
            color: ui.secondaryText
            text: {
                if (backend.scanning && !backend.hasData)
                    return qsTr("Comparing installed packages, themes, plugins, defaults, and config diffs against stock baselines.")
                if (backend.cleanStockBox)
                    return qsTr("Open a manifest from another machine to recreate your portable setup here.")
                return qsTr("Inspect upstream links, exact install and uninstall commands, config diffs, and affected paths.")
            }
        }

        RowLayout {
            Layout.alignment: Qt.AlignHCenter
            spacing: 10
            visible: backend.cleanStockBox

            OmakitButton {
                id: emptyOpenBtn
                text: qsTr("Open Manifest")
                highlighted: true
                onClicked: backend.openManifestDialog()
            }

            OmakitButton {
                text: qsTr("Re-scan")
                onClicked: backend.refreshLiveScan()
            }
        }
    }

    // Scrollable Rich Detail Inspector
    ScrollView {
        id: detailScroll
        visible: root.hasSelection
        anchors.fill: parent
        clip: true
        contentWidth: availableWidth
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        ColumnLayout {
            width: detailScroll.availableWidth - 56
            x: 28
            y: 24
            spacing: 16

            // 1. Eyebrow Metadata Pills
            Flow {
                Layout.fillWidth: true
                spacing: 6

                // Category pill
                Rectangle {
                    implicitWidth: catLbl.implicitWidth + 14
                    implicitHeight: 24
                    radius: ui.pillRadius
                    color: ui.subtleFill
                    border.width: 1
                    border.color: ui.borderColor

                    Label {
                        id: catLbl
                        anchors.centerIn: parent
                        text: root.isStack
                              ? qsTr("Composite Stack")
                              : ui.categoryLabel(String(root.detail.category || ""))
                        font.pixelSize: ui.fontCaption
                        font.weight: Font.Medium
                        color: theme.foreground
                    }
                }

                // Portability pill
                Rectangle {
                    readonly property string p: String(root.detail.portability || "portable")
                    readonly property color pc: ui.portabilityColor(p)
                    implicitWidth: portLbl.implicitWidth + 14
                    implicitHeight: 24
                    radius: ui.pillRadius
                    color: ui.alpha(pc, ui.pillAlpha)
                    border.width: 1
                    border.color: ui.alpha(pc, 0.4)

                    Label {
                        id: portLbl
                        anchors.centerIn: parent
                        text: ui.portabilityLabel(parent.p)
                        font.pixelSize: ui.fontCaption
                        font.weight: Font.Medium
                        color: parent.pc
                    }
                }

                // Automation / Elevation badge
                Rectangle {
                    readonly property bool needsRoot: Boolean(root.detail.installRequiresElevation)
                                                      || Boolean(root.detail.uninstallRequiresElevation)
                    readonly property bool autoOk: Boolean(root.detail.installSupported)
                                                   || Boolean(root.detail.uninstallSupported)
                    readonly property color ac: needsRoot ? ui.yellowColor : (autoOk ? ui.cyanColor : ui.secondaryText)
                    implicitWidth: autoLbl.implicitWidth + 14
                    implicitHeight: 24
                    radius: ui.pillRadius
                    color: ui.alpha(ac, ui.pillAlpha)
                    border.width: 1
                    border.color: ui.alpha(ac, 0.35)

                    Label {
                        id: autoLbl
                        anchors.centerIn: parent
                        text: parent.needsRoot
                              ? qsTr("Needs root (pkexec)")
                              : (parent.autoOk ? qsTr("Automated") : qsTr("Manual / Guided"))
                        font.pixelSize: ui.fontCaption
                        color: parent.ac
                    }
                }

                // Live Status pill
                Rectangle {
                    readonly property color sc: ui.statusColor(String(root.detail.liveStatus || "unknown"),
                                                               root.rowActive, root.isStack)
                    implicitWidth: stLbl.implicitWidth + 14
                    implicitHeight: 24
                    radius: ui.pillRadius
                    color: ui.alpha(sc, ui.pillAlpha)
                    border.width: 1
                    border.color: ui.alpha(sc, 0.4)

                    Label {
                        id: stLbl
                        anchors.centerIn: parent
                        text: ui.statusLabel(String(root.detail.liveStatus || "unknown"), root.rowActive, root.isStack)
                        font.pixelSize: ui.fontCaption
                        font.weight: Font.DemiBold
                        color: parent.sc
                    }
                }
            }

            // 2. Hero Title & Description
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 6

                Label {
                    Layout.fillWidth: true
                    text: String(root.detail.name || "")
                    font.pixelSize: ui.fontHero
                    font.weight: Font.DemiBold
                    color: theme.foreground
                    wrapMode: Text.Wrap
                }

                Label {
                    Layout.fillWidth: true
                    visible: text.length > 0
                    text: String(root.detail.description || "")
                    font.pixelSize: ui.fontBody
                    color: ui.secondaryText
                    wrapMode: Text.Wrap
                }

                Label {
                    Layout.fillWidth: true
                    visible: text.length > 0
                    text: String(root.detail.liveDetail || "")
                    font.pixelSize: ui.fontCaption
                    color: theme.accent
                    wrapMode: Text.Wrap
                }
            }

            // 3. Context-Aware Primary Action Bar (OmaControl hairline + flat accent/danger CTA)
            Flow {
                Layout.fillWidth: true
                spacing: 8

                OmakitButton {
                    id: primaryActionButton
                    objectName: "primaryActionButton"
                    highlighted: true
                    danger: root.primaryIsDestructive
                    text: {
                        if (root.primaryAction === "install")
                            return qsTr("Install Now")
                        if (root.primaryAction === "restore_stock")
                            return qsTr("Restore Stock Package")
                        if (root.primaryAction === "uninstall")
                            return qsTr("Uninstall / Revert")
                        if (root.primaryAction === "disable")
                            return qsTr("Disable")
                        return root.activeCommands.length > 0 ? qsTr("Copy Commands") : qsTr("Open Upstream")
                    }
                    onClicked: root.triggerPrimaryAction()
                }

                OmakitButton {
                    visible: root.primaryAction !== "manual"
                    text: Boolean(root.detail.queued) ? qsTr("Remove from Queue") : qsTr("Add to Queue")
                    onClicked: {
                        if (Boolean(root.detail.queued))
                            backend.unqueueTarget(String(root.detail.id))
                        else
                            backend.queueAction(String(root.detail.id), root.isStack, root.primaryAction)
                    }
                }

                // Secondary Uninstall button when imported mode has install as primary but item is installed/differs
                OmakitButton {
                    visible: root.primaryAction === "install"
                             && Boolean(root.detail.uninstallSupported)
                             && (root.detail.liveStatus === "installed" || root.detail.liveStatus === "differs")
                    danger: true
                    text: qsTr("Uninstall / Revert")
                    onClicked: root.requestRunAction(String(root.detail.id), root.isStack, "uninstall", String(root.detail.name || ""))
                }

                // Optional Tier-1 non-destructive disable button for plugins/services
                OmakitButton {
                    visible: root.tier1Cmds.length > 0 && root.rowActive
                    text: qsTr("Disable Only")
                    onClicked: root.requestRunAction(String(root.detail.id), root.isStack, "disable", String(root.detail.name || ""))
                }

                // Upstream URL link button
                OmakitButton {
                    visible: Boolean(root.detail.sourceUrl && String(root.detail.sourceUrl).length > 0)
                    text: root.detail.sourceCommit && String(root.detail.sourceCommit).length > 0
                          ? qsTr("↗ Upstream · %1").arg(String(root.detail.sourceCommit))
                          : qsTr("↗ Upstream")
                    onClicked: backend.openUrl(String(root.detail.sourceUrl))
                }

                // Reveal primary path
                OmakitButton {
                    visible: Boolean(root.detail.paths && root.detail.paths.length > 0)
                    text: qsTr("Reveal Path")
                    onClicked: backend.revealPath(String(root.detail.paths[0].path))
                }
            }

            // 4. Conditional Safety / Warning Banner
            Rectangle {
                id: warnBanner
                Layout.fillWidth: true
                visible: root.warningLines.length > 0 || root.localModLines.length > 0
                readonly property color bannerColor: root.hasHighRiskWarning ? ui.redColor : ui.yellowColor
                implicitHeight: warnContent.implicitHeight + 20
                radius: theme.radius
                color: ui.alpha(bannerColor, ui.pillAlpha)
                border.width: 1
                border.color: ui.alpha(bannerColor, 0.35)

                Rectangle {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: 3
                    color: warnBanner.bannerColor
                }

                ColumnLayout {
                    id: warnContent
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 12
                    anchors.topMargin: 10
                    anchors.bottomMargin: 10
                    spacing: 4

                    Label {
                        Layout.fillWidth: true
                        text: root.hasHighRiskWarning ? qsTr("Safety Caution") : qsTr("Notes & Warnings")
                        font.pixelSize: ui.fontCaption
                        font.bold: true
                        color: warnBanner.bannerColor
                    }

                    Repeater {
                        model: root.warningLines
                        delegate: Label {
                            required property var modelData
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            font.pixelSize: ui.fontCaption
                            color: theme.foreground
                            text: "• " + String(modelData)
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: root.localModLines.length > 0
                        text: qsTr("Local modifications detected:")
                        font.pixelSize: ui.fontCaption
                        font.weight: Font.DemiBold
                        color: ui.redColor
                    }

                    Repeater {
                        model: root.localModLines
                        delegate: Label {
                            required property var modelData
                            Layout.fillWidth: true
                            wrapMode: Text.WrapAnywhere
                            font.family: ui.monoFont
                            font.pixelSize: ui.fontCaption
                            color: theme.foreground
                            LayoutMirroring.enabled: false
                            LayoutMirroring.childrenInherit: true
                            text: "  " + String(modelData)
                        }
                    }
                }
            }

            // 5. Before -> After Defaults Comparison Card
            Rectangle {
                Layout.fillWidth: true
                visible: Boolean(root.detail.stockValue && root.detail.currentValue)
                implicitHeight: defaultRow.implicitHeight + 20
                radius: theme.radius
                color: ui.cardColor
                border.width: 1
                border.color: ui.borderColor

                RowLayout {
                    id: defaultRow
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 12

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Label {
                            text: qsTr("Stock Omarchy")
                            font.pixelSize: ui.fontCaption
                            color: ui.secondaryText
                        }
                        Label {
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            font.family: ui.monoFont
                            font.pixelSize: ui.fontBody
                            color: theme.foreground
                            LayoutMirroring.enabled: false
                            LayoutMirroring.childrenInherit: true
                            text: String(root.detail.stockValue || "")
                        }
                    }

                    Label {
                        text: "→"
                        font.pixelSize: ui.fontHeading
                        font.bold: true
                        color: theme.accent
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Label {
                            text: qsTr("Customized")
                            font.pixelSize: ui.fontCaption
                            color: theme.accent
                        }
                        Label {
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            font.family: ui.monoFont
                            font.pixelSize: ui.fontBody
                            font.bold: true
                            color: theme.foreground
                            LayoutMirroring.enabled: false
                            LayoutMirroring.childrenInherit: true
                            text: String(root.detail.currentValue || "")
                        }
                    }
                }
            }

            // 6. Tabbed Install / Uninstall Monospace Command Preview Card
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: cmdCardCol.implicitHeight
                radius: theme.radius
                color: ui.recessedColor
                border.width: 1
                border.color: ui.borderColor

                ColumnLayout {
                    id: cmdCardCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    spacing: 0

                    // Card Header Bar
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.margins: 10
                        spacing: 8

                        Label {
                            text: qsTr("Commands")
                            font.pixelSize: ui.fontMicro
                            font.weight: Font.DemiBold
                            font.capitalization: Font.AllUppercase
                            font.letterSpacing: 0.8
                            color: ui.secondaryText
                        }

                        // Segmented Install | Uninstall switcher
                        Rectangle {
                            implicitWidth: tabRow.implicitWidth + 4
                            implicitHeight: 26
                            radius: ui.pillRadius
                            color: ui.surfaceColor
                            border.width: 1
                            border.color: ui.borderColor

                            RowLayout {
                                id: tabRow
                                anchors.centerIn: parent
                                spacing: 2

                                Rectangle {
                                    implicitWidth: instTabLbl.implicitWidth + 14
                                    implicitHeight: 22
                                    radius: ui.pillRadius
                                    color: root.commandTab === 0 ? theme.accent : "transparent"

                                    Label {
                                        id: instTabLbl
                                        anchors.centerIn: parent
                                        text: qsTr("Install")
                                        font.pixelSize: ui.fontCaption
                                        font.weight: root.commandTab === 0 ? Font.DemiBold : Font.Normal
                                        color: root.commandTab === 0 ? theme.accentForeground : ui.secondaryText
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: root.commandTab = 0
                                    }
                                }

                                Rectangle {
                                    implicitWidth: uninstTabLbl.implicitWidth + 14
                                    implicitHeight: 22
                                    radius: ui.pillRadius
                                    color: root.commandTab === 1 ? theme.accent : "transparent"

                                    Label {
                                        id: uninstTabLbl
                                        anchors.centerIn: parent
                                        text: qsTr("Uninstall / Revert")
                                        font.pixelSize: ui.fontCaption
                                        font.weight: root.commandTab === 1 ? Font.DemiBold : Font.Normal
                                        color: root.commandTab === 1 ? theme.accentForeground : ui.secondaryText
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: root.commandTab = 1
                                    }
                                }
                            }
                        }

                        Item { Layout.fillWidth: true }

                        // AUR Terminal hint / launch button
                        OmakitButton {
                            visible: root.isAur && root.commandTab === 0
                            compact: true
                            text: qsTr("Queue AUR (Terminal)")
                            onClicked: backend.queueAction(String(root.detail.id), false, "install")
                        }

                        OmakitButton {
                            visible: root.activeCommands.length > 0
                            compact: true
                            text: root.copiedFlash ? qsTr("Copied") : qsTr("Copy")
                            onClicked: root.copyCommands()
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: ui.borderColor
                    }

                    // Commands Body (explicit LTR for shell syntax)
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.margins: 12
                        spacing: 6
                        LayoutMirroring.enabled: false
                        LayoutMirroring.childrenInherit: true

                        Label {
                            Layout.fillWidth: true
                            visible: root.activeCommands.length === 0
                            text: root.commandTab === 0
                                  ? qsTr("No automated install commands recorded for this item.")
                                  : qsTr("No automated uninstall commands recorded — inspect paths below for manual revert.")
                            font.pixelSize: ui.fontCaption
                            font.italic: true
                            color: ui.secondaryText
                            wrapMode: Text.Wrap
                        }

                        Repeater {
                            model: root.activeCommands
                            delegate: RowLayout {
                                required property var modelData
                                readonly property string line: String(modelData).trim()
                                readonly property bool isComment: line.startsWith("#")
                                Layout.fillWidth: true
                                spacing: 6

                                Label {
                                    visible: !parent.isComment
                                    text: "$"
                                    font.family: ui.monoFont
                                    font.pixelSize: ui.fontMono
                                    font.bold: true
                                    color: theme.accent
                                    Layout.alignment: Qt.AlignTop
                                }

                                Label {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignLeft
                                    wrapMode: Text.WrapAnywhere
                                    font.family: ui.monoFont
                                    font.pixelSize: ui.fontMono
                                    font.italic: parent.isComment
                                    color: parent.isComment ? ui.secondaryText : theme.foreground
                                    text: parent.line
                                }
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            visible: root.activeNotes.length > 0
                            Layout.topMargin: 4
                            wrapMode: Text.Wrap
                            font.pixelSize: ui.fontCaption
                            color: ui.secondaryText
                            text: root.activeNotes
                        }
                    }
                }
            }

            // 7. Unified Diff or Config Content Preview Card
            Rectangle {
                Layout.fillWidth: true
                visible: root.diffLinesAll.length > 0 || Boolean(root.detail.configContent && String(root.detail.configContent).length > 0)
                implicitHeight: diffCardCol.implicitHeight
                radius: theme.radius
                color: ui.recessedColor
                border.width: 1
                border.color: ui.borderColor

                ColumnLayout {
                    id: diffCardCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    spacing: 0

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.margins: 10
                        spacing: 8

                        Label {
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            text: root.diffLinesAll.length > 0
                                  ? qsTr("Diff vs Stock")
                                  : qsTr("Config Content")
                            font.pixelSize: ui.fontMicro
                            font.weight: Font.DemiBold
                            font.capitalization: Font.AllUppercase
                            font.letterSpacing: 0.8
                            color: ui.secondaryText
                        }

                        OmakitButton {
                            visible: root.diffLinesAll.length > 40
                            compact: true
                            text: root.diffExpanded
                                  ? qsTr("Show Less")
                                  : qsTr("Show All (%1 lines)").arg(ui.formatNumber(root.diffLinesAll.length))
                            onClicked: root.diffExpanded = !root.diffExpanded
                        }

                        OmakitButton {
                            visible: Boolean(root.detail.paths && root.detail.paths.length > 0)
                            compact: true
                            text: qsTr("Open in Editor")
                            onClicked: backend.openPathInEditor(String(root.detail.paths[0].path))
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: ui.borderColor
                    }

                    // Unified diff lines (LTR monospace)
                    ColumnLayout {
                        visible: root.diffLinesAll.length > 0
                        Layout.fillWidth: true
                        Layout.margins: 10
                        spacing: 1
                        LayoutMirroring.enabled: false
                        LayoutMirroring.childrenInherit: true

                        Repeater {
                            model: root.diffLinesShown
                            delegate: Rectangle {
                                required property var modelData
                                readonly property string line: String(modelData)
                                readonly property bool isAdd: line.startsWith("+") && !line.startsWith("+++")
                                readonly property bool isDel: line.startsWith("-") && !line.startsWith("---")
                                readonly property bool isHunk: line.startsWith("@@")
                                Layout.fillWidth: true
                                implicitHeight: diffLineLbl.implicitHeight + 2
                                color: isAdd
                                       ? ui.alpha(ui.greenColor, 0.12)
                                       : (isDel ? ui.alpha(ui.redColor, 0.12) : "transparent")

                                Label {
                                    id: diffLineLbl
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.leftMargin: 4
                                    anchors.rightMargin: 4
                                    wrapMode: Text.WrapAnywhere
                                    font.family: ui.monoFont
                                    font.pixelSize: ui.fontMono
                                    color: parent.isAdd
                                           ? ui.greenColor
                                           : (parent.isDel
                                              ? ui.redColor
                                              : (parent.isHunk ? ui.cyanColor : theme.foreground))
                                    text: parent.line
                                }
                            }
                        }
                    }

                    // Raw config content excerpt when no unified diff is present
                    Label {
                        visible: root.diffLinesAll.length === 0 && Boolean(root.detail.configContent)
                        Layout.fillWidth: true
                        Layout.margins: 12
                        LayoutMirroring.enabled: false
                        LayoutMirroring.childrenInherit: true
                        wrapMode: Text.WrapAnywhere
                        font.family: ui.monoFont
                        font.pixelSize: ui.fontMono
                        color: theme.foreground
                        text: String(root.detail.configContent || "")
                    }
                }
            }

            // 8. Composite Stack Members List
            Rectangle {
                Layout.fillWidth: true
                visible: root.isStack && Boolean(root.detail.members && root.detail.members.length > 0)
                implicitHeight: membersCol.implicitHeight
                radius: theme.radius
                color: ui.cardColor
                border.width: 1
                border.color: ui.borderColor

                ColumnLayout {
                    id: membersCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    spacing: 0

                    Label {
                        Layout.fillWidth: true
                        Layout.margins: 12
                        text: qsTr("Stack Components (%1)")
                              .arg(ui.formatNumber(root.detail.members ? root.detail.members.length : 0))
                        font.pixelSize: ui.fontMicro
                        font.weight: Font.DemiBold
                        font.capitalization: Font.AllUppercase
                        font.letterSpacing: 0.8
                        color: ui.secondaryText
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: ui.borderColor
                    }

                    Repeater {
                        model: (root.detail && root.detail.members) ? root.detail.members : []
                        delegate: Rectangle {
                            id: memberRow
                            required property var modelData
                            readonly property color mColor: ui.statusColor(String(modelData.liveStatus || "unknown"), true, false)
                            Layout.fillWidth: true
                            implicitHeight: 38
                            color: memberHover.hovered ? ui.subtleFill : "transparent"

                            HoverHandler { id: memberHover }

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                anchors.rightMargin: 12
                                spacing: 8

                                Label {
                                    Layout.fillWidth: true
                                    elide: Text.ElideRight
                                    text: String(memberRow.modelData.name || memberRow.modelData.id)
                                    font.pixelSize: ui.fontBody
                                    color: theme.foreground
                                }

                                Label {
                                    text: ui.categoryLabel(String(memberRow.modelData.category || ""))
                                    font.pixelSize: ui.fontCaption
                                    color: ui.secondaryText
                                }

                                Rectangle {
                                    implicitWidth: mPillLbl.implicitWidth + 10
                                    implicitHeight: 20
                                    radius: ui.pillRadius
                                    color: ui.alpha(memberRow.mColor, ui.pillAlpha)
                                    border.width: 1
                                    border.color: ui.alpha(memberRow.mColor, 0.35)

                                    Label {
                                        id: mPillLbl
                                        anchors.centerIn: parent
                                        text: ui.statusLabel(String(memberRow.modelData.liveStatus || "unknown"), true, false)
                                        font.pixelSize: ui.fontCaption
                                        color: memberRow.mColor
                                    }
                                }
                            }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    backend.stacksScope = false
                                    backend.selectItem(String(memberRow.modelData.id))
                                }
                            }
                        }
                    }
                }
            }

            // 9. Affected Paths
            ColumnLayout {
                Layout.fillWidth: true
                visible: Boolean(root.detail.paths && root.detail.paths.length > 0)
                spacing: 6

                Label {
                    text: qsTr("Paths")
                    font.pixelSize: ui.fontMicro
                    font.weight: Font.DemiBold
                    font.capitalization: Font.AllUppercase
                    font.letterSpacing: 0.8
                    color: ui.secondaryText
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: 6

                    Repeater {
                        model: (root.detail && root.detail.paths) ? root.detail.paths : []
                        delegate: Rectangle {
                            id: pathChip
                            required property var modelData
                            readonly property bool pathExists: Boolean(modelData.exists)
                            implicitWidth: Math.min(detailScroll.availableWidth - 64, pathChipRow.implicitWidth + 16)
                            implicitHeight: 28
                            radius: ui.pillRadius
                            color: pathHover.hovered ? ui.subtleFill : ui.surfaceColor
                            border.width: 1
                            border.color: ui.borderColor

                            HoverHandler { id: pathHover }

                            RowLayout {
                                id: pathChipRow
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                anchors.rightMargin: 8
                                spacing: 6
                                LayoutMirroring.enabled: false
                                LayoutMirroring.childrenInherit: true

                                Rectangle {
                                    Layout.preferredWidth: 7
                                    Layout.preferredHeight: 7
                                    radius: 4
                                    color: pathChip.pathExists ? ui.greenColor : ui.tertiaryText
                                }

                                Label {
                                    Layout.fillWidth: true
                                    elide: Text.ElideMiddle
                                    font.family: ui.monoFont
                                    font.pixelSize: ui.fontCaption
                                    color: theme.foreground
                                    text: String(pathChip.modelData.path || "")
                                }
                            }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: backend.revealPath(String(pathChip.modelData.path || ""))
                            }
                        }
                    }
                }
            }

            // 10. Quick-Restore Backups Strip (shown when backups exist for this item or globally)
            Rectangle {
                Layout.fillWidth: true
                visible: root.itemBackups.length > 0
                implicitHeight: bkRow.implicitHeight + 18
                radius: theme.radius
                color: ui.cardColor
                border.width: 1
                border.color: ui.borderColor

                RowLayout {
                    id: bkRow
                    anchors.fill: parent
                    anchors.margins: 10
                    spacing: 10

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2

                        Label {
                            text: qsTr("Backup Available")
                            font.pixelSize: ui.fontCaption
                            font.weight: Font.DemiBold
                            color: ui.greenColor
                        }
                        Label {
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            font.pixelSize: ui.fontCaption
                            color: ui.secondaryText
                            text: root.itemBackups.length > 0
                                  ? ui.formatTimestamp(String(root.itemBackups[0].createdAt || ""))
                                  : ""
                        }
                    }

                    OmakitButton {
                        compact: true
                        text: qsTr("Restore Latest")
                        onClicked: {
                            if (root.itemBackups.length > 0)
                                backend.restoreBackup(String(root.itemBackups[0].backupId))
                        }
                    }

                    OmakitButton {
                        compact: true
                        text: qsTr("All Backups")
                        onClicked: root.requestOpenBackups()
                    }
                }
            }

            // 11. Compact Metadata Footer
            Flow {
                Layout.fillWidth: true
                Layout.topMargin: 4
                Layout.bottomMargin: 28
                spacing: 16

                Label {
                    visible: Boolean(root.detail.sourceType)
                    font.pixelSize: ui.fontCaption
                    color: ui.tertiaryText
                    text: qsTr("Source: %1").arg(String(root.detail.sourceType || ""))
                }
                Label {
                    visible: Boolean(root.detail.sourceRepo)
                    font.pixelSize: ui.fontCaption
                    color: ui.tertiaryText
                    text: qsTr("Repo: %1").arg(String(root.detail.sourceRepo || ""))
                }
                Label {
                    visible: Boolean(root.detail.sourceVersion)
                    font.pixelSize: ui.fontCaption
                    color: ui.tertiaryText
                    text: qsTr("Version: %1").arg(String(root.detail.sourceVersion || ""))
                }
                Label {
                    font.pixelSize: ui.fontCaption
                    font.family: ui.monoFont
                    color: ui.tertiaryText
                    LayoutMirroring.enabled: false
                    text: String(root.detail.id || "")
                }
            }
        }
    }
}
