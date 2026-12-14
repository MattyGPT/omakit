import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Item {
    id: root

    required property var ui
    required property bool rightToLeft

    readonly property bool anyOpen: help.opened || quitDialog.opened || confirmActionDialog.opened || backupsDialog.opened || exportDialog.opened
    readonly property alias helpPopup: help

    property string pendingTargetId: ""
    property bool pendingIsStack: false
    property string pendingActionKind: ""
    property string pendingTitle: ""
    property var pendingPlan: ({})

    // History & Backups dialog state (0 = Backups, 1 = Activity History)
    property int historyTab: 0
    property string expandedBackupId: ""
    property var expandedBackupDiff: ({})
    property string confirmRestoreId: ""

    // Export for New Machine readiness sheet state (0 = JSON, 1 = Portable Bundle)
    property bool exportIncludePersonal: false
    property bool exportIncludeMachine: false
    property bool exportEmbedPayloads: true
    property int exportFormat: 0
    property var exportReadiness: ({})

    signal quitConfirmed()

    function refreshExportReadiness() {
        exportReadiness = backend.exportReadinessSummary(
            exportIncludePersonal,
            exportIncludeMachine,
            exportFormat === 1 ? true : exportEmbedPayloads
        )
    }

    function openExportSheet() {
        refreshExportReadiness()
        exportDialog.open()
    }

    function toggleHelp() {
        if (help.opened)
            help.close()
        else
            help.open()
    }

    function openBackups() {
        openHistoryBackups(0, "")
    }

    function openHistoryBackups(initialTab, previewBackupId) {
        backend.refreshBackups()
        backend.refreshActionHistory()
        historyTab = (initialTab === 1) ? 1 : 0
        confirmRestoreId = ""
        if (previewBackupId && String(previewBackupId).length > 0) {
            historyTab = 0
            expandedBackupId = String(previewBackupId)
            expandedBackupDiff = backend.previewBackupDiff(expandedBackupId)
        } else {
            expandedBackupId = ""
            expandedBackupDiff = ({})
        }
        backupsDialog.open()
    }

    function toggleBackupDiff(backupId) {
        if (expandedBackupId === backupId) {
            expandedBackupId = ""
            expandedBackupDiff = ({})
        } else {
            expandedBackupId = backupId
            expandedBackupDiff = backend.previewBackupDiff(backupId)
        }
    }

    function openQuitConfirm() {
        quitDialog.open()
    }

    function openConfirmAction(id, isStack, actionKind, title) {
        pendingTargetId = id
        pendingIsStack = isStack
        pendingActionKind = actionKind
        pendingTitle = title
        pendingPlan = backend.previewPlan(id, isStack, actionKind)
        confirmActionDialog.open()
    }

    function closeTopPopup() {
        if (help.opened) {
            help.close()
            return true
        }
        if (exportDialog.opened) {
            exportDialog.close()
            return true
        }
        if (backupsDialog.opened) {
            backupsDialog.close()
            return true
        }
        if (confirmActionDialog.opened) {
            confirmActionDialog.close()
            return true
        }
        if (quitDialog.opened) {
            quitDialog.close()
            return true
        }
        return false
    }

    function backupStatusLabel(st) {
        if (st === "modified") return qsTr("Modified")
        if (st === "missing") return qsTr("Missing")
        if (st === "identical") return qsTr("Identical")
        if (st === "binary") return qsTr("Binary")
        return st
    }

    function backupStatusColor(st) {
        if (st === "modified") return ui.yellowColor
        if (st === "missing") return ui.redColor
        if (st === "identical") return ui.greenColor
        return ui.secondaryText
    }

    // --- 1. Categorized Keyboard Shortcuts Overlay (? / F1) ---
    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        width: Overlay.overlay ? Math.min(680, Overlay.overlay.width - 48) : 640
        modal: true
        focus: true
        padding: 20
        font.family: ui.uiFont
        Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, theme.light ? 0.35 : 0.58) }
        background: Rectangle {
            color: theme.background
            border.color: ui.selectionColor
            border.width: 1
            radius: theme.radius
        }

        ColumnLayout {
            anchors.left: parent.left
            anchors.right: parent.right
            spacing: 14
            LayoutMirroring.enabled: root.rightToLeft
            LayoutMirroring.childrenInherit: true

            RowLayout {
                Layout.fillWidth: true

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Keyboard Shortcuts")
                    font.pixelSize: ui.fontHeading
                    font.weight: Font.DemiBold
                    color: theme.foreground
                }
                Label {
                    text: qsTr("Esc to close")
                    font.pixelSize: ui.fontCaption
                    color: ui.secondaryText
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: ui.borderColor
            }

            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 24
                rowSpacing: 14

                Repeater {
                    model: [
                        {
                            section: qsTr("Navigation"),
                            items: [
                                { keys: "j / k  ↑ / ↓", action: qsTr("Move selection down or up") },
                                { keys: "PgUp / PgDn", action: qsTr("Page up or down in list") },
                                { keys: "g / G  Home / End", action: qsTr("Jump to top or bottom of list") },
                                { keys: "T", action: qsTr("Switch between Stacks and Items") }
                            ]
                        },
                        {
                            section: qsTr("Filtering & Sorting"),
                            items: [
                                { keys: "/  Ctrl+F", action: qsTr("Search items, paths, and descriptions") },
                                { keys: "1 / 2 / 3", action: qsTr("Toggle Portable, Personal, Machine") },
                                { keys: "0", action: qsTr("Reset all filters") },
                                { keys: "C", action: qsTr("Open category filter") },
                                { keys: "O / Shift+O", action: qsTr("Open sort menu or reverse order") }
                            ]
                        },
                        {
                            section: qsTr("Actions & Queue"),
                            items: [
                                { keys: "Space", action: qsTr("Toggle queue or advance walkthrough") },
                                { keys: "Enter", action: qsTr("Run or confirm focused action") },
                                { keys: "U", action: qsTr("Switch Install / Uninstall command preview") },
                                { keys: "Y", action: qsTr("Copy active commands") },
                                { keys: "Ctrl+A", action: qsTr("Queue all visible items") },
                                { keys: "E / Ctrl+Enter", action: qsTr("Toggle or run Execution Queue") }
                            ]
                        },
                        {
                            section: qsTr("Walkthrough & Files"),
                            items: [
                                { keys: "W", action: qsTr("Toggle Guided Walkthrough mode") },
                                { keys: "S / I / B / R", action: qsTr("Skip, inspect, step back, or review queue") },
                                { keys: "Backspace", action: qsTr("Step back in walkthrough") },
                                { keys: "H", action: qsTr("Open Backups & Activity History") },
                                { keys: "Ctrl+O / Ctrl+E", action: qsTr("Open or export manifest") },
                                { keys: "Ctrl+R / Ctrl+L", action: qsTr("Re-scan or return to This Box") },
                                { keys: "? / F1  Q", action: qsTr("Shortcuts overlay or quit") }
                            ]
                        }
                    ]

                    delegate: ColumnLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignTop
                        spacing: 6

                        Label {
                            Layout.fillWidth: true
                            text: modelData.section
                            font.pixelSize: ui.fontMicro
                            font.weight: Font.DemiBold
                            font.capitalization: Font.AllUppercase
                            font.letterSpacing: 0.8
                            color: ui.tertiaryText
                        }

                        Repeater {
                            model: modelData.items
                            delegate: RowLayout {
                                required property var modelData
                                Layout.fillWidth: true
                                spacing: 10

                                Rectangle {
                                    Layout.preferredWidth: 112
                                    implicitHeight: 22
                                    radius: ui.pillRadius
                                    color: ui.controlFill
                                    border.width: 1
                                    border.color: ui.controlBorder

                                    Label {
                                        anchors.centerIn: parent
                                        width: parent.width - 8
                                        horizontalAlignment: Text.AlignHCenter
                                        elide: Text.ElideRight
                                        text: modelData.keys
                                        color: theme.accent
                                        font.family: ui.monoFont
                                        font.pixelSize: ui.fontMicro
                                        font.bold: true
                                    }
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: modelData.action
                                    font.family: ui.uiFont
                                    font.pixelSize: ui.fontCaption
                                    color: theme.foreground
                                    wrapMode: Text.Wrap
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // --- 2. Quit Confirmation Dialog ---
    Dialog {
        id: quitDialog
        objectName: "quitDialog"
        anchors.centerIn: Overlay.overlay
        width: 460
        modal: true
        focus: true
        font.family: ui.uiFont
        Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, theme.light ? 0.35 : 0.58) }
        title: backend.hasRunningJobs ? qsTr("Tasks Still Running") : qsTr("Quit Omakit?")
        Material.roundedScale: theme.radius
        background: Rectangle {
            color: theme.background
            border.color: ui.selectionColor
            border.width: 1
            radius: theme.radius
        }

        contentItem: Item {
            implicitWidth: 412
            implicitHeight: quitCol.implicitHeight
            LayoutMirroring.enabled: root.rightToLeft
            LayoutMirroring.childrenInherit: true
            focus: true
            Keys.onReturnPressed: quitDialog.accept()
            Keys.onEnterPressed: quitDialog.accept()

            ColumnLayout {
                id: quitCol
                anchors.left: parent.left
                anchors.right: parent.right
                spacing: 12

                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    font.pixelSize: ui.fontBody
                    color: theme.foreground
                    text: backend.hasRunningJobs
                          ? qsTr("System tasks are still running. Closing the window lets the active transaction finish safely in the background.")
                          : qsTr("You have %Ln queued actions that have not run yet. Quit anyway?", "", backend.queuedCount)
                }
            }
        }

        footer: DialogButtonBox {
            LayoutMirroring.enabled: root.rightToLeft
            LayoutMirroring.childrenInherit: true
            background: Rectangle { color: "transparent" }

            OmakitButton {
                text: backend.hasRunningJobs ? qsTr("Keep Open") : qsTr("Cancel")
                DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
            }

            OmakitButton {
                id: quitConfirmBtn
                text: backend.hasRunningJobs ? qsTr("Close Window") : qsTr("Quit")
                highlighted: true
                DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
            }
        }

        onAccepted: root.quitConfirmed()
    }

    // --- 3. Destructive / Privileged Action Pre-Flight Dialog ---
    Dialog {
        id: confirmActionDialog
        objectName: "confirmActionDialog"
        anchors.centerIn: Overlay.overlay
        width: 580
        modal: true
        focus: true
        font.family: ui.uiFont
        Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, theme.light ? 0.35 : 0.58) }
        title: qsTr("Confirm %1").arg(ui.actionLabel(root.pendingActionKind))
        Material.roundedScale: theme.radius
        background: Rectangle {
            color: theme.background
            border.color: ui.selectionColor
            border.width: 1
            radius: theme.radius
        }

        readonly property bool isDestructive: root.pendingActionKind === "uninstall" || root.pendingActionKind === "disable"
        readonly property bool blocked: Boolean(root.pendingPlan && root.pendingPlan.blockedByStockBase)
        readonly property bool hasCascades: Boolean(root.pendingPlan && root.pendingPlan.cascadeRemovals && root.pendingPlan.cascadeRemovals.length > 0)
        readonly property bool hasWarnings: Boolean(root.pendingPlan && root.pendingPlan.warnings && root.pendingPlan.warnings.length > 0)
        readonly property bool hasElevation: Boolean(root.pendingPlan && Number(root.pendingPlan.elevatedStepCount || 0) > 0)
        readonly property bool hasBackups: Boolean(root.pendingPlan && root.pendingPlan.backupPaths && root.pendingPlan.backupPaths.length > 0)
        readonly property bool hasCommands: Boolean(root.pendingPlan && root.pendingPlan.commands && root.pendingPlan.commands.length > 0)
        readonly property var safety: (root.pendingPlan && root.pendingPlan.safetySummary) ? root.pendingPlan.safetySummary : ({})
        readonly property bool hasSafety: Boolean(safety.impactText && String(safety.impactText).length > 0)
                                          || Boolean(safety.reversibilityText && String(safety.reversibilityText).length > 0)

        contentItem: Item {
            implicitWidth: 532
            implicitHeight: confirmCol.implicitHeight
            LayoutMirroring.enabled: root.rightToLeft
            LayoutMirroring.childrenInherit: true
            focus: true
            Keys.onReturnPressed: if (!confirmActionDialog.blocked) confirmActionDialog.accept()
            Keys.onEnterPressed: if (!confirmActionDialog.blocked) confirmActionDialog.accept()

            ColumnLayout {
                id: confirmCol
                anchors.left: parent.left
                anchors.right: parent.right
                spacing: 12

                Label {
                    Layout.fillWidth: true
                    text: root.pendingTitle
                    font.pixelSize: ui.fontRowTitle
                    font.weight: Font.DemiBold
                    color: theme.foreground
                    wrapMode: Text.Wrap
                }

                // Plain-language Impact & Reversibility summary
                Rectangle {
                    Layout.fillWidth: true
                    visible: confirmActionDialog.hasSafety
                    implicitHeight: dlgSafetyCol.implicitHeight + 16
                    radius: ui.pillRadius
                    color: ui.cardColor
                    border.width: 1
                    border.color: ui.borderColor

                    ColumnLayout {
                        id: dlgSafetyCol
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 4

                        Label {
                            Layout.fillWidth: true
                            visible: Boolean(confirmActionDialog.safety.impactText && String(confirmActionDialog.safety.impactText).length > 0)
                            wrapMode: Text.Wrap
                            font.pixelSize: ui.fontCaption
                            color: theme.foreground
                            text: qsTr("Impact: %1").arg(String(confirmActionDialog.safety.impactText || ""))
                        }

                        Label {
                            Layout.fillWidth: true
                            visible: Boolean(confirmActionDialog.safety.reversibilityText && String(confirmActionDialog.safety.reversibilityText).length > 0)
                            wrapMode: Text.Wrap
                            font.pixelSize: ui.fontCaption
                            color: Boolean(confirmActionDialog.safety.willCreateBackup) ? ui.greenColor : ui.secondaryText
                            text: qsTr("Undo: %1").arg(String(confirmActionDialog.safety.reversibilityText || ""))
                        }
                    }
                }

                // Cascade removal block or warning
                Rectangle {
                    Layout.fillWidth: true
                    visible: confirmActionDialog.blocked || confirmActionDialog.hasCascades
                    implicitHeight: cascadeCol.implicitHeight + 16
                    radius: ui.pillRadius
                    color: ui.alpha(ui.redColor, ui.pillAlpha)
                    border.width: 1
                    border.color: ui.alpha(ui.redColor, 0.45)

                    ColumnLayout {
                        id: cascadeCol
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 4

                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            font.pixelSize: ui.fontCaption
                            font.bold: true
                            color: ui.redColor
                            text: confirmActionDialog.blocked
                                  ? qsTr("Blocked: removing this would remove protected stock Omarchy packages.")
                                  : qsTr("Removing this will also remove dependent packages:")
                        }

                        Label {
                            Layout.fillWidth: true
                            visible: confirmActionDialog.hasCascades
                            wrapMode: Text.Wrap
                            font.family: ui.monoFont
                            font.pixelSize: ui.fontCaption
                            color: theme.foreground
                            LayoutMirroring.enabled: false
                            LayoutMirroring.childrenInherit: true
                            text: confirmActionDialog.hasCascades ? root.pendingPlan.cascadeRemovals.join(", ") : ""
                        }
                    }
                }

                // Plan warnings & elevation notice
                Rectangle {
                    Layout.fillWidth: true
                    visible: confirmActionDialog.hasWarnings || confirmActionDialog.hasElevation || confirmActionDialog.hasBackups
                    implicitHeight: warnCol.implicitHeight + 16
                    radius: ui.pillRadius
                    color: ui.alpha(ui.yellowColor, ui.pillAlpha)
                    border.width: 1
                    border.color: ui.alpha(ui.yellowColor, 0.4)

                    ColumnLayout {
                        id: warnCol
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 4

                        Label {
                            Layout.fillWidth: true
                            visible: confirmActionDialog.hasElevation
                            wrapMode: Text.Wrap
                            font.pixelSize: ui.fontCaption
                            color: ui.yellowColor
                            text: qsTr("Requires administrator approval via polkit (pkexec).")
                        }

                        Label {
                            Layout.fillWidth: true
                            visible: confirmActionDialog.hasBackups
                            wrapMode: Text.Wrap
                            font.pixelSize: ui.fontCaption
                            color: theme.foreground
                            text: qsTr("Backup snapshot will be saved to %1 before changes.").arg(backend.defaultBackupDir)
                        }

                        Repeater {
                            model: confirmActionDialog.hasWarnings ? root.pendingPlan.warnings : []
                            delegate: Label {
                                required property var modelData
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                font.pixelSize: ui.fontCaption
                                color: theme.foreground
                                text: "• " + String(modelData)
                            }
                        }
                    }
                }

                // Exact commands to run (always LTR monospace).
                Rectangle {
                    Layout.fillWidth: true
                    visible: confirmActionDialog.hasCommands
                    implicitHeight: Math.min(180, cmdCol.implicitHeight + 16)
                    radius: ui.pillRadius
                    color: ui.recessedColor
                    border.width: 1
                    border.color: ui.borderColor

                    Flickable {
                        anchors.fill: parent
                        anchors.margins: 8
                        clip: true
                        contentWidth: width
                        contentHeight: cmdCol.implicitHeight
                        boundsBehavior: Flickable.StopAtBounds

                        ColumnLayout {
                            id: cmdCol
                            width: parent.width
                            spacing: 4
                            LayoutMirroring.enabled: false
                            LayoutMirroring.childrenInherit: true

                            Repeater {
                                model: confirmActionDialog.hasCommands ? root.pendingPlan.commands : []
                                delegate: Label {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    wrapMode: Text.WrapAnywhere
                                    font.family: ui.monoFont
                                    font.pixelSize: ui.fontMono
                                    color: String(modelData).trim().startsWith("#") ? ui.secondaryText : theme.foreground
                                    text: String(modelData).trim().startsWith("#") ? String(modelData) : ("$ " + String(modelData))
                                }
                            }
                        }
                    }
                }
            }
        }

        footer: DialogButtonBox {
            LayoutMirroring.enabled: root.rightToLeft
            LayoutMirroring.childrenInherit: true
            background: Rectangle { color: "transparent" }

            OmakitButton {
                text: qsTr("Cancel")
                DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
            }

            OmakitButton {
                id: runConfirmBtn
                enabled: !confirmActionDialog.blocked
                text: qsTr("Run Now")
                highlighted: true
                danger: confirmActionDialog.isDestructive
                DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
            }
        }

        onAccepted: {
            if (!blocked && pendingTargetId !== "")
                backend.runSingleNow(pendingTargetId, pendingIsStack, pendingActionKind)
        }
    }

    // --- 4. Two-Tab History & Backups Sheet (Backups + Diff-Before-Restore | Activity History) ---
    Popup {
        id: backupsDialog
        objectName: "backupsDialog"
        anchors.centerIn: Overlay.overlay
        width: Overlay.overlay ? Math.min(720, Overlay.overlay.width - 48) : 680
        height: Overlay.overlay ? Math.min(580, Overlay.overlay.height - 64) : 520
        modal: true
        focus: true
        padding: 20
        font.family: ui.uiFont
        Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, theme.light ? 0.35 : 0.58) }
        background: Rectangle {
            color: theme.background
            border.color: ui.selectionColor
            border.width: 1
            radius: theme.radius
        }

        contentItem: ColumnLayout {
            spacing: 12
            LayoutMirroring.enabled: root.rightToLeft
            LayoutMirroring.childrenInherit: true

            // Top Header: Segmented Tab Switcher + Storage Badge + Actions
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Rectangle {
                    implicitWidth: histTabRow.implicitWidth + 4
                    implicitHeight: 28
                    radius: ui.pillRadius
                    color: ui.recessedColor
                    border.width: 1
                    border.color: ui.controlBorder

                    RowLayout {
                        id: histTabRow
                        anchors.centerIn: parent
                        spacing: 2

                        Rectangle {
                            objectName: "historyBackupsTab"
                            implicitWidth: bkTabLbl.implicitWidth + 14
                            implicitHeight: 24
                            radius: ui.pillRadius
                            color: root.historyTab === 0 ? theme.accent : "transparent"

                            Label {
                                id: bkTabLbl
                                anchors.centerIn: parent
                                text: qsTr("Backups (%1)").arg(ui.formatNumber(backend.recentBackups.length))
                                font.pixelSize: ui.fontCaption
                                font.weight: root.historyTab === 0 ? Font.DemiBold : Font.Normal
                                color: root.historyTab === 0 ? theme.accentForeground : ui.secondaryText
                            }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.historyTab = 0
                            }
                        }

                        Rectangle {
                            objectName: "historyActivityTab"
                            implicitWidth: actTabLbl.implicitWidth + 14
                            implicitHeight: 24
                            radius: ui.pillRadius
                            color: root.historyTab === 1 ? theme.accent : "transparent"

                            Label {
                                id: actTabLbl
                                anchors.centerIn: parent
                                text: qsTr("Activity History (%1)").arg(ui.formatNumber(backend.actionHistory.length))
                                font.pixelSize: ui.fontCaption
                                font.weight: root.historyTab === 1 ? Font.DemiBold : Font.Normal
                                color: root.historyTab === 1 ? theme.accentForeground : ui.secondaryText
                            }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.historyTab = 1
                            }
                        }
                    }
                }

                Label {
                    visible: root.historyTab === 0 && backend.backupsTotalBytes > 0
                    font.pixelSize: ui.fontMicro
                    color: ui.tertiaryText
                    text: ui.formatBytes(backend.backupsTotalBytes)
                }

                Item { Layout.fillWidth: true }

                OmakitButton {
                    visible: root.historyTab === 0 && backend.recentBackups.length > 10
                    compact: true
                    text: qsTr("Prune Old")
                    onClicked: backend.pruneBackups(10, 0)
                    ToolTip.visible: hovered
                    ToolTip.delay: 400
                    ToolTip.text: qsTr("Keep the 10 most recent backups and remove older snapshots")
                }

                OmakitButton {
                    visible: root.historyTab === 0
                    compact: true
                    text: qsTr("Open Folder")
                    onClicked: backend.revealPath(backend.defaultBackupDir)
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: ui.borderColor
            }

            // Tab 0: Backups List with Inline Diff-Before-Restore & 2-Step Confirmation
            Item {
                visible: root.historyTab === 0
                Layout.fillWidth: true
                Layout.fillHeight: true

                Label {
                    anchors.centerIn: parent
                    width: parent.width - 48
                    visible: backend.recentBackups.length === 0
                    horizontalAlignment: Text.AlignHCenter
                    text: qsTr("No backups saved yet. Snapshots are created automatically before reverting configs or removing local files.")
                    wrapMode: Text.Wrap
                    font.pixelSize: ui.fontBody
                    color: ui.secondaryText
                }

                ListView {
                    anchors.fill: parent
                    visible: backend.recentBackups.length > 0
                    clip: true
                    spacing: 8
                    model: backend.recentBackups
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                    delegate: Rectangle {
                        id: bkCard
                        required property var modelData
                        readonly property string bid: String(modelData.backupId || "")
                        readonly property bool isExpanded: root.expandedBackupId === bid
                        readonly property bool isConfirming: root.confirmRestoreId === bid
                        readonly property var pathsList: modelData.paths || []

                        width: ListView.view.width
                        implicitHeight: bkCardCol.implicitHeight + 20
                        radius: ui.pillRadius
                        color: ui.surfaceColor
                        border.width: 1
                        border.color: isExpanded ? ui.alpha(theme.accent, 0.45) : ui.borderColor

                        ColumnLayout {
                            id: bkCardCol
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 10
                            spacing: 8

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2

                                    Label {
                                        Layout.fillWidth: true
                                        elide: Text.ElideRight
                                        text: String(bkCard.modelData.itemName || bkCard.modelData.itemId || "")
                                        font.pixelSize: ui.fontBody
                                        font.weight: Font.DemiBold
                                        color: theme.foreground
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        elide: Text.ElideRight
                                        font.pixelSize: ui.fontCaption
                                        color: ui.secondaryText
                                        text: {
                                            const ts = String(bkCard.modelData.createdAt || "")
                                            const sz = Number(bkCard.modelData.sizeBytes || 0)
                                            const base = ts ? qsTr("%1 · %2").arg(ui.formatRelativeTime(ts)).arg(ui.formatTimestamp(ts)) : ""
                                            return sz > 0 ? qsTr("%1 · %2").arg(base).arg(ui.formatBytes(sz)) : base
                                        }
                                    }
                                }

                                OmakitButton {
                                    compact: true
                                    text: bkCard.isExpanded ? qsTr("Hide Diff") : qsTr("Preview Diff")
                                    onClicked: root.toggleBackupDiff(bkCard.bid)
                                }

                                OmakitButton {
                                    visible: !bkCard.isConfirming
                                    compact: true
                                    highlighted: true
                                    text: qsTr("Restore")
                                    onClicked: root.confirmRestoreId = bkCard.bid
                                }

                                OmakitButton {
                                    visible: bkCard.isConfirming
                                    compact: true
                                    text: qsTr("Cancel")
                                    onClicked: root.confirmRestoreId = ""
                                }

                                OmakitButton {
                                    visible: bkCard.isConfirming
                                    compact: true
                                    highlighted: true
                                    danger: true
                                    text: qsTr("Confirm Restore")
                                    onClicked: {
                                        root.confirmRestoreId = ""
                                        backend.restoreBackup(bkCard.bid)
                                        backupsDialog.close()
                                    }
                                }

                                ToolButton {
                                    implicitWidth: 24
                                    implicitHeight: 24
                                    padding: 0
                                    text: "×"
                                    font.pixelSize: ui.fontBody
                                    Material.roundedScale: theme.radius
                                    focusPolicy: Qt.NoFocus
                                    ToolTip.visible: hovered
                                    ToolTip.delay: 400
                                    ToolTip.text: qsTr("Delete backup snapshot")
                                    onClicked: {
                                        if (root.expandedBackupId === bkCard.bid) {
                                            root.expandedBackupId = ""
                                            root.expandedBackupDiff = ({})
                                        }
                                        backend.deleteBackup(bkCard.bid)
                                    }
                                }
                            }

                            // Affected paths chips
                            Flow {
                                Layout.fillWidth: true
                                visible: bkCard.pathsList.length > 0
                                spacing: 4

                                Repeater {
                                    model: bkCard.pathsList
                                    delegate: Rectangle {
                                        required property var modelData
                                        implicitWidth: Math.min(bkCardCol.width, bkPathLbl.implicitWidth + 10)
                                        implicitHeight: 20
                                        radius: ui.pillRadius
                                        color: ui.recessedColor
                                        border.width: 1
                                        border.color: ui.borderColor

                                        Label {
                                            id: bkPathLbl
                                            anchors.centerIn: parent
                                            width: Math.min(implicitWidth, parent.width - 10)
                                            elide: Text.ElideMiddle
                                            font.family: ui.monoFont
                                            font.pixelSize: ui.fontMicro
                                            color: ui.secondaryText
                                            LayoutMirroring.enabled: false
                                            text: String(modelData)
                                        }
                                    }
                                }
                            }

                            // Inline Diff-Before-Restore Preview
                            Rectangle {
                                visible: bkCard.isExpanded
                                Layout.fillWidth: true
                                implicitHeight: bkDiffCol.implicitHeight + 16
                                radius: ui.pillRadius
                                color: ui.recessedColor
                                border.width: 1
                                border.color: ui.borderColor

                                ColumnLayout {
                                    id: bkDiffCol
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.margins: 8
                                    spacing: 8

                                    Label {
                                        Layout.fillWidth: true
                                        visible: !Boolean(root.expandedBackupDiff.ok)
                                        wrapMode: Text.Wrap
                                        font.pixelSize: ui.fontCaption
                                        color: ui.redColor
                                        text: String(root.expandedBackupDiff.error || qsTr("Could not compute restore diff."))
                                    }

                                    Repeater {
                                        model: Boolean(root.expandedBackupDiff.ok) && root.expandedBackupDiff.entries
                                               ? root.expandedBackupDiff.entries
                                               : []

                                        delegate: ColumnLayout {
                                            id: diffEntryCol
                                            required property var modelData
                                            readonly property string entrySt: String(modelData.status || "")
                                            readonly property color entryCol: root.backupStatusColor(entrySt)
                                            Layout.fillWidth: true
                                            spacing: 4

                                            RowLayout {
                                                Layout.fillWidth: true
                                                spacing: 6

                                                Label {
                                                    Layout.fillWidth: true
                                                    elide: Text.ElideMiddle
                                                    font.family: ui.monoFont
                                                    font.pixelSize: ui.fontCaption
                                                    color: theme.foreground
                                                    LayoutMirroring.enabled: false
                                                    text: String(diffEntryCol.modelData.displayPath || diffEntryCol.modelData.path || "")
                                                }

                                                Label {
                                                    visible: Number(diffEntryCol.modelData.addedLines || 0) > 0
                                                    font.family: ui.monoFont
                                                    font.pixelSize: ui.fontMicro
                                                    color: ui.greenColor
                                                    text: "+%1".arg(ui.formatNumber(diffEntryCol.modelData.addedLines))
                                                }

                                                Label {
                                                    visible: Number(diffEntryCol.modelData.removedLines || 0) > 0
                                                    font.family: ui.monoFont
                                                    font.pixelSize: ui.fontMicro
                                                    color: ui.redColor
                                                    text: "-%1".arg(ui.formatNumber(diffEntryCol.modelData.removedLines))
                                                }

                                                Rectangle {
                                                    implicitWidth: entStLbl.implicitWidth + 8
                                                    implicitHeight: 18
                                                    radius: ui.pillRadius
                                                    color: ui.alpha(diffEntryCol.entryCol, ui.pillAlpha)

                                                    Label {
                                                        id: entStLbl
                                                        anchors.centerIn: parent
                                                        font.pixelSize: ui.fontMicro
                                                        color: diffEntryCol.entryCol
                                                        text: root.backupStatusLabel(diffEntryCol.entrySt)
                                                    }
                                                }
                                            }

                                            TextEdit {
                                                visible: Boolean(diffEntryCol.modelData.unifiedDiff && String(diffEntryCol.modelData.unifiedDiff).length > 0)
                                                Layout.fillWidth: true
                                                readOnly: true
                                                selectByMouse: true
                                                textFormat: TextEdit.RichText
                                                wrapMode: TextEdit.WrapAnywhere
                                                font.family: ui.monoFont
                                                font.pixelSize: ui.fontMicro
                                                color: theme.foreground
                                                selectionColor: ui.selectionColor
                                                selectedTextColor: theme.foreground
                                                LayoutMirroring.enabled: false
                                                text: ui.diffToRichHtml(String(diffEntryCol.modelData.unifiedDiff || ""), 80)
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Tab 1: Durable Activity History Ledger (history.jsonl)
            Item {
                visible: root.historyTab === 1
                Layout.fillWidth: true
                Layout.fillHeight: true

                Label {
                    anchors.centerIn: parent
                    width: parent.width - 48
                    visible: backend.actionHistory.length === 0
                    horizontalAlignment: Text.AlignHCenter
                    text: qsTr("No Omakit actions recorded yet. Completed installs, reverts, and restores will appear here.")
                    wrapMode: Text.Wrap
                    font.pixelSize: ui.fontBody
                    color: ui.secondaryText
                }

                ListView {
                    anchors.fill: parent
                    visible: backend.actionHistory.length > 0
                    clip: true
                    spacing: 6
                    model: backend.actionHistory
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                    delegate: Rectangle {
                        id: histRow
                        required property var modelData
                        readonly property bool ok: Boolean(modelData.success)
                        readonly property color stColor: ok ? ui.greenColor : ui.redColor

                        width: ListView.view.width
                        implicitHeight: histRowInner.implicitHeight + 16
                        radius: ui.pillRadius
                        color: ui.surfaceColor
                        border.width: 1
                        border.color: ui.borderColor

                        RowLayout {
                            id: histRowInner
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 8
                            spacing: 10

                            Label {
                                Layout.preferredWidth: 16
                                horizontalAlignment: Text.AlignHCenter
                                font.pixelSize: ui.fontBody
                                font.bold: true
                                color: histRow.stColor
                                text: histRow.ok ? "✓" : "✕"
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 6

                                    Label {
                                        Layout.fillWidth: true
                                        elide: Text.ElideRight
                                        font.pixelSize: ui.fontBody
                                        font.weight: Font.DemiBold
                                        color: theme.foreground
                                        text: String(histRow.modelData.itemName || histRow.modelData.itemId || "")
                                    }

                                    Rectangle {
                                        implicitWidth: hActLbl.implicitWidth + 8
                                        implicitHeight: 18
                                        radius: ui.pillRadius
                                        color: ui.alpha(histRow.stColor, ui.pillAlpha)

                                        Label {
                                            id: hActLbl
                                            anchors.centerIn: parent
                                            font.pixelSize: ui.fontMicro
                                            color: histRow.stColor
                                            text: ui.actionLabel(String(histRow.modelData.action || ""))
                                        }
                                    }
                                }

                                Label {
                                    Layout.fillWidth: true
                                    elide: Text.ElideRight
                                    font.pixelSize: ui.fontCaption
                                    color: ui.secondaryText
                                    text: {
                                        const ts = String(histRow.modelData.timestamp || "")
                                        const dur = ui.formatDurationMs(histRow.modelData.durationMs)
                                        const base = ts ? qsTr("%1 · %2").arg(ui.formatRelativeTime(ts)).arg(ui.formatTimestamp(ts)) : ""
                                        return dur ? qsTr("%1 · %2").arg(base).arg(dur) : base
                                    }
                                }

                                Label {
                                    Layout.fillWidth: true
                                    visible: Boolean(histRow.modelData.errorText && String(histRow.modelData.errorText).length > 0)
                                    wrapMode: Text.Wrap
                                    font.pixelSize: ui.fontCaption
                                    color: ui.redColor
                                    text: String(histRow.modelData.errorText || "")
                                }
                            }

                            OmakitButton {
                                visible: Boolean(histRow.modelData.backupId && String(histRow.modelData.backupId).length > 0)
                                compact: true
                                text: qsTr("View Backup")
                                onClicked: {
                                    const bid = String(histRow.modelData.backupId)
                                    root.historyTab = 0
                                    root.expandedBackupId = bid
                                    root.expandedBackupDiff = backend.previewBackupDiff(bid)
                                }
                            }
                        }
                    }
                }
            }

            // Dialog Footer
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                OmakitButton {
                    visible: root.historyTab === 1 && backend.actionHistory.length > 0
                    compact: true
                    text: qsTr("Clear History")
                    onClicked: backend.clearActionHistory()
                }

                Item { Layout.fillWidth: true }

                OmakitButton {
                    text: qsTr("Close")
                    onClicked: backupsDialog.close()
                }
            }
        }
    }

    // --- 5. Export for New Machine Readiness Sheet (Single-File JSON & Portable Setup Bundle) ---
    Popup {
        id: exportDialog
        objectName: "exportDialog"
        anchors.centerIn: Overlay.overlay
        width: Overlay.overlay ? Math.min(640, Overlay.overlay.width - 48) : 600
        modal: true
        focus: true
        padding: 20
        font.family: ui.uiFont
        Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, theme.light ? 0.35 : 0.58) }
        background: Rectangle {
            color: theme.background
            border.color: ui.selectionColor
            border.width: 1
            radius: theme.radius
        }

        readonly property var rd: root.exportReadiness || ({})
        readonly property var rdWarnings: (rd && rd.warnings) ? rd.warnings : []

        contentItem: ColumnLayout {
            spacing: 14
            LayoutMirroring.enabled: root.rightToLeft
            LayoutMirroring.childrenInherit: true

            // Header
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Export for New Machine")
                        font.pixelSize: ui.fontHeading
                        font.weight: Font.DemiBold
                        color: theme.foreground
                    }

                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        font.pixelSize: ui.fontCaption
                        color: ui.secondaryText
                        text: qsTr("Choose which customization tiers to include and how to package files for bringing a fresh Omarchy installation up to parity.")
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: ui.borderColor
            }

            // Live Readiness Summary Cards
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Repeater {
                    model: [
                        {
                            value: Number(exportDialog.rd.autoRecreatableCount || 0),
                            label: qsTr("Auto-recreatable"),
                            color: ui.greenColor
                        },
                        {
                            value: Number(exportDialog.rd.totalExported || 0),
                            label: qsTr("Items Exported"),
                            color: theme.foreground
                        },
                        {
                            value: Number(exportDialog.rd.payloadItemCount || 0),
                            label: qsTr("Payload Files"),
                            color: theme.accent
                        },
                        {
                            value: Number(exportDialog.rd.redactedSecretCount || 0),
                            label: qsTr("Secrets Redacted"),
                            color: Number(exportDialog.rd.redactedSecretCount || 0) > 0 ? ui.cyanColor : ui.secondaryText
                        }
                    ]

                    delegate: Rectangle {
                        required property var modelData
                        Layout.fillWidth: true
                        implicitHeight: 50
                        radius: ui.pillRadius
                        color: ui.recessedColor
                        border.width: 1
                        border.color: ui.borderColor

                        ColumnLayout {
                            anchors.centerIn: parent
                            spacing: 1

                            Label {
                                Layout.alignment: Qt.AlignHCenter
                                text: ui.formatNumber(modelData.value)
                                font.pixelSize: ui.fontHeading
                                font.weight: Font.DemiBold
                                color: modelData.color
                            }
                            Label {
                                Layout.alignment: Qt.AlignHCenter
                                text: modelData.label
                                font.pixelSize: ui.fontMicro
                                color: ui.secondaryText
                            }
                        }
                    }
                }
            }

            // Tier Breakdown Strip
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                font.pixelSize: ui.fontCaption
                color: ui.secondaryText
                text: qsTr("Portable %1 · Personal %2 · Machine %3 · Manual steps %4")
                      .arg(ui.formatNumber(Number(exportDialog.rd.portableCount || 0)))
                      .arg(ui.formatNumber(Number(exportDialog.rd.personalCount || 0)))
                      .arg(ui.formatNumber(Number(exportDialog.rd.machineSpecificCount || 0)))
                      .arg(ui.formatNumber(Number(exportDialog.rd.manualOnlyCount || 0)))
            }

            // Tier Inclusion Toggles
            Flow {
                Layout.fillWidth: true
                spacing: 16

                CheckBox {
                    objectName: "exportIncludePersonalCheck"
                    padding: 0
                    focusPolicy: Qt.NoFocus
                    font.family: ui.uiFont
                    font.pixelSize: ui.fontCaption
                    Material.roundedScale: theme.radius
                    text: qsTr("Include Personal items")
                    checked: root.exportIncludePersonal
                    onToggled: {
                        root.exportIncludePersonal = checked
                        root.refreshExportReadiness()
                    }
                }

                CheckBox {
                    objectName: "exportIncludeMachineCheck"
                    padding: 0
                    focusPolicy: Qt.NoFocus
                    font.family: ui.uiFont
                    font.pixelSize: ui.fontCaption
                    Material.roundedScale: theme.radius
                    text: qsTr("Include Machine-specific items")
                    checked: root.exportIncludeMachine
                    onToggled: {
                        root.exportIncludeMachine = checked
                        root.refreshExportReadiness()
                    }
                }
            }

            // Format Selector (Option A: Single-File JSON vs Option B: Portable Setup Bundle)
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 8

                // Option A: Single-File Manifest (.json)
                Rectangle {
                    id: jsonFormatCard
                    objectName: "exportFormatJsonCard"
                    Layout.fillWidth: true
                    implicitHeight: jsonFmtCol.implicitHeight + 20
                    radius: ui.pillRadius
                    color: root.exportFormat === 0 ? ui.alpha(theme.accent, ui.pillAlpha) : ui.surfaceColor
                    border.width: 1
                    border.color: root.exportFormat === 0 ? ui.alpha(theme.accent, 0.55) : ui.borderColor

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            root.exportFormat = 0
                            root.refreshExportReadiness()
                        }
                    }

                    ColumnLayout {
                        id: jsonFmtCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 10
                        spacing: 6

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            Rectangle {
                                Layout.preferredWidth: 14
                                Layout.preferredHeight: 14
                                radius: 7
                                color: "transparent"
                                border.width: 2
                                border.color: root.exportFormat === 0 ? theme.accent : ui.tertiaryText

                                Rectangle {
                                    anchors.centerIn: parent
                                    visible: root.exportFormat === 0
                                    width: 6
                                    height: 6
                                    radius: 3
                                    color: theme.accent
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Single-File Manifest (.json)")
                                font.pixelSize: ui.fontBody
                                font.weight: Font.DemiBold
                                color: theme.foreground
                            }

                            Label {
                                font.family: ui.monoFont
                                font.pixelSize: ui.fontMicro
                                color: ui.secondaryText
                                text: ui.formatBytes(exportDialog.rd.estimatedJsonBytes || 0)
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            Layout.leftMargin: 22
                            wrapMode: Text.Wrap
                            font.pixelSize: ui.fontCaption
                            color: ui.secondaryText
                            text: qsTr("Git-friendly JSON manifest for sharing or version control.")
                        }

                        CheckBox {
                            objectName: "exportEmbedPayloadsCheck"
                            Layout.leftMargin: 22
                            padding: 0
                            focusPolicy: Qt.NoFocus
                            enabled: root.exportFormat === 0
                            opacity: enabled ? 1.0 : 0.55
                            font.family: ui.uiFont
                            font.pixelSize: ui.fontCaption
                            Material.roundedScale: theme.radius
                            text: qsTr("Embed redacted config, hook, and script payloads")
                            checked: root.exportEmbedPayloads
                            onToggled: {
                                root.exportEmbedPayloads = checked
                                root.refreshExportReadiness()
                            }
                        }
                    }
                }

                // Option B: Portable Setup Bundle (.omakit-bundle.tar.zst)
                Rectangle {
                    id: bundleFormatCard
                    objectName: "exportFormatBundleCard"
                    Layout.fillWidth: true
                    implicitHeight: bdlFmtCol.implicitHeight + 20
                    radius: ui.pillRadius
                    color: root.exportFormat === 1 ? ui.alpha(theme.accent, ui.pillAlpha) : ui.surfaceColor
                    border.width: 1
                    border.color: root.exportFormat === 1 ? ui.alpha(theme.accent, 0.55) : ui.borderColor

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            root.exportFormat = 1
                            root.refreshExportReadiness()
                        }
                    }

                    ColumnLayout {
                        id: bdlFmtCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 10
                        spacing: 6

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            Rectangle {
                                Layout.preferredWidth: 14
                                Layout.preferredHeight: 14
                                radius: 7
                                color: "transparent"
                                border.width: 2
                                border.color: root.exportFormat === 1 ? theme.accent : ui.tertiaryText

                                Rectangle {
                                    anchors.centerIn: parent
                                    visible: root.exportFormat === 1
                                    width: 6
                                    height: 6
                                    radius: 3
                                    color: theme.accent
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Portable Setup Bundle (.omakit-bundle.tar.zst)")
                                font.pixelSize: ui.fontBody
                                font.weight: Font.DemiBold
                                color: theme.foreground
                            }

                            Label {
                                font.family: ui.monoFont
                                font.pixelSize: ui.fontMicro
                                color: ui.secondaryText
                                text: ui.formatBytes(exportDialog.rd.estimatedBundleBytes || 0)
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            Layout.leftMargin: 22
                            wrapMode: Text.Wrap
                            font.pixelSize: ui.fontCaption
                            color: ui.secondaryText
                            text: qsTr("Complete archive with manifest, redacted configs, hooks, local plugins & themes, and user fonts for one-step fresh-machine parity.")
                        }
                    }
                }
            }

            // Readiness Warnings
            Rectangle {
                Layout.fillWidth: true
                visible: exportDialog.rdWarnings.length > 0
                implicitHeight: expWarnCol.implicitHeight + 14
                radius: ui.pillRadius
                color: ui.alpha(ui.yellowColor, ui.pillAlpha)
                border.width: 1
                border.color: ui.alpha(ui.yellowColor, 0.4)

                ColumnLayout {
                    id: expWarnCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 7
                    spacing: 3

                    Repeater {
                        model: exportDialog.rdWarnings
                        delegate: Label {
                            required property var modelData
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            font.pixelSize: ui.fontCaption
                            color: theme.foreground
                            text: "• " + String(modelData)
                        }
                    }
                }
            }

            // Footer Buttons
            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Item { Layout.fillWidth: true }

                OmakitButton {
                    text: qsTr("Cancel")
                    onClicked: exportDialog.close()
                }

                OmakitButton {
                    objectName: "exportConfirmBtn"
                    highlighted: true
                    text: root.exportFormat === 1 ? qsTr("Export Bundle…") : qsTr("Export JSON…")
                    onClicked: {
                        exportDialog.close()
                        if (root.exportFormat === 1) {
                            backend.exportBundleDialog(root.exportIncludePersonal, root.exportIncludeMachine)
                        } else {
                            backend.exportManifestWithOptionsDialog(
                                root.exportIncludePersonal,
                                root.exportIncludeMachine,
                                root.exportEmbedPayloads
                            )
                        }
                    }
                }
            }
        }
    }
}
