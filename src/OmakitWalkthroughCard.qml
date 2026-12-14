import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Item {
    id: root

    required property var ui
    required property bool rightToLeft

    signal requestOpenQueue()
    signal requestExitWalkthrough()

    property bool detailsExpanded: false

    readonly property var cur: backend.walkthroughCurrent || ({})
    readonly property bool hasCurrent: !backend.walkthroughCompleted && backend.walkthroughTotal > 0 && Boolean(cur && cur.id)
    readonly property bool isStack: Boolean(cur && cur.isStack)
    readonly property string primaryAction: cur.primaryAction ? String(cur.primaryAction) : (backend.importedMode ? "install" : "uninstall")
    readonly property bool isManual: primaryAction === "manual"
    readonly property var commands: {
        if (!cur)
            return []
        if (primaryAction === "uninstall" || primaryAction === "disable")
            return cur.uninstallCommands || []
        return cur.installCommands || []
    }

    function toggleInspect() {
        detailsExpanded = !detailsExpanded
    }

    Connections {
        target: backend
        function onWalkthroughChanged() {
            root.detailsExpanded = false
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Top Progress Strip
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: progressCol.implicitHeight + 16
            color: ui.surfaceColor

            ColumnLayout {
                id: progressCol
                anchors.fill: parent
                anchors.leftMargin: 28
                anchors.rightMargin: 28
                anchors.topMargin: 10
                anchors.bottomMargin: 10
                spacing: 6

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12

                    Label {
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        font.pixelSize: ui.fontCaption
                        font.weight: Font.DemiBold
                        color: theme.foreground
                        text: backend.walkthroughCompleted || backend.walkthroughTotal === 0
                              ? qsTr("Walkthrough Summary")
                              : qsTr("Step %1 of %2 · %3")
                                .arg(ui.formatNumber(backend.walkthroughIndex + 1))
                                .arg(ui.formatNumber(backend.walkthroughTotal))
                                .arg(root.isStack
                                     ? qsTr("Composite Stack")
                                     : ui.categoryLabel(String(root.cur.category || "")))
                    }

                    Label {
                        font.pixelSize: ui.fontCaption
                        color: ui.secondaryText
                        text: qsTr("%1 queued · %2 skipped")
                              .arg(ui.formatNumber(backend.walkthroughQueuedCount))
                              .arg(ui.formatNumber(backend.walkthroughSkippedCount))
                    }

                    // Compact Walkthrough Order Switcher (Dependency | Active Sort)
                    Rectangle {
                        objectName: "walkthroughOrderSwitch"
                        implicitWidth: wtOrderRow.implicitWidth + 4
                        implicitHeight: 24
                        radius: ui.pillRadius
                        color: ui.recessedColor
                        border.width: 1
                        border.color: ui.borderColor

                        RowLayout {
                            id: wtOrderRow
                            anchors.centerIn: parent
                            spacing: 2

                            Rectangle {
                                implicitWidth: wtDepLbl.implicitWidth + 12
                                implicitHeight: 20
                                radius: ui.pillRadius
                                color: backend.walkthroughOrderMode !== "active_sort" ? theme.accent : "transparent"

                                HoverHandler { id: wtDepHover }

                                Label {
                                    id: wtDepLbl
                                    anchors.centerIn: parent
                                    text: qsTr("Guided")
                                    font.pixelSize: ui.fontMicro
                                    font.weight: backend.walkthroughOrderMode !== "active_sort" ? Font.DemiBold : Font.Normal
                                    color: backend.walkthroughOrderMode !== "active_sort" ? theme.accentForeground : ui.secondaryText
                                }

                                ToolTip.visible: wtDepHover.hovered
                                ToolTip.delay: 450
                                ToolTip.text: qsTr("Stacks first, then category dependency order")

                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: backend.walkthroughOrderMode = "dependency"
                                }
                            }

                            Rectangle {
                                implicitWidth: wtSortLbl.implicitWidth + 12
                                implicitHeight: 20
                                radius: ui.pillRadius
                                color: backend.walkthroughOrderMode === "active_sort" ? theme.accent : "transparent"

                                HoverHandler { id: wtSortHover }

                                Label {
                                    id: wtSortLbl
                                    anchors.centerIn: parent
                                    text: qsTr("Active Sort")
                                    font.pixelSize: ui.fontMicro
                                    font.weight: backend.walkthroughOrderMode === "active_sort" ? Font.DemiBold : Font.Normal
                                    color: backend.walkthroughOrderMode === "active_sort" ? theme.accentForeground : ui.secondaryText
                                }

                                ToolTip.visible: wtSortHover.hovered
                                ToolTip.delay: 450
                                ToolTip.text: qsTr("Follow current list sort order (%1)").arg(ui.sortModeLabel(backend.sortMode))

                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: backend.walkthroughOrderMode = "active_sort"
                                }
                            }
                        }
                    }
                }

                ProgressBar {
                    Layout.fillWidth: true
                    from: 0
                    to: Math.max(1, backend.walkthroughTotal)
                    value: backend.walkthroughCompleted
                           ? Math.max(1, backend.walkthroughTotal)
                           : backend.walkthroughIndex
                }

                // Calm Parity Progress Meter (Imported Mode)
                RowLayout {
                    id: wtParityStrip
                    objectName: "walkthroughParityStrip"
                    visible: backend.importedMode && Number((backend.paritySummary || ({})).totalPortable || 0) > 0
                    Layout.fillWidth: true
                    spacing: 10
                    readonly property var ps: backend.paritySummary || ({})

                    Label {
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        font.pixelSize: ui.fontMicro
                        color: ui.secondaryText
                        text: qsTr("%1 / %2 portable matched (%3%) · %4 remaining")
                              .arg(ui.formatNumber(Number(wtParityStrip.ps.matchedPortable || 0)))
                              .arg(ui.formatNumber(Number(wtParityStrip.ps.totalPortable || 0)))
                              .arg(ui.formatNumber(Number(wtParityStrip.ps.percentComplete || 0)))
                              .arg(ui.formatNumber(Number(wtParityStrip.ps.remainingPortable || 0)))
                    }

                    ProgressBar {
                        Layout.preferredWidth: 110
                        from: 0
                        to: 100
                        value: Number(wtParityStrip.ps.percentComplete || 0)
                    }

                    OmakitButton {
                        visible: Number(wtParityStrip.ps.manualRemaining || 0) > 0
                        compact: true
                        implicitHeight: 22
                        text: qsTr("Manual Checklist (%1)").arg(ui.formatNumber(Number(wtParityStrip.ps.manualRemaining || 0)))
                        onClicked: backend.exportManualChecklistDialog()
                    }
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: ui.borderColor
            }
        }

        // Scrollable Centered Card Area
        ScrollView {
            id: wtScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

            Item {
                width: wtScroll.availableWidth
                implicitHeight: cardHost.implicitHeight + 56

                ColumnLayout {
                    id: cardHost
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.top: parent.top
                    anchors.topMargin: 28
                    width: Math.min(parent.width - 56, 680)
                    spacing: 16

                    // --- Completion Summary Card ---
                    Rectangle {
                        visible: !root.hasCurrent
                        Layout.fillWidth: true
                        implicitHeight: summaryCol.implicitHeight + 48
                        radius: theme.radius
                        color: ui.cardColor
                        border.width: 1
                        border.color: ui.borderColor

                        ColumnLayout {
                            id: summaryCol
                            anchors.fill: parent
                            anchors.margins: 24
                            spacing: 16

                            Label {
                                Layout.fillWidth: true
                                text: backend.walkthroughTotal === 0
                                      ? qsTr("Everything Already Matches")
                                      : qsTr("Walkthrough Complete")
                                font.pixelSize: ui.fontHero
                                font.weight: Font.DemiBold
                                color: ui.greenColor
                                wrapMode: Text.Wrap
                            }

                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                font.pixelSize: ui.fontBody
                                color: ui.secondaryText
                                text: backend.walkthroughTotal === 0
                                      ? qsTr("No pending items remain under your current filters. Uncheck 'Skip already matching items' in the left panel to review everything.")
                                      : qsTr("Review your queued actions before running them, or export a checklist for manual items.")
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 10

                                Repeater {
                                    model: [
                                        { label: qsTr("Queued"), value: backend.walkthroughQueuedCount, color: theme.accent },
                                        { label: qsTr("Skipped"), value: backend.walkthroughSkippedCount, color: ui.secondaryText },
                                        { label: qsTr("Manual"), value: backend.walkthroughManualCount, color: ui.yellowColor }
                                    ]
                                    delegate: Rectangle {
                                        required property var modelData
                                        Layout.fillWidth: true
                                        implicitHeight: 62
                                        radius: ui.pillRadius
                                        color: ui.recessedColor
                                        border.width: 1
                                        border.color: ui.borderColor

                                        ColumnLayout {
                                            anchors.centerIn: parent
                                            spacing: 2

                                            Label {
                                                Layout.alignment: Qt.AlignHCenter
                                                text: ui.formatNumber(modelData.value)
                                                font.pixelSize: ui.fontHeading + 2
                                                font.weight: Font.DemiBold
                                                color: modelData.color
                                            }
                                            Label {
                                                Layout.alignment: Qt.AlignHCenter
                                                text: modelData.label
                                                font.pixelSize: ui.fontCaption
                                                color: ui.secondaryText
                                            }
                                        }
                                    }
                                }
                            }

                            Flow {
                                Layout.fillWidth: true
                                spacing: 10

                                OmakitButton {
                                    id: reviewQueueBtn
                                    visible: backend.queuedCount > 0
                                    text: qsTr("Review & Run Queue (%1)").arg(ui.formatNumber(backend.queuedCount))
                                    highlighted: true
                                    onClicked: root.requestOpenQueue()
                                }

                                OmakitButton {
                                    text: qsTr("Export Manual Checklist")
                                    onClicked: backend.exportManualChecklistDialog()
                                }

                                OmakitButton {
                                    text: qsTr("Return to Manage")
                                    onClicked: root.requestExitWalkthrough()
                                }
                            }
                        }
                    }

                    // --- Active Decision Card ---
                    Rectangle {
                        visible: root.hasCurrent
                        Layout.fillWidth: true
                        implicitHeight: activeCardCol.implicitHeight + 44
                        radius: theme.radius
                        color: ui.cardColor
                        border.width: 1
                        border.color: ui.borderColor

                        ColumnLayout {
                            id: activeCardCol
                            anchors.fill: parent
                            anchors.margins: 22
                            spacing: 14

                            // Eyebrow Badges
                            Flow {
                                Layout.fillWidth: true
                                spacing: 6

                                Rectangle {
                                    implicitWidth: wtCatLbl.implicitWidth + 14
                                    implicitHeight: 24
                                    radius: ui.pillRadius
                                    color: ui.subtleFill
                                    border.width: 1
                                    border.color: ui.borderColor

                                    Label {
                                        id: wtCatLbl
                                        anchors.centerIn: parent
                                        text: root.isStack
                                              ? qsTr("Composite Stack")
                                              : ui.categoryLabel(String(root.cur.category || ""))
                                        font.pixelSize: ui.fontCaption
                                        color: theme.foreground
                                    }
                                }

                                Rectangle {
                                    readonly property string p: String(root.cur.portability || "portable")
                                    readonly property color pc: ui.portabilityColor(p)
                                    implicitWidth: wtPortLbl.implicitWidth + 14
                                    implicitHeight: 24
                                    radius: ui.pillRadius
                                    color: ui.alpha(pc, ui.pillAlpha)
                                    border.width: 1
                                    border.color: ui.alpha(pc, 0.4)

                                    Label {
                                        id: wtPortLbl
                                        anchors.centerIn: parent
                                        text: ui.portabilityLabel(parent.p)
                                        font.pixelSize: ui.fontCaption
                                        color: parent.pc
                                    }
                                }

                                Rectangle {
                                    readonly property color sc: ui.statusColor(String(root.cur.liveStatus || "unknown"), true, root.isStack)
                                    implicitWidth: wtStLbl.implicitWidth + 14
                                    implicitHeight: 24
                                    radius: ui.pillRadius
                                    color: ui.alpha(sc, ui.pillAlpha)
                                    border.width: 1
                                    border.color: ui.alpha(sc, 0.4)

                                    Label {
                                        id: wtStLbl
                                        anchors.centerIn: parent
                                        text: ui.statusLabel(String(root.cur.liveStatus || "unknown"), true, root.isStack)
                                        font.pixelSize: ui.fontCaption
                                        font.weight: Font.DemiBold
                                        color: parent.sc
                                    }
                                }

                                // Payload ready pill when item ships embedded/bundle payload files
                                Rectangle {
                                    visible: !root.isStack && Boolean(root.cur.hasPayload)
                                    implicitWidth: wtPayLbl.implicitWidth + 14
                                    implicitHeight: 24
                                    radius: ui.pillRadius
                                    color: ui.alpha(ui.cyanColor, ui.pillAlpha)
                                    border.width: 1
                                    border.color: ui.alpha(ui.cyanColor, 0.4)

                                    Label {
                                        id: wtPayLbl
                                        anchors.centerIn: parent
                                        text: Number(root.cur.payloadFileCount || 0) > 0
                                              ? qsTr("Payload ready (%Ln files)", "", Number(root.cur.payloadFileCount || 0))
                                              : qsTr("Payload ready")
                                        font.pixelSize: ui.fontCaption
                                        color: ui.cyanColor
                                    }
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                text: String(root.cur.name || "")
                                font.pixelSize: ui.fontHero
                                font.weight: Font.DemiBold
                                color: theme.foreground
                                wrapMode: Text.Wrap
                            }

                            Label {
                                Layout.fillWidth: true
                                visible: text.length > 0
                                text: String(root.cur.description || "")
                                font.pixelSize: ui.fontBody
                                color: ui.secondaryText
                                wrapMode: Text.Wrap
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                visible: Boolean(root.cur.plainSummary && String(root.cur.plainSummary).length > 0)
                                implicitHeight: wtPlainLbl.implicitHeight + 10
                                radius: ui.pillRadius
                                color: ui.alpha(theme.accent, theme.light ? 0.09 : 0.11)
                                border.width: 1
                                border.color: ui.alpha(theme.accent, 0.28)

                                Label {
                                    id: wtPlainLbl
                                    anchors.fill: parent
                                    anchors.leftMargin: 10
                                    anchors.rightMargin: 10
                                    verticalAlignment: Text.AlignVCenter
                                    wrapMode: Text.Wrap
                                    font.pixelSize: ui.fontCaption
                                    font.weight: Font.Medium
                                    color: theme.foreground
                                    text: String(root.cur.plainSummary || "")
                                }
                            }

                            // Inline Stack Components (always visible on stack cards, no need to expand Inspect)
                            Rectangle {
                                id: wtStackComponentsBox
                                objectName: "walkthroughStackComponents"
                                Layout.fillWidth: true
                                readonly property var comps: (root.cur && root.cur.stackComponents && root.cur.stackComponents.length > 0)
                                                             ? root.cur.stackComponents
                                                             : ((root.cur && root.cur.members) ? root.cur.members : [])
                                visible: root.isStack && comps.length > 0
                                implicitHeight: wtCompCol.implicitHeight + 16
                                radius: ui.pillRadius
                                color: ui.recessedColor
                                border.width: 1
                                border.color: ui.borderColor

                                ColumnLayout {
                                    id: wtCompCol
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.margins: 10
                                    spacing: 6

                                    Label {
                                        text: qsTr("Stack Components (%1)")
                                              .arg(ui.formatNumber(wtStackComponentsBox.comps.length))
                                        font.pixelSize: ui.fontMicro
                                        font.weight: Font.DemiBold
                                        font.capitalization: Font.AllUppercase
                                        font.letterSpacing: 0.8
                                        color: ui.secondaryText
                                    }

                                    Repeater {
                                        model: wtStackComponentsBox.comps
                                        delegate: RowLayout {
                                            id: compRow
                                            required property var modelData
                                            readonly property color sc: ui.statusColor(String(modelData.liveStatus || "unknown"), true, false)
                                            Layout.fillWidth: true
                                            spacing: 8

                                            Rectangle {
                                                Layout.preferredWidth: 7
                                                Layout.preferredHeight: 7
                                                radius: 4
                                                color: compRow.sc
                                            }

                                            ColumnLayout {
                                                Layout.fillWidth: true
                                                spacing: 1

                                                RowLayout {
                                                    Layout.fillWidth: true
                                                    spacing: 6

                                                    Label {
                                                        Layout.fillWidth: true
                                                        elide: Text.ElideRight
                                                        font.pixelSize: ui.fontCaption
                                                        font.weight: Font.Medium
                                                        color: theme.foreground
                                                        text: String(compRow.modelData.name || compRow.modelData.id || "")
                                                    }

                                                    Label {
                                                        font.pixelSize: ui.fontMicro
                                                        color: ui.tertiaryText
                                                        text: ui.categoryLabel(String(compRow.modelData.category || ""))
                                                    }

                                                    Label {
                                                        font.pixelSize: ui.fontMicro
                                                        font.weight: Font.Medium
                                                        color: compRow.sc
                                                        text: ui.statusLabel(String(compRow.modelData.liveStatus || "unknown"), true, false)
                                                    }
                                                }

                                                Label {
                                                    Layout.fillWidth: true
                                                    visible: Boolean(compRow.modelData.plainSummary && String(compRow.modelData.plainSummary).length > 0)
                                                    elide: Text.ElideRight
                                                    font.pixelSize: ui.fontMicro
                                                    color: ui.secondaryText
                                                    text: String(compRow.modelData.plainSummary || "")
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            // Warnings callout
                            Rectangle {
                                Layout.fillWidth: true
                                visible: Boolean(root.cur.warnings && root.cur.warnings.length > 0)
                                implicitHeight: wtWarnCol.implicitHeight + 16
                                radius: ui.pillRadius
                                color: ui.alpha(ui.yellowColor, ui.pillAlpha)
                                border.width: 1
                                border.color: ui.alpha(ui.yellowColor, 0.35)

                                ColumnLayout {
                                    id: wtWarnCol
                                    anchors.fill: parent
                                    anchors.margins: 8
                                    spacing: 3

                                    Repeater {
                                        model: (root.cur && root.cur.warnings) ? root.cur.warnings : []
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

                            // Command Preview (always LTR monospace)
                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: wtCmdCol.implicitHeight + 20
                                radius: ui.pillRadius
                                color: ui.recessedColor
                                border.width: 1
                                border.color: ui.borderColor

                                ColumnLayout {
                                    id: wtCmdCol
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 4
                                    LayoutMirroring.enabled: false
                                    LayoutMirroring.childrenInherit: true

                                    Label {
                                        visible: root.commands.length === 0
                                        Layout.fillWidth: true
                                        wrapMode: Text.Wrap
                                        font.pixelSize: ui.fontCaption
                                        font.italic: true
                                        color: ui.secondaryText
                                        text: qsTr("Manual step — included in exported checklist if you queue or note it.")
                                    }

                                    Repeater {
                                        model: root.commands
                                        delegate: Label {
                                            required property var modelData
                                            readonly property string line: String(modelData).trim()
                                            Layout.fillWidth: true
                                            horizontalAlignment: Text.AlignLeft
                                            wrapMode: Text.WrapAnywhere
                                            font.family: ui.monoFont
                                            font.pixelSize: ui.fontMono
                                            color: line.startsWith("#") ? ui.secondaryText : theme.foreground
                                            text: line.startsWith("#") ? line : ("$ " + line)
                                        }
                                    }
                                }
                            }

                            // Collapsible Inspect Details (I)
                            ColumnLayout {
                                Layout.fillWidth: true
                                visible: root.detailsExpanded
                                spacing: 10

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 1
                                    color: ui.borderColor
                                }

                                // Stack members if stack
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    visible: root.isStack && Boolean(root.cur.members && root.cur.members.length > 0)
                                    spacing: 4

                                    Label {
                                        text: qsTr("Stack Components (%1)")
                                              .arg(ui.formatNumber(root.cur.members ? root.cur.members.length : 0))
                                        font.pixelSize: ui.fontCaption
                                        font.weight: Font.DemiBold
                                        color: ui.secondaryText
                                    }

                                    Repeater {
                                        model: (root.cur && root.cur.members) ? root.cur.members : []
                                        delegate: Label {
                                            required property var modelData
                                            Layout.fillWidth: true
                                            elide: Text.ElideRight
                                            font.pixelSize: ui.fontCaption
                                            color: theme.foreground
                                            text: "• %1 (%2)".arg(String(modelData.name || modelData.id))
                                                             .arg(ui.statusLabel(String(modelData.liveStatus || "unknown"), true, false))
                                        }
                                    }
                                }

                                // Selectable colorized diff snippet if config (prefers 3-way live diff when present)
                                Rectangle {
                                    id: wtDiffBox
                                    Layout.fillWidth: true
                                    readonly property string wtDiffRaw: (root.cur && root.cur.liveDiffText && String(root.cur.liveDiffText).length > 0)
                                                                        ? String(root.cur.liveDiffText)
                                                                        : ((root.cur && root.cur.diffText) ? String(root.cur.diffText) : "")
                                    visible: wtDiffRaw.length > 0
                                    implicitHeight: Math.min(220, wtDiffEdit.implicitHeight + 16)
                                    radius: ui.pillRadius
                                    color: ui.recessedColor
                                    border.width: 1
                                    border.color: ui.borderColor

                                    Flickable {
                                        anchors.fill: parent
                                        anchors.margins: 8
                                        clip: true
                                        contentWidth: width
                                        contentHeight: wtDiffEdit.implicitHeight
                                        boundsBehavior: Flickable.StopAtBounds
                                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                                        TextEdit {
                                            id: wtDiffEdit
                                            width: parent.width
                                            readOnly: true
                                            selectByMouse: true
                                            textFormat: TextEdit.RichText
                                            LayoutMirroring.enabled: false
                                            wrapMode: TextEdit.WrapAnywhere
                                            font.family: ui.monoFont
                                            font.pixelSize: ui.fontMono
                                            color: theme.foreground
                                            selectionColor: ui.selectionColor
                                            selectedTextColor: theme.foreground
                                            text: ui.diffToRichHtml(wtDiffBox.wtDiffRaw, 60)
                                        }
                                    }
                                }

                                // Clickable path chips
                                Flow {
                                    Layout.fillWidth: true
                                    visible: Boolean(root.cur.paths && root.cur.paths.length > 0)
                                    spacing: 6

                                    Repeater {
                                        model: (root.cur && root.cur.paths) ? root.cur.paths : []
                                        delegate: Rectangle {
                                            id: wtPathChip
                                            required property var modelData
                                            implicitWidth: wtPathLbl.implicitWidth + 14
                                            implicitHeight: 24
                                            radius: ui.pillRadius
                                            color: wtPathHover.hovered ? ui.subtleFill : ui.recessedColor
                                            border.width: 1
                                            border.color: ui.borderColor

                                            HoverHandler { id: wtPathHover }

                                            Label {
                                                id: wtPathLbl
                                                anchors.centerIn: parent
                                                LayoutMirroring.enabled: false
                                                font.family: ui.monoFont
                                                font.pixelSize: ui.fontCaption
                                                color: theme.foreground
                                                text: String(wtPathChip.modelData.path || "")
                                            }

                                            ToolTip.visible: wtPathHover.hovered
                                            ToolTip.delay: 400
                                            ToolTip.text: qsTr("Reveal Path")

                                            MouseArea {
                                                anchors.fill: parent
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: backend.revealPath(String(wtPathChip.modelData.path || ""))
                                            }
                                        }
                                    }
                                }

                                OmakitButton {
                                    visible: Boolean(root.cur.sourceUrl && String(root.cur.sourceUrl).length > 0)
                                    compact: true
                                    text: qsTr("↗ Upstream")
                                    onClicked: backend.openUrl(String(root.cur.sourceUrl))
                                }
                            }
                        }
                    }
                }
            }
        }

        // Sticky Bottom Decision Bar
        Rectangle {
            visible: root.hasCurrent
            Layout.fillWidth: true
            implicitHeight: decisionRow.implicitHeight + 20
            color: ui.surfaceColor

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 1
                color: ui.borderColor
            }

            RowLayout {
                id: decisionRow
                anchors.fill: parent
                anchors.leftMargin: 20
                anchors.rightMargin: 20
                anchors.topMargin: 10
                anchors.bottomMargin: 10
                spacing: 8

                OmakitButton {
                    compact: true
                    enabled: backend.walkthroughIndex > 0 || backend.walkthroughCompleted
                    text: qsTr("[B] Back")
                    onClicked: backend.walkthroughBack()
                }

                Item { Layout.fillWidth: true }

                OmakitButton {
                    compact: true
                    text: root.detailsExpanded ? qsTr("[I] Hide Details") : qsTr("[I] Inspect")
                    onClicked: root.toggleInspect()
                }

                OmakitButton {
                    compact: true
                    text: qsTr("[S] Skip")
                    onClicked: backend.walkthroughSkipAndNext()
                }

                OmakitButton {
                    id: wtQueueBtn
                    objectName: "walkthroughQueueBtn"
                    highlighted: true
                    text: {
                        if (root.isManual)
                            return qsTr("[Space] Note Manual & Next")
                        if (root.primaryAction === "uninstall" || root.primaryAction === "disable")
                            return qsTr("[Space] Queue Revert")
                        if (root.primaryAction === "restore_stock")
                            return qsTr("[Space] Queue Restore")
                        return qsTr("[Space] Queue Install")
                    }
                    onClicked: backend.walkthroughQueueAndNext()
                }

                Item { Layout.fillWidth: true }

                OmakitButton {
                    compact: true
                    enabled: backend.queuedCount > 0
                    text: qsTr("[R] Review Queue (%1)").arg(ui.formatNumber(backend.queuedCount))
                    onClicked: root.requestOpenQueue()
                }
            }
        }
    }
}
