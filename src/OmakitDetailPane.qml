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
    signal requestPreviewBackup(string backupId)
    signal noteEditingDone()

    readonly property bool noteFocused: noteField.activeFocus

    // 0 = Install, 1 = Uninstall / Revert. Flipped by U shortcut.
    property int commandTab: 0
    // 0 = This Box vs Manifest (when liveDiffText exists), 1 = Manifest/Machine vs Stock.
    property int diffSourceTab: 0
    property bool diffExpanded: false
    property bool copiedFlash: false
    property bool diffCopiedFlash: false
    property bool noteSavedFlash: false

    readonly property var detail: backend.selectedDetail || ({})
    readonly property bool hasSelection: Boolean(detail && detail.id && String(detail.id).length > 0)
    readonly property bool isStack: Boolean(detail && detail.isStack)
    readonly property bool rowActive: isStack ? true : (detail.active !== undefined ? Boolean(detail.active) : true)
    readonly property string primaryAction: detail.primaryAction ? String(detail.primaryAction) : "manual"
    readonly property bool primaryIsDestructive: primaryAction === "uninstall" || primaryAction === "disable"
    readonly property bool isAur: detail.subcategory === "aur" || detail.sourceType === "pacman-aur"

    readonly property string plainSummaryText: detail.plainSummary ? String(detail.plainSummary) : ""
    readonly property var safetyObj: (detail && detail.safetySummary) ? detail.safetySummary : ({})
    readonly property string safetyImpactText: safetyObj.impactText ? String(safetyObj.impactText) : ""
    readonly property string safetyReversibilityText: safetyObj.reversibilityText ? String(safetyObj.reversibilityText) : ""
    readonly property string lastAppliedAt: detail.lastAppliedAt ? String(detail.lastAppliedAt) : ""
    readonly property string lastAppliedAction: detail.lastAppliedAction ? String(detail.lastAppliedAction) : ""
    readonly property string lastBackupId: detail.lastBackupId ? String(detail.lastBackupId) : ""

    readonly property var installCmds: (detail && detail.installCommands) ? detail.installCommands : []
    readonly property var uninstallCmds: (detail && detail.uninstallCommands) ? detail.uninstallCommands : []
    readonly property var tier1Cmds: (detail && detail.uninstallTier1Commands) ? detail.uninstallTier1Commands : []
    readonly property var activeCommands: commandTab === 0 ? installCmds : uninstallCmds
    readonly property string activeNotes: commandTab === 0
                                          ? (detail.installNotes ? String(detail.installNotes) : "")
                                          : (detail.uninstallNotes ? String(detail.uninstallNotes) : "")

    readonly property var itemBackups: {
        if (detail && detail.itemBackups && detail.itemBackups.length > 0)
            return detail.itemBackups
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

    readonly property string stockDiffText: detail && detail.diffText ? String(detail.diffText) : ""
    readonly property string liveDiffText: detail && detail.liveDiffText ? String(detail.liveDiffText) : ""
    readonly property bool hasLiveDiff: liveDiffText.length > 0
    readonly property bool hasStockDiff: stockDiffText.length > 0
    readonly property bool showingLiveDiff: hasLiveDiff && (diffSourceTab === 0 || !hasStockDiff)
    readonly property string activeDiffText: showingLiveDiff ? liveDiffText : stockDiffText
    readonly property int activeDiffAdded: showingLiveDiff
                                           ? Number(detail.liveDiffAddedLines || 0)
                                           : Number(detail.diffAddedLines || 0)
    readonly property int activeDiffRemoved: showingLiveDiff
                                             ? Number(detail.liveDiffRemovedLines || 0)
                                             : Number(detail.diffRemovedLines || 0)
    readonly property int activeDiffLineCount: activeDiffText.length > 0 ? activeDiffText.split("\n").length : 0
    readonly property string activeDiffHtml: ui.diffToRichHtml(activeDiffText, diffExpanded ? 0 : 60)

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
        if (detail && detail.hasHighRiskWarning !== undefined)
            return Boolean(detail.hasHighRiskWarning)
        if (localModLines.length > 0)
            return true
        for (let i = 0; i < warningLines.length; ++i) {
            const s = warningLines[i].toLowerCase()
            if (s.indexOf("/etc") >= 0 || s.indexOf("pam") >= 0 || s.indexOf("bar host") >= 0 || s.indexOf("destructive") >= 0)
                return true
        }
        return false
    }

    readonly property string machineModifiedAt: detail.machineModifiedAt ? String(detail.machineModifiedAt) : ""
    readonly property string machineCreatedAt: detail.machineCreatedAt ? String(detail.machineCreatedAt) : ""
    readonly property string machineTimestampSource: detail.machineTimestampSource ? String(detail.machineTimestampSource) : ""
    readonly property string manifestUpdatedAt: detail.manifestUpdatedAt ? String(detail.manifestUpdatedAt) : ""
    readonly property string manifestAddedAt: detail.manifestAddedAt ? String(detail.manifestAddedAt) : ""
    readonly property string upstreamCommitAt: detail.upstreamCommitAt ? String(detail.upstreamCommitAt) : ""
    readonly property string driftDirection: detail.driftDirection ? String(detail.driftDirection) : ""
    readonly property bool hasDistinctCreatedAt: {
        if (!machineCreatedAt || !machineModifiedAt)
            return false
        const a = new Date(machineCreatedAt).getTime()
        const b = new Date(machineModifiedAt).getTime()
        return !isNaN(a) && !isNaN(b) && Math.abs(b - a) >= 3600000
    }
    readonly property bool hasDistinctManifestAddedAt: {
        if (!manifestAddedAt || !manifestUpdatedAt)
            return false
        const a = new Date(manifestAddedAt).getTime()
        const b = new Date(manifestUpdatedAt).getTime()
        return !isNaN(a) && !isNaN(b) && Math.abs(b - a) >= 3600000
    }
    readonly property bool hasTimelineData: machineModifiedAt.length > 0
                                            || machineCreatedAt.length > 0
                                            || manifestUpdatedAt.length > 0
                                            || manifestAddedAt.length > 0
                                            || upstreamCommitAt.length > 0
    readonly property string deltaBadgeText: backend.importedMode
                                             ? ui.formatDeltaBadge(machineModifiedAt, manifestUpdatedAt, driftDirection)
                                             : ""
    readonly property color deltaBadgeColor: {
        if (driftDirection === "machine_newer") return ui.yellowColor
        if (driftDirection === "manifest_newer") return theme.accent
        if (driftDirection === "in_sync") return ui.greenColor
        return ui.secondaryText
    }
    readonly property var stackIdList: (!isStack && detail && detail.stackIds) ? detail.stackIds : []
    readonly property bool hasServiceMeta: Boolean(detail.schedule && String(detail.schedule).length > 0)
                                           || Boolean(detail.execStart && String(detail.execStart).length > 0)
                                           || Boolean(detail.group && String(detail.group).length > 0)

    Component.onCompleted: root.commandTab = root.primaryIsDestructive ? 1 : 0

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

    function copyDiff() {
        const txt = activeDiffText.length > 0 ? activeDiffText : String(detail.configContent || "")
        if (txt.length === 0)
            return
        backend.copyToClipboard(txt)
        diffCopiedFlash = true
        diffCopiedTimer.restart()
    }

    function commitNote() {
        if (!hasSelection || isStack)
            return
        const cur = detail.userNote ? String(detail.userNote) : ""
        if (noteField.text !== cur) {
            backend.setItemNote(String(detail.id), noteField.text)
            noteSavedFlash = true
            noteSavedTimer.restart()
        }
    }

    Timer {
        id: copiedTimer
        interval: 1400
        onTriggered: root.copiedFlash = false
    }

    Timer {
        id: diffCopiedTimer
        interval: 1400
        onTriggered: root.diffCopiedFlash = false
    }

    Timer {
        id: noteSavedTimer
        interval: 1400
        onTriggered: root.noteSavedFlash = false
    }

    Connections {
        target: backend
        function onSelectionChanged() {
            root.diffExpanded = false
            root.diffSourceTab = 0
            root.commandTab = root.primaryIsDestructive ? 1 : 0
            const noteVal = (backend.selectedDetail && backend.selectedDetail.userNote)
                            ? String(backend.selectedDetail.userNote)
                            : ""
            if (noteField.text !== noteVal)
                noteField.text = noteVal
            if (detailScroll.ScrollBar.vertical)
                detailScroll.ScrollBar.vertical.position = 0
        }
        function onStateChanged() {
            root.commandTab = root.primaryIsDestructive ? 1 : 0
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

                // Payload ready badge (when item carries embedded/bundle files for safe apply)
                Rectangle {
                    objectName: "detailPayloadBadge"
                    visible: !root.isStack && Boolean(root.detail.hasPayload)
                    implicitWidth: payLbl.implicitWidth + 14
                    implicitHeight: 24
                    radius: ui.pillRadius
                    color: ui.alpha(ui.cyanColor, ui.pillAlpha)
                    border.width: 1
                    border.color: ui.alpha(ui.cyanColor, 0.4)

                    Label {
                        id: payLbl
                        anchors.centerIn: parent
                        text: Number(root.detail.payloadFileCount || 0) > 0
                              ? qsTr("Payload ready (%Ln files)", "", Number(root.detail.payloadFileCount || 0))
                              : qsTr("Payload ready")
                        font.pixelSize: ui.fontCaption
                        font.weight: Font.Medium
                        color: ui.cyanColor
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

                // Plain-language 1-line human summary takeaway
                Rectangle {
                    objectName: "plainSummaryStrip"
                    Layout.fillWidth: true
                    visible: root.plainSummaryText.length > 0
                    implicitHeight: plainSumLbl.implicitHeight + 10
                    radius: ui.pillRadius
                    color: ui.alpha(theme.accent, theme.light ? 0.09 : 0.11)
                    border.width: 1
                    border.color: ui.alpha(theme.accent, 0.28)

                    Label {
                        id: plainSumLbl
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        verticalAlignment: Text.AlignVCenter
                        wrapMode: Text.Wrap
                        font.pixelSize: ui.fontCaption
                        font.weight: Font.Medium
                        color: theme.foreground
                        text: root.plainSummaryText
                    }
                }

                Label {
                    Layout.fillWidth: true
                    visible: text.length > 0 && text !== root.plainSummaryText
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

                // Bi-directional Pull to Manifest button when local machine diverges from open manifest
                OmakitButton {
                    objectName: "pullToManifestBtn"
                    visible: backend.importedMode
                             && !root.isStack
                             && root.detail.liveStatus === "differs"
                    text: qsTr("Pull to Manifest")
                    onClicked: backend.absorbItemToManifest(String(root.detail.id))
                    ToolTip.visible: hovered
                    ToolTip.delay: 400
                    ToolTip.text: qsTr("Absorb this machine's current state back into the open manifest")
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

            // 3b. Compact Plain-Language Safety & Reversibility Strip
            Rectangle {
                id: safetyStrip
                objectName: "detailSafetySummary"
                Layout.fillWidth: true
                visible: root.safetyImpactText.length > 0 || root.safetyReversibilityText.length > 0
                implicitHeight: safetyCol.implicitHeight + 16
                radius: theme.radius
                color: ui.cardColor
                border.width: 1
                border.color: Boolean(root.safetyObj.blocked)
                              ? ui.alpha(ui.redColor, 0.5)
                              : ui.borderColor

                ColumnLayout {
                    id: safetyCol
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 4

                    Label {
                        Layout.fillWidth: true
                        visible: root.safetyImpactText.length > 0
                        wrapMode: Text.Wrap
                        font.pixelSize: ui.fontCaption
                        color: theme.foreground
                        text: qsTr("Impact: %1").arg(root.safetyImpactText)
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: root.safetyReversibilityText.length > 0
                        wrapMode: Text.Wrap
                        font.pixelSize: ui.fontCaption
                        color: Boolean(root.safetyObj.willCreateBackup) ? ui.greenColor : ui.secondaryText
                        text: qsTr("Undo: %1").arg(root.safetyReversibilityText)
                    }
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
                clip: true
                color: ui.alpha(bannerColor, ui.pillAlpha)
                border.width: 1
                border.color: ui.alpha(bannerColor, 0.35)

                Rectangle {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.leftMargin: 1
                    anchors.topMargin: Math.max(1, Math.min(6, theme.radius))
                    anchors.bottomMargin: Math.max(1, Math.min(6, theme.radius))
                    width: 3
                    radius: Math.min(2, ui.pillRadius)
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

            // 4b. Dual-Column Timeline & Provenance Card (On This Machine vs In Manifest)
            Rectangle {
                id: timelineCard
                objectName: "timelineProvenanceCard"
                Layout.fillWidth: true
                visible: root.hasTimelineData
                implicitHeight: timelineCardCol.implicitHeight
                radius: theme.radius
                color: ui.cardColor
                border.width: 1
                border.color: ui.borderColor

                readonly property bool showManifestCol: backend.importedMode
                                                        || root.upstreamCommitAt.length > 0

                ColumnLayout {
                    id: timelineCardCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    spacing: 0

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.leftMargin: 12
                        Layout.rightMargin: 12
                        Layout.topMargin: 8
                        Layout.bottomMargin: 8
                        spacing: 8

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Timeline & Provenance")
                            font.pixelSize: ui.fontMicro
                            font.weight: Font.DemiBold
                            font.capitalization: Font.AllUppercase
                            font.letterSpacing: 0.8
                            color: ui.secondaryText
                        }

                        Rectangle {
                            visible: root.deltaBadgeText.length > 0
                            implicitWidth: deltaLbl.implicitWidth + 10
                            implicitHeight: 20
                            radius: ui.pillRadius
                            color: ui.alpha(root.deltaBadgeColor, ui.pillAlpha)
                            border.width: 1
                            border.color: ui.alpha(root.deltaBadgeColor, 0.4)

                            Label {
                                id: deltaLbl
                                anchors.centerIn: parent
                                text: root.deltaBadgeText
                                font.pixelSize: ui.fontMicro
                                font.weight: Font.Medium
                                color: root.deltaBadgeColor
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: ui.borderColor
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.margins: 12
                        spacing: 16

                        // Left Column: On This Machine
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.alignment: Qt.AlignTop
                            spacing: 3

                            RowLayout {
                                spacing: 6
                                Rectangle {
                                    Layout.preferredWidth: 6
                                    Layout.preferredHeight: 6
                                    radius: 3
                                    color: (root.machineModifiedAt.length > 0 || root.machineCreatedAt.length > 0)
                                           ? ui.greenColor
                                           : ui.tertiaryText
                                }
                                Label {
                                    text: qsTr("On This Machine")
                                    font.pixelSize: ui.fontCaption
                                    font.weight: Font.DemiBold
                                    color: ui.secondaryText
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                font.pixelSize: ui.fontBody
                                font.weight: Font.DemiBold
                                color: (root.machineModifiedAt.length > 0 || root.machineCreatedAt.length > 0)
                                       ? theme.foreground
                                       : ui.tertiaryText
                                text: {
                                    const ts = root.machineModifiedAt || root.machineCreatedAt
                                    if (!ts)
                                        return qsTr("Not recorded on this machine")
                                    const rel = ui.formatRelativeTime(ts)
                                    const abs = ui.formatTimestamp(ts)
                                    return rel === abs ? abs : qsTr("%1 · %2").arg(rel).arg(abs)
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                visible: root.machineTimestampSource.length > 0
                                wrapMode: Text.Wrap
                                font.pixelSize: ui.fontCaption
                                color: ui.tertiaryText
                                text: ui.timestampSourceLabel(root.machineTimestampSource)
                            }

                            Label {
                                Layout.fillWidth: true
                                visible: root.hasDistinctCreatedAt
                                wrapMode: Text.Wrap
                                font.pixelSize: ui.fontCaption
                                color: ui.secondaryText
                                text: qsTr("First added: %1").arg(ui.formatTimestamp(root.machineCreatedAt))
                            }
                        }

                        // Center vertical divider
                        Rectangle {
                            visible: timelineCard.showManifestCol
                            Layout.preferredWidth: 1
                            Layout.fillHeight: true
                            color: ui.borderColor
                        }

                        // Right Column: In Manifest
                        ColumnLayout {
                            visible: timelineCard.showManifestCol
                            Layout.fillWidth: true
                            Layout.alignment: Qt.AlignTop
                            spacing: 3

                            RowLayout {
                                spacing: 6
                                Rectangle {
                                    Layout.preferredWidth: 6
                                    Layout.preferredHeight: 6
                                    radius: 3
                                    color: (root.manifestUpdatedAt.length > 0 || root.manifestAddedAt.length > 0)
                                           ? theme.accent
                                           : ui.tertiaryText
                                }
                                Label {
                                    text: qsTr("In Manifest")
                                    font.pixelSize: ui.fontCaption
                                    font.weight: Font.DemiBold
                                    color: ui.secondaryText
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                font.pixelSize: ui.fontBody
                                font.weight: Font.DemiBold
                                color: (root.manifestUpdatedAt.length > 0 || root.manifestAddedAt.length > 0)
                                       ? theme.foreground
                                       : ui.tertiaryText
                                text: {
                                    const ts = root.manifestUpdatedAt || root.manifestAddedAt
                                    if (!ts)
                                        return qsTr("Unrecorded")
                                    const rel = ui.formatRelativeTime(ts)
                                    const abs = ui.formatTimestamp(ts)
                                    return rel === abs ? abs : qsTr("%1 · %2").arg(rel).arg(abs)
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                visible: root.hasDistinctManifestAddedAt
                                wrapMode: Text.Wrap
                                font.pixelSize: ui.fontCaption
                                color: ui.secondaryText
                                text: qsTr("First recorded: %1").arg(ui.formatTimestamp(root.manifestAddedAt))
                            }

                            Label {
                                Layout.fillWidth: true
                                visible: root.upstreamCommitAt.length > 0
                                wrapMode: Text.Wrap
                                font.pixelSize: ui.fontCaption
                                color: ui.tertiaryText
                                text: qsTr("Upstream commit: %1").arg(ui.formatTimestamp(root.upstreamCommitAt))
                            }
                        }
                    }

                    // Last Omakit action ledger line (when recorded in history.jsonl)
                    Rectangle {
                        visible: root.lastAppliedAt.length > 0
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: ui.borderColor
                    }

                    RowLayout {
                        visible: root.lastAppliedAt.length > 0
                        Layout.fillWidth: true
                        Layout.leftMargin: 12
                        Layout.rightMargin: 12
                        Layout.topMargin: 7
                        Layout.bottomMargin: 7
                        spacing: 8

                        Label {
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            font.pixelSize: ui.fontCaption
                            color: ui.secondaryText
                            text: qsTr("Last Omakit action: %1 · %2")
                                  .arg(ui.actionLabel(root.lastAppliedAction))
                                  .arg(ui.formatRelativeTime(root.lastAppliedAt))
                        }

                        OmakitButton {
                            visible: root.lastBackupId.length > 0
                            compact: true
                            text: qsTr("Preview Backup")
                            onClicked: root.requestPreviewBackup(root.lastBackupId)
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
                        text: root.rightToLeft ? "←" : "→"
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

                    // Card Header Bar (flush-right on wide screens, wraps cleanly at 760px in long locales)
                    Flow {
                        id: cmdHeaderFlow
                        Layout.fillWidth: true
                        Layout.margins: 10
                        spacing: 8

                        RowLayout {
                            id: cmdHeaderLeft
                            height: 26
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
                        }

                        Item {
                            readonly property real rem: cmdHeaderFlow.width - cmdHeaderLeft.implicitWidth - cmdHeaderRight.implicitWidth - 16
                            visible: rem > 0
                            width: Math.max(0, rem)
                            height: 1
                        }

                        RowLayout {
                            id: cmdHeaderRight
                            height: 26
                            spacing: 6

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

            // 7. 3-Way Selectable Unified Diff or Config Content Preview Card
            Rectangle {
                id: diffCard
                objectName: "detailDiffCard"
                Layout.fillWidth: true
                visible: root.hasLiveDiff || root.hasStockDiff || Boolean(root.detail.configContent && String(root.detail.configContent).length > 0)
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

                    Flow {
                        id: diffHeaderFlow
                        Layout.fillWidth: true
                        Layout.margins: 10
                        spacing: 8

                        RowLayout {
                            id: diffHeaderLeft
                            spacing: 8

                            ColumnLayout {
                                spacing: 2

                                RowLayout {
                                    spacing: 6

                                    Label {
                                        text: {
                                            if (root.showingLiveDiff)
                                                return qsTr("This Box vs Manifest")
                                            if (root.hasStockDiff)
                                                return backend.importedMode ? qsTr("Manifest vs Stock") : qsTr("Diff vs Stock")
                                            return qsTr("Config Content")
                                        }
                                        font.pixelSize: ui.fontMicro
                                        font.weight: Font.DemiBold
                                        font.capitalization: Font.AllUppercase
                                        font.letterSpacing: 0.8
                                        color: ui.secondaryText
                                    }

                                    // +N / -M line-delta pills
                                    Rectangle {
                                        visible: root.activeDiffText.length > 0 && root.activeDiffAdded > 0
                                        implicitWidth: addCntLbl.implicitWidth + 8
                                        implicitHeight: 16
                                        radius: ui.pillRadius
                                        color: ui.alpha(ui.greenColor, ui.pillAlpha)

                                        Label {
                                            id: addCntLbl
                                            anchors.centerIn: parent
                                            font.family: ui.monoFont
                                            font.pixelSize: ui.fontMicro
                                            font.weight: Font.DemiBold
                                            color: ui.greenColor
                                            text: "+%1".arg(ui.formatNumber(root.activeDiffAdded))
                                        }
                                    }

                                    Rectangle {
                                        visible: root.activeDiffText.length > 0 && root.activeDiffRemoved > 0
                                        implicitWidth: delCntLbl.implicitWidth + 8
                                        implicitHeight: 16
                                        radius: ui.pillRadius
                                        color: ui.alpha(ui.redColor, ui.pillAlpha)

                                        Label {
                                            id: delCntLbl
                                            anchors.centerIn: parent
                                            font.family: ui.monoFont
                                            font.pixelSize: ui.fontMicro
                                            font.weight: Font.DemiBold
                                            color: ui.redColor
                                            text: "-%1".arg(ui.formatNumber(root.activeDiffRemoved))
                                        }
                                    }
                                }

                                Label {
                                    visible: !root.showingLiveDiff && Boolean(root.detail.diffStockPath && String(root.detail.diffStockPath).length > 0)
                                    Layout.maximumWidth: Math.max(180, diffHeaderFlow.width - 20)
                                    elide: Text.ElideMiddle
                                    font.family: ui.monoFont
                                    font.pixelSize: ui.fontMicro
                                    color: ui.tertiaryText
                                    LayoutMirroring.enabled: false
                                    text: String(root.detail.diffStockPath || "")
                                }
                            }

                            // 3-Way Diff Source Toggle when both live and stock diffs exist
                            Rectangle {
                                visible: root.hasLiveDiff && root.hasStockDiff
                                implicitWidth: diffSwitchRow.implicitWidth + 4
                                implicitHeight: 24
                                radius: ui.pillRadius
                                color: ui.surfaceColor
                                border.width: 1
                                border.color: ui.borderColor

                                RowLayout {
                                    id: diffSwitchRow
                                    anchors.centerIn: parent
                                    spacing: 2

                                    Rectangle {
                                        implicitWidth: liveDiffTabLbl.implicitWidth + 10
                                        implicitHeight: 20
                                        radius: ui.pillRadius
                                        color: root.diffSourceTab === 0 ? theme.accent : "transparent"

                                        Label {
                                            id: liveDiffTabLbl
                                            anchors.centerIn: parent
                                            text: qsTr("vs Manifest")
                                            font.pixelSize: ui.fontMicro
                                            font.weight: root.diffSourceTab === 0 ? Font.DemiBold : Font.Normal
                                            color: root.diffSourceTab === 0 ? theme.accentForeground : ui.secondaryText
                                        }
                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: root.diffSourceTab = 0
                                        }
                                    }

                                    Rectangle {
                                        implicitWidth: stockDiffTabLbl.implicitWidth + 10
                                        implicitHeight: 20
                                        radius: ui.pillRadius
                                        color: root.diffSourceTab === 1 ? theme.accent : "transparent"

                                        Label {
                                            id: stockDiffTabLbl
                                            anchors.centerIn: parent
                                            text: qsTr("vs Stock")
                                            font.pixelSize: ui.fontMicro
                                            font.weight: root.diffSourceTab === 1 ? Font.DemiBold : Font.Normal
                                            color: root.diffSourceTab === 1 ? theme.accentForeground : ui.secondaryText
                                        }
                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: root.diffSourceTab = 1
                                        }
                                    }
                                }
                            }
                        }

                        Item {
                            readonly property real rem: diffHeaderFlow.width - diffHeaderLeft.implicitWidth - diffHeaderRight.implicitWidth - 16
                            visible: rem > 0
                            width: Math.max(0, rem)
                            height: 1
                        }

                        RowLayout {
                            id: diffHeaderRight
                            spacing: 6

                            OmakitButton {
                                visible: root.activeDiffLineCount > 60
                                compact: true
                                text: root.diffExpanded
                                      ? qsTr("Show Less")
                                      : qsTr("Show All (%1 lines)").arg(ui.formatNumber(root.activeDiffLineCount))
                                onClicked: root.diffExpanded = !root.diffExpanded
                            }

                            OmakitButton {
                                compact: true
                                text: root.diffCopiedFlash ? qsTr("Copied") : qsTr("Copy Diff")
                                onClicked: root.copyDiff()
                            }

                            OmakitButton {
                                visible: Boolean(root.detail.paths && root.detail.paths.length > 0)
                                compact: true
                                text: qsTr("Open in Editor")
                                onClicked: backend.openPathInEditor(String(root.detail.paths[0].path))
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: ui.borderColor
                    }

                    // Selectable syntax-colored unified diff (RichText LTR monospace)
                    TextEdit {
                        id: diffTextView
                        visible: root.activeDiffText.length > 0
                        Layout.fillWidth: true
                        Layout.margins: 10
                        readOnly: true
                        selectByMouse: true
                        textFormat: TextEdit.RichText
                        wrapMode: TextEdit.WrapAnywhere
                        font.family: ui.monoFont
                        font.pixelSize: ui.fontMono
                        color: theme.foreground
                        selectionColor: ui.selectionColor
                        selectedTextColor: theme.foreground
                        LayoutMirroring.enabled: false
                        horizontalAlignment: TextEdit.AlignLeft
                        text: root.activeDiffHtml
                    }

                    // Selectable raw config content excerpt when no unified diff is present
                    TextEdit {
                        visible: root.activeDiffText.length === 0 && Boolean(root.detail.configContent)
                        Layout.fillWidth: true
                        Layout.margins: 12
                        readOnly: true
                        selectByMouse: true
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.WrapAnywhere
                        font.family: ui.monoFont
                        font.pixelSize: ui.fontMono
                        color: theme.foreground
                        selectionColor: ui.selectionColor
                        selectedTextColor: theme.foreground
                        LayoutMirroring.enabled: false
                        horizontalAlignment: TextEdit.AlignLeft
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
                        text: qsTr("Preview Diff")
                        onClicked: {
                            if (root.itemBackups.length > 0)
                                root.requestPreviewBackup(String(root.itemBackups[0].backupId))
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

            // 10a. Notes & Curation Card (Items only: personal note, portability override, ignore/mute)
            Rectangle {
                id: curationCard
                objectName: "curationCard"
                Layout.fillWidth: true
                visible: !root.isStack
                implicitHeight: curationCol.implicitHeight
                radius: theme.radius
                color: ui.cardColor
                border.width: 1
                border.color: ui.borderColor

                ColumnLayout {
                    id: curationCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    spacing: 0

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.leftMargin: 12
                        Layout.rightMargin: 12
                        Layout.topMargin: 8
                        Layout.bottomMargin: 8
                        spacing: 8

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Notes & Curation")
                            font.pixelSize: ui.fontMicro
                            font.weight: Font.DemiBold
                            font.capitalization: Font.AllUppercase
                            font.letterSpacing: 0.8
                            color: ui.secondaryText
                        }

                        Label {
                            visible: root.noteSavedFlash
                            text: qsTr("Saved")
                            font.pixelSize: ui.fontMicro
                            font.weight: Font.DemiBold
                            color: ui.greenColor
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: ui.borderColor
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.margins: 12
                        spacing: 10

                        TextField {
                            id: noteField
                            objectName: "itemNoteField"
                            Layout.fillWidth: true
                            implicitHeight: 32
                            topInset: 0
                            bottomInset: 0
                            leftInset: 0
                            rightInset: 0
                            topPadding: 5
                            bottomPadding: 5
                            leftPadding: 10
                            rightPadding: 10
                            verticalAlignment: TextInput.AlignVCenter
                            placeholderText: text.length > 0 ? "" : qsTr("Add a personal note (why I changed this)…")
                            font.family: ui.uiFont
                            font.pixelSize: ui.fontCaption
                            color: theme.foreground
                            placeholderTextColor: ui.tertiaryText
                            Material.roundedScale: theme.radius
                            selectByMouse: true
                            text: root.detail.userNote ? String(root.detail.userNote) : ""
                            background: Rectangle {
                                radius: ui.pillRadius
                                color: ui.recessedColor
                                border.width: 1
                                border.color: noteField.activeFocus ? theme.accent : ui.controlBorder
                            }
                            onEditingFinished: root.commitNote()
                            Keys.onReturnPressed: {
                                root.commitNote()
                                root.noteEditingDone()
                            }
                            Keys.onEnterPressed: {
                                root.commitNote()
                                root.noteEditingDone()
                            }
                            Keys.onEscapePressed: {
                                noteField.text = root.detail.userNote ? String(root.detail.userNote) : ""
                                root.noteEditingDone()
                            }
                        }

                        Flow {
                            Layout.fillWidth: true
                            spacing: 8

                            RowLayout {
                                spacing: 6

                                Label {
                                    text: qsTr("Portability")
                                    font.pixelSize: ui.fontCaption
                                    color: ui.secondaryText
                                }

                                Rectangle {
                                    implicitWidth: portOverrideRow.implicitWidth + 4
                                    implicitHeight: 24
                                    radius: ui.pillRadius
                                    color: ui.recessedColor
                                    border.width: 1
                                    border.color: ui.borderColor

                                    RowLayout {
                                        id: portOverrideRow
                                        anchors.centerIn: parent
                                        spacing: 2

                                        Repeater {
                                            model: [
                                                { id: "", label: qsTr("Auto") },
                                                { id: "portable", label: qsTr("Portable") },
                                                { id: "personal", label: qsTr("Personal") },
                                                { id: "machine-specific", label: qsTr("Machine") }
                                            ]

                                            delegate: Rectangle {
                                                required property var modelData
                                                readonly property string curOv: root.detail.portabilityOverride
                                                                                ? String(root.detail.portabilityOverride)
                                                                                : ""
                                                readonly property bool active: curOv === modelData.id
                                                implicitWidth: poLbl.implicitWidth + 10
                                                implicitHeight: 20
                                                radius: ui.pillRadius
                                                color: active ? theme.accent : "transparent"

                                                Label {
                                                    id: poLbl
                                                    anchors.centerIn: parent
                                                    text: modelData.label
                                                    font.pixelSize: ui.fontMicro
                                                    font.weight: active ? Font.DemiBold : Font.Normal
                                                    color: active ? theme.accentForeground : ui.secondaryText
                                                }

                                                MouseArea {
                                                    anchors.fill: parent
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: backend.setItemPortabilityOverride(String(root.detail.id), modelData.id)
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            OmakitButton {
                                objectName: "toggleIgnoreBtn"
                                compact: true
                                implicitHeight: 24
                                highlighted: Boolean(root.detail.ignored)
                                text: Boolean(root.detail.ignored) ? qsTr("Unmute Item") : qsTr("Mute / Ignore")
                                onClicked: backend.setItemIgnored(String(root.detail.id), !Boolean(root.detail.ignored))
                                ToolTip.visible: hovered
                                ToolTip.delay: 450
                                ToolTip.text: qsTr("Hide intentional local deviations from default views")
                            }
                        }
                    }
                }
            }

            // 10b. Parent Composite Stack Back-Links
            ColumnLayout {
                Layout.fillWidth: true
                visible: root.stackIdList.length > 0
                spacing: 6

                Label {
                    text: qsTr("Part of Stack")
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
                        model: root.stackIdList
                        delegate: Rectangle {
                            id: stackChip
                            required property var modelData
                            readonly property string sid: String(modelData)
                            implicitWidth: stackChipRow.implicitWidth + 16
                            implicitHeight: 26
                            radius: ui.pillRadius
                            color: stackChipHover.hovered
                                   ? ui.alpha(theme.accent, ui.pillAlpha + 0.06)
                                   : ui.alpha(theme.accent, ui.pillAlpha)
                            border.width: 1
                            border.color: ui.alpha(theme.accent, 0.4)

                            HoverHandler { id: stackChipHover }

                            RowLayout {
                                id: stackChipRow
                                anchors.centerIn: parent
                                spacing: 5

                                Label {
                                    font.pixelSize: ui.fontCaption
                                    font.weight: Font.Medium
                                    color: theme.accent
                                    text: stackChip.sid.startsWith("stack:")
                                          ? stackChip.sid.slice(6)
                                          : stackChip.sid
                                }

                                Label {
                                    font.pixelSize: ui.fontCaption
                                    color: theme.accent
                                    text: root.rightToLeft ? "←" : "→"
                                }
                            }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    backend.stacksScope = true
                                    backend.selectStack(stackChip.sid)
                                }
                            }
                        }
                    }
                }
            }

            // 10c. Service / Timer / Package Group Details
            Rectangle {
                Layout.fillWidth: true
                visible: root.hasServiceMeta
                implicitHeight: svcMetaCol.implicitHeight + 20
                radius: theme.radius
                color: ui.cardColor
                border.width: 1
                border.color: ui.borderColor

                ColumnLayout {
                    id: svcMetaCol
                    anchors.fill: parent
                    anchors.margins: 10
                    spacing: 6

                    RowLayout {
                        Layout.fillWidth: true
                        visible: Boolean(root.detail.schedule && String(root.detail.schedule).length > 0)
                        spacing: 10

                        Label {
                            text: qsTr("Schedule")
                            font.pixelSize: ui.fontCaption
                            font.weight: Font.DemiBold
                            color: ui.secondaryText
                        }
                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.WrapAnywhere
                            font.family: ui.monoFont
                            font.pixelSize: ui.fontCaption
                            color: theme.foreground
                            LayoutMirroring.enabled: false
                            text: String(root.detail.schedule || "")
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        visible: Boolean(root.detail.execStart && String(root.detail.execStart).length > 0)
                        spacing: 10

                        Label {
                            text: qsTr("Command")
                            font.pixelSize: ui.fontCaption
                            font.weight: Font.DemiBold
                            color: ui.secondaryText
                        }
                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.WrapAnywhere
                            font.family: ui.monoFont
                            font.pixelSize: ui.fontCaption
                            color: theme.foreground
                            LayoutMirroring.enabled: false
                            text: String(root.detail.execStart || "")
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        visible: Boolean(root.detail.group && String(root.detail.group).length > 0)
                        spacing: 10

                        Label {
                            text: qsTr("Group")
                            font.pixelSize: ui.fontCaption
                            font.weight: Font.DemiBold
                            color: ui.secondaryText
                        }
                        Label {
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            font.pixelSize: ui.fontCaption
                            color: theme.foreground
                            text: String(root.detail.group || "")
                        }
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
                    text: qsTr("Source: %1").arg(ui.sourceTypeLabel(String(root.detail.sourceType || "")))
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
