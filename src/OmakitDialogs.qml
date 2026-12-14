import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Item {
    id: root

    required property var ui
    required property bool rightToLeft

    readonly property bool anyOpen: help.opened || quitDialog.opened || confirmActionDialog.opened || backupsDialog.opened
    readonly property alias helpPopup: help

    property string pendingTargetId: ""
    property bool pendingIsStack: false
    property string pendingActionKind: ""
    property string pendingTitle: ""
    property var pendingPlan: ({})

    signal quitConfirmed()

    function toggleHelp() {
        if (help.opened)
            help.close()
        else
            help.open()
    }

    function openBackups() {
        backend.refreshBackups()
        backupsDialog.open()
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

    // --- 1. Keyboard Shortcuts Overlay (? / F1) ---
    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        font.family: ui.uiFont
        Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, theme.light ? 0.35 : 0.58) }
        background: Rectangle {
            color: theme.background
            border.color: ui.selectionColor
            border.width: 1
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 14
            implicitWidth: 620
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
                columnSpacing: 28
                rowSpacing: 8

                Repeater {
                    model: [
                        { keys: "j / k  ↑ / ↓", action: qsTr("Move selection down or up") },
                        { keys: "g / G", action: qsTr("Jump to top or bottom of list") },
                        { keys: "Space", action: qsTr("Toggle queue or advance walkthrough") },
                        { keys: "Enter", action: qsTr("Run or confirm focused action") },
                        { keys: "/  Ctrl+F", action: qsTr("Search items, paths, and descriptions") },
                        { keys: "1 / 2 / 3", action: qsTr("Toggle Portable, Personal, Machine") },
                        { keys: "0", action: qsTr("Reset all filters") },
                        { keys: "T", action: qsTr("Switch between Stacks and Items") },
                        { keys: "C", action: qsTr("Open category filter") },
                        { keys: "O / Shift+O", action: qsTr("Open sort menu or reverse order") },
                        { keys: "W", action: qsTr("Toggle Guided Walkthrough mode") },
                        { keys: "S / I / B / R", action: qsTr("Skip, inspect, step back, or review queue") },
                        { keys: "U", action: qsTr("Switch Install / Uninstall command preview") },
                        { keys: "E", action: qsTr("Expand or collapse Execution Queue") },
                        { keys: "Ctrl+Enter", action: qsTr("Execute queued actions") },
                        { keys: "Ctrl+O", action: qsTr("Open external manifest") },
                        { keys: "Ctrl+E", action: qsTr("Export manifest") },
                        { keys: "Ctrl+R", action: qsTr("Re-scan live system") },
                        { keys: "Ctrl+L", action: qsTr("Return to This Box audit") },
                        { keys: "? / F1", action: qsTr("Show or hide the shortcuts") },
                        { keys: "Q / Ctrl+Q", action: qsTr("Quit") }
                    ]

                    delegate: RowLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 12

                        Rectangle {
                            Layout.preferredWidth: 104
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
        width: 560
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

        contentItem: Item {
            implicitWidth: 512
            implicitHeight: confirmCol.implicitHeight
            LayoutMirroring.enabled: root.rightToLeft
            LayoutMirroring.childrenInherit: true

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

    // --- 4. Recent Backups Restore Sheet ---
    Popup {
        id: backupsDialog
        objectName: "backupsDialog"
        anchors.centerIn: Overlay.overlay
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
            implicitWidth: 560
            spacing: 12
            LayoutMirroring.enabled: root.rightToLeft
            LayoutMirroring.childrenInherit: true

            RowLayout {
                Layout.fillWidth: true

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Recent Backups")
                    font.pixelSize: ui.fontHeading
                    font.weight: Font.DemiBold
                    color: theme.foreground
                }
                OmakitButton {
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

            Label {
                Layout.fillWidth: true
                visible: backend.recentBackups.length === 0
                horizontalAlignment: Text.AlignHCenter
                padding: 24
                text: qsTr("No backups saved yet. Snapshots are created automatically before reverting configs or removing local files.")
                wrapMode: Text.Wrap
                font.pixelSize: ui.fontBody
                color: ui.secondaryText
            }

            ListView {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(320, Math.max(80, backend.recentBackups.length * 64))
                visible: backend.recentBackups.length > 0
                clip: true
                spacing: 6
                model: backend.recentBackups
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                delegate: Rectangle {
                    required property var modelData
                    width: ListView.view.width
                    height: 58
                    radius: ui.pillRadius
                    color: ui.surfaceColor
                    border.width: 1
                    border.color: ui.borderColor

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        spacing: 10

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2

                            Label {
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                                text: modelData.itemName || modelData.itemId
                                font.pixelSize: ui.fontBody
                                font.weight: Font.DemiBold
                                color: theme.foreground
                            }
                            Label {
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                                text: ui.formatTimestamp(modelData.createdAt || "")
                                font.pixelSize: ui.fontCaption
                                color: ui.secondaryText
                            }
                        }

                        OmakitButton {
                            compact: true
                            text: qsTr("Restore")
                            onClicked: {
                                backend.restoreBackup(modelData.backupId)
                                backupsDialog.close()
                            }
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                OmakitButton {
                    text: qsTr("Close")
                    onClicked: backupsDialog.close()
                }
            }
        }
    }
}
