import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Rectangle {
    id: root

    required property var ui
    required property bool rightToLeft
    property bool expanded: false
    property bool preflightPending: false
    property var preflightData: ({})
    property bool logCopied: false
    property int selectedJobIndex: -1
    property string selectedJobLabel: ""
    property string selectedJobLog: ""
    property bool followLog: true

    readonly property bool hasAnyJobs: backend.queue.count > 0
    readonly property int totalJobCount: backend.queue.count
    readonly property int doneJobCount: backend.succeededCount + backend.failedCount
    readonly property bool showProgressBar: totalJobCount > 0 && (backend.hasRunningJobs || doneJobCount > 0)
    readonly property bool showPostRun: !backend.hasRunningJobs
                                        && !backend.hasQueuedJobs
                                        && (backend.succeededCount > 0 || backend.failedCount > 0)
    readonly property int chromeHeight: 38
                                        + (showProgressBar ? 2 : 0)
                                        + (pfBanner.visible ? pfBanner.implicitHeight : 0)
                                        + (prBanner.visible ? prBanner.implicitHeight : 0)
                                        + (expanded ? 1 : 0)
    readonly property string displayedLogText: {
        if (selectedJobIndex >= 0 && selectedJobIndex < backend.queue.count)
            return selectedJobLog.length > 0 ? selectedJobLog : qsTr("No output recorded for this step yet.")
        return backend.queue.combinedLog.length > 0
               ? backend.queue.combinedLog
               : qsTr("Command output will stream here while queued actions run.")
    }

    color: ui.surfaceColor
    visible: hasAnyJobs || expanded
    implicitHeight: visible ? (expanded ? chromeHeight + backend.queueDrawerHeight : chromeHeight) : 0

    function requestExecuteQueue() {
        if (!backend.hasQueuedJobs || backend.hasRunningJobs)
            return
        if (backend.hasDestructiveQueued || backend.elevatedQueuedCount > 0) {
            preflightData = backend.preflightSummary()
            preflightPending = true
            expanded = true
            return
        }
        expanded = true
        backend.runQueue()
    }

    function confirmPreflightRun() {
        preflightPending = false
        backend.runQueue()
    }

    function cancelPreflight() {
        preflightPending = false
    }

    Connections {
        target: backend
        function onQueueStateChanged() {
            if (backend.hasRunningJobs)
                root.preflightPending = false
            if (!backend.hasQueuedJobs)
                root.preflightPending = false
            if (root.selectedJobIndex >= backend.queue.count) {
                root.selectedJobIndex = -1
                root.selectedJobLabel = ""
                root.selectedJobLog = ""
            }
        }
    }

    Timer {
        id: logCopyTimer
        interval: 1400
        onTriggered: root.logCopied = false
    }

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 1
        color: ui.borderColor
    }

    ColumnLayout {
        id: drawerCol
        anchors.fill: parent
        spacing: 0

        // --- Collapsed Summary Bar (38px) ---
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 38
            implicitHeight: 38

            MouseArea {
                anchors.fill: parent
                onClicked: root.expanded = !root.expanded
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: 10

                // Live status indicator dot
                Rectangle {
                    id: statusDot
                    Layout.preferredWidth: 8
                    Layout.preferredHeight: 8
                    radius: 4
                    color: {
                        if (backend.hasRunningJobs)
                            return theme.accent
                        if (backend.failedCount > 0)
                            return ui.redColor
                        if (backend.succeededCount > 0 && !backend.hasQueuedJobs)
                            return ui.greenColor
                        return backend.hasQueuedJobs ? theme.accent : ui.tertiaryText
                    }

                    SequentialAnimation on opacity {
                        running: backend.hasRunningJobs
                        loops: Animation.Infinite
                        NumberAnimation { from: 1.0; to: 0.3; duration: 600 }
                        NumberAnimation { from: 0.3; to: 1.0; duration: 600 }
                    }
                }

                Label {
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    font.pixelSize: ui.fontCaption
                    font.weight: Font.DemiBold
                    color: theme.foreground
                    text: {
                        if (backend.hasRunningJobs)
                            return qsTr("Running (%1 / %2): %3")
                                   .arg(ui.formatNumber(Math.min(root.doneJobCount + 1, root.totalJobCount)))
                                   .arg(ui.formatNumber(root.totalJobCount))
                                   .arg(backend.queue.activeJobLabel || qsTr("Executing queue…"))
                        if (backend.hasQueuedJobs) {
                            let s = qsTr("Execution Queue · %Ln queued", "", backend.queuedCount)
                            if (backend.elevatedQueuedCount > 0)
                                s += " · " + qsTr("%Ln need root", "", backend.elevatedQueuedCount)
                            return s
                        }
                        if (backend.succeededCount > 0 || backend.failedCount > 0)
                            return qsTr("Finished: %1 succeeded · %2 failed")
                                   .arg(ui.formatNumber(backend.succeededCount))
                                   .arg(ui.formatNumber(backend.failedCount))
                        return qsTr("Execution Queue is empty")
                    }
                }

                OmakitButton {
                    visible: backend.hasRunningJobs
                    compact: true
                    enabled: !backend.queue.cancelPending
                    text: backend.queue.cancelPending ? qsTr("Cancelling…") : qsTr("Cancel")
                    onClicked: backend.cancelQueue()
                }

                OmakitButton {
                    id: runQueueBtn
                    visible: !backend.hasRunningJobs && backend.hasQueuedJobs && !root.preflightPending
                    compact: true
                    highlighted: true
                    text: qsTr("Run Queue")
                    onClicked: root.requestExecuteQueue()
                }

                OmakitButton {
                    visible: !backend.hasRunningJobs && backend.failedCount > 0
                    compact: true
                    text: qsTr("Retry Failed")
                    onClicked: backend.retryFailed()
                }

                OmakitButton {
                    compact: true
                    text: root.expanded ? qsTr("Collapse ▾") : qsTr("Expand ▴")
                    onClicked: root.expanded = !root.expanded
                }
            }
        }

        // --- Determinate Step Progress Strip (2px) ---
        ProgressBar {
            visible: root.showProgressBar
            Layout.fillWidth: true
            Layout.preferredHeight: 2
            from: 0
            to: Math.max(1, root.totalJobCount)
            value: root.doneJobCount
        }

        // --- Inline Pre-Flight Confirmation Guard ---
        Rectangle {
            id: pfBanner
            visible: root.expanded && root.preflightPending
            Layout.fillWidth: true
            readonly property bool pfBlocked: Boolean(root.preflightData && root.preflightData.blockedByStockBase)
            readonly property var pfSafety: (root.preflightData && root.preflightData.safetySummary) ? root.preflightData.safetySummary : ({})
            readonly property var pfStockHits: (root.preflightData && root.preflightData.stockBaseHits) ? root.preflightData.stockBaseHits : []
            readonly property var pfCascades: (root.preflightData && root.preflightData.cascadeRemovals) ? root.preflightData.cascadeRemovals : []
            readonly property color pfColor: (pfBlocked || backend.hasDestructiveQueued) ? ui.redColor : ui.yellowColor
            implicitHeight: pfRow.implicitHeight + 18
            color: ui.alpha(pfColor, ui.pillAlpha)

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 1
                color: ui.alpha(pfBanner.pfColor, 0.4)
            }

            RowLayout {
                id: pfRow
                anchors.fill: parent
                anchors.margins: 10
                spacing: 12

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 4

                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        font.pixelSize: ui.fontCaption
                        font.bold: true
                        color: pfBanner.pfColor
                        text: pfBanner.pfBlocked
                              ? qsTr("Blocked: removing this would remove protected stock Omarchy packages.")
                              : qsTr("Confirm Execution: %1 steps (%2 elevated, backups saved to %3)")
                                .arg(ui.formatNumber(root.preflightData.jobCount || backend.queuedCount))
                                .arg(ui.formatNumber(root.preflightData.elevatedCount || backend.elevatedQueuedCount))
                                .arg(String(root.preflightData.backupDir || backend.defaultBackupDir))
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: Boolean(pfBanner.pfSafety.impactText && String(pfBanner.pfSafety.impactText).length > 0)
                        wrapMode: Text.Wrap
                        font.pixelSize: ui.fontCaption
                        color: theme.foreground
                        text: qsTr("Impact: %1").arg(String(pfBanner.pfSafety.impactText || ""))
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: Boolean(pfBanner.pfSafety.reversibilityText && String(pfBanner.pfSafety.reversibilityText).length > 0)
                        wrapMode: Text.Wrap
                        font.pixelSize: ui.fontCaption
                        color: Boolean(pfBanner.pfSafety.willCreateBackup) ? ui.greenColor : ui.secondaryText
                        text: qsTr("Undo: %1").arg(String(pfBanner.pfSafety.reversibilityText || ""))
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: pfBanner.pfStockHits.length > 0
                        wrapMode: Text.Wrap
                        font.family: ui.monoFont
                        font.pixelSize: ui.fontCaption
                        color: ui.redColor
                        LayoutMirroring.enabled: false
                        text: qsTr("Protected stock packages: %1").arg(pfBanner.pfStockHits.join(", "))
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: pfBanner.pfCascades.length > 0
                        wrapMode: Text.Wrap
                        font.family: ui.monoFont
                        font.pixelSize: ui.fontCaption
                        color: theme.foreground
                        LayoutMirroring.enabled: false
                        text: qsTr("Dependent packages also removed: %1").arg(pfBanner.pfCascades.join(", "))
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: Boolean(root.preflightData.warnings && root.preflightData.warnings.length > 0)
                        wrapMode: Text.Wrap
                        font.pixelSize: ui.fontCaption
                        color: theme.foreground
                        text: (root.preflightData.warnings || []).join(" · ")
                    }
                }

                OmakitButton {
                    compact: true
                    text: qsTr("Cancel")
                    onClicked: root.cancelPreflight()
                }

                OmakitButton {
                    id: pfConfirmBtn
                    objectName: "queuePreflightConfirmBtn"
                    compact: true
                    highlighted: true
                    enabled: !pfBanner.pfBlocked
                    danger: pfBanner.pfBlocked || backend.hasDestructiveQueued
                    text: qsTr("Confirm & Run")
                    onClicked: root.confirmPreflightRun()
                }
            }
        }

        // --- Post-Run Summary Strip ---
        Rectangle {
            id: prBanner
            visible: root.expanded && root.showPostRun
            Layout.fillWidth: true
            readonly property color prColor: backend.failedCount > 0 ? ui.redColor : ui.greenColor
            implicitHeight: prRow.implicitHeight + 14
            color: ui.alpha(prColor, ui.pillAlpha)

            RowLayout {
                id: prRow
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                anchors.topMargin: 7
                anchors.bottomMargin: 7
                spacing: 8

                Label {
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    font.pixelSize: ui.fontCaption
                    font.weight: Font.DemiBold
                    color: prBanner.prColor
                    text: qsTr("Run finished: %1 succeeded · %2 failed")
                          .arg(ui.formatNumber(backend.succeededCount))
                          .arg(ui.formatNumber(backend.failedCount))
                }

                OmakitButton {
                    visible: backend.failedCount > 0
                    compact: true
                    text: qsTr("Retry Failed")
                    onClicked: backend.retryFailed()
                }

                OmakitButton {
                    compact: true
                    text: qsTr("Re-scan")
                    onClicked: backend.refreshLiveScan()
                }

                OmakitButton {
                    compact: true
                    text: qsTr("Dismiss")
                    onClicked: {
                        backend.dismissCompletedJobs()
                        if (backend.queue.count === 0)
                            root.expanded = false
                    }
                }
            }
        }

        // --- Expanded Queue Steps + Live Streaming Log ---
        Rectangle {
            visible: root.expanded
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: ui.borderColor
        }

        RowLayout {
            visible: root.expanded
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // Left: Ordered Job Steps
            Item {
                Layout.fillWidth: true
                Layout.preferredWidth: 420
                Layout.fillHeight: true

                ListView {
                    id: jobsList
                    anchors.fill: parent
                    anchors.margins: 6
                    clip: true
                    spacing: 2
                    model: backend.queue
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                    delegate: Rectangle {
                        id: jobRow
                        required property int index
                        required property string label
                        required property string action
                        required property string status
                        required property bool requiresElevation
                        required property bool isDestructive
                        required property string terminalCommand
                        required property string errorText
                        required property string log
                        required property var durationMs

                        readonly property bool isLogFiltered: root.selectedJobIndex === index
                        readonly property color stColor: status === "succeeded"
                                                         ? ui.greenColor
                                                         : (status === "failed"
                                                            ? ui.redColor
                                                            : (status === "running" ? theme.accent : ui.secondaryText))

                        onLogChanged: {
                            if (isLogFiltered)
                                root.selectedJobLog = log
                        }

                        width: ListView.view.width
                        height: 44
                        radius: ui.pillRadius
                        color: isLogFiltered
                               ? ui.selectionColor
                               : (status === "running"
                                  ? ui.alpha(theme.accent, ui.pillAlpha)
                                  : (jobHover.hovered ? ui.subtleFill : "transparent"))
                        border.width: isLogFiltered ? 1 : 0
                        border.color: isLogFiltered ? ui.alpha(theme.accent, 0.45) : "transparent"

                        HoverHandler { id: jobHover }

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                if (root.selectedJobIndex === jobRow.index) {
                                    root.selectedJobIndex = -1
                                    root.selectedJobLabel = ""
                                    root.selectedJobLog = ""
                                } else {
                                    root.selectedJobIndex = jobRow.index
                                    root.selectedJobLabel = jobRow.label
                                    root.selectedJobLog = jobRow.log
                                    root.followLog = true
                                }
                            }
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 8
                            anchors.rightMargin: 8
                            spacing: 8

                            Label {
                                Layout.preferredWidth: 16
                                horizontalAlignment: Text.AlignHCenter
                                font.pixelSize: ui.fontBody
                                font.bold: true
                                color: jobRow.stColor
                                text: status === "succeeded"
                                      ? "✓"
                                      : (status === "failed"
                                         ? "✕"
                                         : (status === "running"
                                            ? "⟳"
                                            : (status === "cancelled" || status === "skipped" ? "⊘" : "•")))
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 1

                                Label {
                                    Layout.fillWidth: true
                                    elide: Text.ElideRight
                                    text: label
                                    font.pixelSize: ui.fontCaption
                                    font.weight: (status === "running" || jobRow.isLogFiltered) ? Font.DemiBold : Font.Normal
                                    color: theme.foreground
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 6

                                    Label {
                                        Layout.fillWidth: true
                                        elide: Text.ElideRight
                                        font.pixelSize: Math.max(9, ui.fontCaption - 1)
                                        color: errorText.length > 0 ? ui.redColor : ui.secondaryText
                                        text: errorText.length > 0 ? errorText : ui.actionLabel(action)
                                    }

                                    Label {
                                        visible: Number(jobRow.durationMs || 0) > 0
                                        font.family: ui.monoFont
                                        font.pixelSize: ui.fontMicro
                                        color: ui.tertiaryText
                                        text: ui.formatDurationMs(jobRow.durationMs)
                                    }
                                }
                            }

                            // pkexec shield badge
                            Rectangle {
                                visible: requiresElevation
                                implicitWidth: pkLbl.implicitWidth + 10
                                implicitHeight: 18
                                radius: ui.pillRadius
                                color: ui.alpha(ui.yellowColor, ui.pillAlpha)
                                border.width: 1
                                border.color: ui.alpha(ui.yellowColor, 0.4)

                                Label {
                                    id: pkLbl
                                    anchors.centerIn: parent
                                    text: "pkexec"
                                    font.pixelSize: Math.max(9, ui.fontCaption - 1)
                                    color: ui.yellowColor
                                }
                            }

                            // Backup / destructive badge
                            Rectangle {
                                visible: isDestructive
                                implicitWidth: bkTagLbl.implicitWidth + 10
                                implicitHeight: 18
                                radius: ui.pillRadius
                                color: ui.alpha(ui.redColor, ui.pillAlpha)
                                border.width: 1
                                border.color: ui.alpha(ui.redColor, 0.35)

                                Label {
                                    id: bkTagLbl
                                    anchors.centerIn: parent
                                    text: qsTr("Revert")
                                    font.pixelSize: Math.max(9, ui.fontCaption - 1)
                                    color: ui.redColor
                                }
                            }

                            // Open in Terminal (for interactive AUR / guided builds)
                            OmakitButton {
                                visible: terminalCommand.length > 0
                                compact: true
                                implicitHeight: 24
                                text: qsTr("Terminal")
                                onClicked: backend.openJobInTerminal(index)
                            }

                            // Remove queued job
                            ToolButton {
                                visible: status === "queued"
                                implicitWidth: 24
                                implicitHeight: 24
                                padding: 0
                                text: "×"
                                font.pixelSize: ui.fontBody
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: backend.queue.removeAt(index)
                            }
                        }
                    }
                }

                Label {
                    anchors.centerIn: parent
                    visible: jobsList.count === 0
                    text: qsTr("Select items with Space to build an execution queue.")
                    font.pixelSize: ui.fontCaption
                    color: ui.secondaryText
                }
            }

            Rectangle {
                Layout.preferredWidth: 1
                Layout.fillHeight: true
                color: ui.borderColor
            }

            // Right: Live Streaming Monospace Log (always LTR, smart atYEnd auto-scroll)
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredWidth: 500
                Layout.fillHeight: true
                color: ui.recessedColor

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.leftMargin: 10
                        Layout.rightMargin: 10
                        Layout.topMargin: 6
                        Layout.bottomMargin: 6
                        spacing: 6

                        Label {
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            text: root.selectedJobIndex >= 0
                                  ? qsTr("Step Output: %1").arg(root.selectedJobLabel)
                                  : qsTr("Live Output")
                            font.pixelSize: ui.fontMicro
                            font.weight: Font.DemiBold
                            font.capitalization: Font.AllUppercase
                            font.letterSpacing: 0.8
                            color: ui.secondaryText
                        }

                        OmakitButton {
                            visible: root.selectedJobIndex >= 0
                            compact: true
                            implicitHeight: 24
                            text: qsTr("All Logs")
                            onClicked: {
                                root.selectedJobIndex = -1
                                root.selectedJobLabel = ""
                                root.selectedJobLog = ""
                            }
                        }

                        OmakitButton {
                            visible: !root.followLog && logFlick.contentHeight > logFlick.height
                            compact: true
                            implicitHeight: 24
                            text: qsTr("Latest ↓")
                            onClicked: {
                                root.followLog = true
                                logFlick.contentY = Math.max(0, logFlick.contentHeight - logFlick.height)
                            }
                        }

                        OmakitButton {
                            visible: backend.queue.combinedLog.length > 0 || root.selectedJobLog.length > 0
                            compact: true
                            implicitHeight: 24
                            text: root.logCopied ? qsTr("Copied") : qsTr("Copy Log")
                            onClicked: {
                                const txt = root.selectedJobIndex >= 0 ? root.selectedJobLog : backend.queue.combinedLog
                                backend.copyToClipboard(txt)
                                root.logCopied = true
                                logCopyTimer.restart()
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: ui.borderColor
                    }

                    Flickable {
                        id: logFlick
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        contentWidth: width
                        contentHeight: logEdit.implicitHeight + 16
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                        onContentYChanged: {
                            if (dragging || flicking) {
                                root.followLog = (contentHeight <= height)
                                                 || (contentY + height >= contentHeight - 24)
                            }
                        }
                        onMovementEnded: {
                            root.followLog = (contentHeight <= height)
                                             || (contentY + height >= contentHeight - 24)
                        }

                        TextEdit {
                            id: logEdit
                            x: 10
                            y: 8
                            width: logFlick.width - 20
                            readOnly: true
                            selectByMouse: true
                            wrapMode: TextEdit.WrapAnywhere
                            font.family: ui.monoFont
                            font.pixelSize: ui.fontMono
                            color: theme.foreground
                            selectionColor: ui.selectionColor
                            selectedTextColor: theme.foreground
                            LayoutMirroring.enabled: false
                            LayoutMirroring.childrenInherit: true
                            horizontalAlignment: TextEdit.AlignLeft
                            text: root.displayedLogText
                            onTextChanged: {
                                if (root.followLog && logFlick.contentHeight > logFlick.height)
                                    logFlick.contentY = logFlick.contentHeight - logFlick.height
                            }
                        }
                    }
                }
            }
        }
    }
}
