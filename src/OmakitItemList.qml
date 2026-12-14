import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Item {
    id: root

    required property var ui
    required property int mode

    signal activateCurrent()

    readonly property int activeCount: mode === 1
                                       ? backend.walkthroughTotal
                                       : (backend.stacksScope ? backend.visibleStackCount : backend.visibleItemCount)
    readonly property bool hasNarrowingFilters: !backend.showPortable
                                                || !backend.showPersonal
                                                || !backend.showMachineSpecific
                                                || (!backend.stacksScope && !backend.showInactive)
                                                || (!backend.stacksScope && !backend.showIgnored && backend.ignoredCount > 0)
                                                || (!backend.stacksScope && backend.categoryFilter !== "")
                                                || backend.statusFilter !== ""

    function activeManageList() {
        return backend.stacksScope ? stackList : itemList
    }

    function moveSelection(delta) {
        if (mode === 1) {
            if (delta > 0)
                backend.walkthroughSkipAndNext()
            else
                backend.walkthroughBack()
            return
        }
        const list = activeManageList()
        if (list.count <= 0)
            return
        let next = list.currentIndex + delta
        if (next < 0)
            next = 0
        if (next >= list.count)
            next = list.count - 1
        list.currentIndex = next
        list.positionViewAtIndex(next, ListView.Contain)
        backend.selectRow(next)
    }

    function jumpToEdge(toBottom) {
        if (mode === 1) {
            if (backend.walkthroughTotal > 0)
                backend.walkthroughJumpTo(toBottom ? backend.walkthroughTotal - 1 : 0)
            return
        }
        const list = activeManageList()
        if (list.count <= 0)
            return
        const idx = toBottom ? list.count - 1 : 0
        list.currentIndex = idx
        list.positionViewAtIndex(idx, ListView.Contain)
        backend.selectRow(idx)
    }

    function toggleCurrentQueued() {
        if (mode === 1) {
            backend.walkthroughQueueAndNext()
            return
        }
        if (backend.selectedId !== "")
            backend.toggleQueued(backend.selectedId, backend.selectedIsStack)
    }

    function syncCurrentIndex() {
        if (mode !== 0)
            return
        const list = activeManageList()
        if (!list.model || list.count === 0) {
            list.currentIndex = -1
            return
        }
        const modelObj = backend.stacksScope ? backend.stacksModel : backend.itemsModel
        let row = -1
        if (backend.selectedId !== "" && backend.selectedIsStack === backend.stacksScope && modelObj && modelObj.rowForId)
            row = modelObj.rowForId(backend.selectedId)
        if (row < 0) {
            row = 0
            backend.selectRow(0)
        }
        if (list.currentIndex !== row)
            list.currentIndex = row
    }

    Connections {
        target: backend
        function onSelectionChanged() { root.syncCurrentIndex() }
        function onFilterStateChanged() { root.syncCurrentIndex() }
        function onSortStateChanged() { root.syncCurrentIndex() }
        function onStateChanged() { root.syncCurrentIndex() }
        function onWalkthroughChanged() {
            if (root.mode === 1 && backend.walkthroughIndex >= 0 && backend.walkthroughIndex < walkthroughList.count)
                walkthroughList.positionViewAtIndex(backend.walkthroughIndex, ListView.Contain)
        }
    }

    component SectionHeader: Item {
        id: secItem
        required property string section
        readonly property bool shown: section.length > 0
        readonly property int groupCount: {
            void backend.visibleItemCount
            void backend.visibleStackCount
            void backend.sortMode
            void backend.sortDescending
            void backend.groupingEnabled
            void backend.stacksScope
            return shown ? backend.sectionCount(section) : 0
        }

        width: ListView.view ? ListView.view.width : 0
        height: shown ? 26 : 0
        visible: shown
        z: 2

        Rectangle {
            anchors.fill: parent
            color: ui.surfaceColor

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 6
                anchors.rightMargin: 6
                spacing: 6

                Label {
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    text: ui.sectionGroupLabel(secItem.section)
                    font.pixelSize: ui.fontMicro
                    font.weight: Font.DemiBold
                    font.capitalization: Font.AllUppercase
                    font.letterSpacing: 0.8
                    color: ui.tertiaryText
                }

                Label {
                    visible: secItem.groupCount > 0
                    text: ui.formatNumber(secItem.groupCount)
                    font.pixelSize: ui.fontMicro
                    color: ui.tertiaryText
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: ui.alpha(theme.foreground, 0.08)
            }
        }
    }

    component RowTile: Rectangle {
        id: tile
        required property int rowIndex
        required property string rowId
        required property string rowName
        required property string rowSubtitle
        required property string rowPortability
        required property string rowLiveStatus
        required property bool rowChecked
        required property bool rowIsStack
        required property bool rowHasHighRiskWarning
        required property bool rowActive
        property string rowMachineCreatedAt: ""
        property string rowMachineModifiedAt: ""
        property string rowManifestUpdatedAt: ""
        property string rowMachineTimestampSource: ""
        property string rowDriftDirection: ""
        property string rowUserNote: ""
        property bool rowIgnored: false

        Accessible.role: Accessible.ListItem
        Accessible.name: tile.rowName

        readonly property bool selected: backend.selectedId === rowId && backend.selectedIsStack === rowIsStack
        readonly property color pillColor: ui.statusColor(rowLiveStatus, rowActive, rowIsStack)

        readonly property var timeCue: {
            void ui.lang
            const mode = backend.sortMode
            const mMod = tile.rowMachineModifiedAt
            const mAdd = tile.rowMachineCreatedAt
            const mfUpd = tile.rowManifestUpdatedAt
            const drift = tile.rowDriftDirection

            if (mode === "manifest_updated") {
                if (mfUpd)
                    return { text: ui.formatRelativeTime(mfUpd), dot: theme.accent }
                return { text: "", dot: "transparent" }
            }
            if (backend.importedMode && mMod && mfUpd && drift === "machine_newer") {
                return { text: qsTr("box · %1").arg(ui.formatRelativeTime(mMod)), dot: ui.yellowColor }
            }
            if (backend.importedMode && mMod && mfUpd && drift === "manifest_newer") {
                return { text: qsTr("manifest · %1").arg(ui.formatRelativeTime(mfUpd)), dot: theme.accent }
            }
            if (mode === "machine_added" && mAdd) {
                return { text: ui.formatRelativeTime(mAdd), dot: ui.greenColor }
            }
            if (mMod) {
                return { text: ui.formatRelativeTime(mMod), dot: ui.greenColor }
            }
            if (mfUpd) {
                return { text: ui.formatRelativeTime(mfUpd), dot: theme.accent }
            }
            return { text: "", dot: "transparent" }
        }

        readonly property string timestampTooltip: {
            void ui.lang
            const lines = []
            if (tile.rowMachineModifiedAt) {
                const src = tile.rowMachineTimestampSource
                            ? " (" + ui.timestampSourceLabel(tile.rowMachineTimestampSource) + ")"
                            : ""
                lines.push(qsTr("On This Machine: %1").arg(ui.formatTimestamp(tile.rowMachineModifiedAt)) + src)
            }
            if (tile.rowManifestUpdatedAt) {
                lines.push(qsTr("In Manifest: %1").arg(ui.formatTimestamp(tile.rowManifestUpdatedAt)))
            }
            return lines.join("\n")
        }

        signal selectRowClicked()
        signal activateRowClicked()

        height: 58
        radius: ui.pillRadius
        color: selected ? ui.selectionColor : (tileHover.hovered ? ui.subtleFill : "transparent")

        HoverHandler { id: tileHover }

        MouseArea {
            anchors.fill: parent
            onClicked: tile.selectRowClicked()
            onDoubleClicked: tile.activateRowClicked()
        }

        // 3px leading accent indicator for the active row (mirrors automatically in RTL).
        Rectangle {
            visible: tile.selected
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.topMargin: 6
            anchors.bottomMargin: 6
            width: 3
            radius: Math.min(2, ui.pillRadius)
            color: theme.accent
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            spacing: 8

            // Compact queue selection checkbox.
            Rectangle {
                Layout.preferredWidth: 18
                Layout.preferredHeight: 18
                radius: ui.pillRadius
                color: tile.rowChecked ? theme.accent : "transparent"
                border.width: 1
                border.color: tile.rowChecked ? theme.accent : ui.alpha(theme.foreground, theme.light ? 0.34 : 0.28)

                Label {
                    anchors.centerIn: parent
                    visible: tile.rowChecked
                    text: "✓"
                    font.pixelSize: ui.fontCaption
                    font.bold: true
                    color: theme.accentForeground
                }

                MouseArea {
                    anchors.fill: parent
                    anchors.margins: -4
                    cursorShape: Qt.PointingHandCursor
                    onClicked: function(mouse) {
                        mouse.accepted = true
                        backend.toggleQueued(tile.rowId, tile.rowIsStack)
                    }
                }
            }

            // 2-line title + subtitle/timestamp hierarchy.
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 5

                    Label {
                        id: rowTitleLbl
                        Layout.fillWidth: true
                        text: tile.rowName
                        font.pixelSize: ui.fontRowTitle
                        font.weight: tile.selected ? Font.DemiBold : Font.Medium
                        color: (tile.rowActive && !tile.rowIgnored) ? theme.foreground : ui.secondaryText
                        elide: Text.ElideRight

                        HoverHandler { id: titleHover }
                        ToolTip.visible: titleHover.hovered && rowTitleLbl.truncated
                        ToolTip.delay: 450
                        ToolTip.text: tile.rowName
                    }

                    // Subtle user-note cue with hover preview
                    Item {
                        visible: tile.rowUserNote.length > 0
                        implicitWidth: 14
                        implicitHeight: 16

                        HoverHandler { id: noteCueHover }

                        Label {
                            anchors.centerIn: parent
                            text: "✎"
                            font.pixelSize: ui.fontCaption
                            color: theme.accent
                        }

                        ToolTip.visible: noteCueHover.hovered
                        ToolTip.delay: 250
                        ToolTip.text: tile.rowUserNote
                    }

                    // Ignored / muted cue
                    Rectangle {
                        visible: tile.rowIgnored
                        implicitWidth: ignTag.implicitWidth + 8
                        implicitHeight: 16
                        radius: ui.pillRadius
                        color: ui.subtleFill
                        border.width: 1
                        border.color: ui.borderColor

                        Label {
                            id: ignTag
                            anchors.centerIn: parent
                            text: qsTr("Ignored")
                            font.pixelSize: Math.max(9, ui.fontCaption - 1)
                            color: ui.tertiaryText
                        }
                    }

                    // Non-portable badge (portable rows remain visually quiet).
                    Rectangle {
                        visible: tile.rowPortability !== "portable"
                        implicitWidth: portTag.implicitWidth + 8
                        implicitHeight: 16
                        radius: ui.pillRadius
                        color: ui.alpha(ui.portabilityColor(tile.rowPortability), ui.pillAlpha)
                        border.width: 1
                        border.color: ui.alpha(ui.portabilityColor(tile.rowPortability), 0.35)

                        Label {
                            id: portTag
                            anchors.centerIn: parent
                            text: ui.portabilityLabel(tile.rowPortability)
                            font.pixelSize: Math.max(9, ui.fontCaption - 1)
                            color: ui.portabilityColor(tile.rowPortability)
                        }
                    }

                    // High-risk warning indicator (only for local edits, /etc, or cascade blocks).
                    Item {
                        visible: tile.rowHasHighRiskWarning
                        implicitWidth: 14
                        implicitHeight: 16

                        HoverHandler { id: warnHover }

                        Label {
                            anchors.centerIn: parent
                            text: "!"
                            font.pixelSize: ui.fontCaption
                            font.bold: true
                            color: ui.redColor
                        }

                        ToolTip.visible: warnHover.hovered
                        ToolTip.delay: 300
                        ToolTip.text: qsTr("High risk: local modifications, protected paths, or dependency impact")
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6

                    Label {
                        Layout.fillWidth: true
                        text: tile.rowSubtitle
                        font.pixelSize: ui.fontCaption
                        color: ui.secondaryText
                        elide: Text.ElideRight
                    }

                    // Quiet provenance dot + relative timestamp
                    RowLayout {
                        visible: tile.timeCue.text.length > 0
                        spacing: 4

                        HoverHandler { id: timeHover }

                        Rectangle {
                            Layout.preferredWidth: 6
                            Layout.preferredHeight: 6
                            radius: 3
                            color: tile.timeCue.dot
                        }

                        Label {
                            text: tile.timeCue.text
                            font.pixelSize: ui.fontMicro
                            color: ui.tertiaryText
                        }

                        ToolTip.visible: timeHover.hovered && tile.timestampTooltip.length > 0
                        ToolTip.delay: 350
                        ToolTip.text: tile.timestampTooltip
                    }
                }
            }

            // Trailing semantic status pill.
            Rectangle {
                implicitWidth: statusPillText.implicitWidth + 12
                implicitHeight: 22
                radius: ui.pillRadius
                color: ui.alpha(tile.pillColor, ui.pillAlpha)
                border.width: 1
                border.color: ui.alpha(tile.pillColor, 0.35)

                Label {
                    id: statusPillText
                    anchors.centerIn: parent
                    text: ui.statusLabel(tile.rowLiveStatus, tile.rowActive, tile.rowIsStack)
                    font.pixelSize: ui.fontCaption
                    font.weight: Font.Medium
                    color: tile.pillColor
                }
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Walkthrough mode checklist header.
        Rectangle {
            visible: root.mode === 1
            Layout.fillWidth: true
            implicitHeight: wtHeaderCol.implicitHeight + 16
            color: ui.surfaceColor

            ColumnLayout {
                id: wtHeaderCol
                anchors.fill: parent
                anchors.margins: 10
                spacing: 6

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6

                    Label {
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        text: qsTr("Walkthrough Checklist")
                        font.pixelSize: ui.fontRowTitle
                        font.weight: Font.DemiBold
                        color: theme.foreground
                    }

                    Label {
                        text: backend.walkthroughTotal > 0
                              ? qsTr("%1 / %2")
                                .arg(ui.formatNumber(Math.min(backend.walkthroughIndex + 1, backend.walkthroughTotal)))
                                .arg(ui.formatNumber(backend.walkthroughTotal))
                              : qsTr("%1 / %2").arg(ui.formatNumber(0)).arg(ui.formatNumber(0))
                        font.pixelSize: ui.fontCaption
                        color: ui.secondaryText
                    }
                }

                CheckBox {
                    Layout.fillWidth: true
                    padding: 0
                    text: qsTr("Skip already matching items")
                    font.family: ui.uiFont
                    font.pixelSize: ui.fontCaption
                    Material.roundedScale: theme.radius
                    focusPolicy: Qt.NoFocus
                    checked: backend.walkthroughSkipMatching
                    onToggled: backend.walkthroughSkipMatching = checked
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

        // Main list area
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            // Manage Mode — Items ListView
            ListView {
                id: itemList
                objectName: "itemList"
                visible: root.mode === 0 && !backend.stacksScope
                anchors.fill: parent
                anchors.margins: 6
                clip: true
                spacing: 2
                boundsBehavior: Flickable.StopAtBounds
                model: backend.itemsModel
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                section.property: "sectionGroupKey"
                section.criteria: ViewSection.FullString
                section.labelPositioning: ViewSection.InlineLabels | ViewSection.CurrentLabelAtStart
                section.delegate: SectionHeader {}

                delegate: RowTile {
                    required property int index
                    required property string itemId
                    required property string name
                    required property string subtitle
                    required property string category
                    required property string subcategory
                    required property string version
                    required property string stockValue
                    required property string currentValue
                    required property string portability
                    required property string liveStatus
                    required property bool checked
                    required property bool isStack
                    required property bool hasHighRiskWarning
                    required property bool active
                    required property string machineCreatedAt
                    required property string machineModifiedAt
                    required property string manifestUpdatedAt
                    required property string machineTimestampSource
                    required property string driftDirection
                    required property string userNote
                    required property bool ignored

                    width: ListView.view.width
                    rowIndex: index
                    rowId: itemId
                    rowName: name
                    rowSubtitle: ui.localizedSubtitle(false, category, subcategory, version,
                                                      stockValue, currentValue, 0, 0, subtitle)
                    rowPortability: portability
                    rowLiveStatus: liveStatus
                    rowChecked: checked
                    rowIsStack: isStack
                    rowHasHighRiskWarning: hasHighRiskWarning
                    rowActive: active
                    rowMachineCreatedAt: machineCreatedAt
                    rowMachineModifiedAt: machineModifiedAt
                    rowManifestUpdatedAt: manifestUpdatedAt
                    rowMachineTimestampSource: machineTimestampSource
                    rowDriftDirection: driftDirection
                    rowUserNote: userNote
                    rowIgnored: ignored

                    onSelectRowClicked: {
                        itemList.currentIndex = index
                        backend.selectItem(itemId)
                    }
                    onActivateRowClicked: {
                        itemList.currentIndex = index
                        backend.selectItem(itemId)
                        root.activateCurrent()
                    }
                }
            }

            // Manage Mode — Composite Stacks ListView
            ListView {
                id: stackList
                objectName: "stackList"
                visible: root.mode === 0 && backend.stacksScope
                anchors.fill: parent
                anchors.margins: 6
                clip: true
                spacing: 2
                boundsBehavior: Flickable.StopAtBounds
                model: backend.stacksModel
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                section.property: "sectionGroupKey"
                section.criteria: ViewSection.FullString
                section.labelPositioning: ViewSection.InlineLabels | ViewSection.CurrentLabelAtStart
                section.delegate: SectionHeader {}

                delegate: RowTile {
                    required property int index
                    required property string itemId
                    required property string name
                    required property string subtitle
                    required property string portability
                    required property string liveStatus
                    required property bool checked
                    required property bool isStack
                    required property bool hasHighRiskWarning
                    required property int memberCount
                    required property int installedMemberCount
                    required property string machineCreatedAt
                    required property string machineModifiedAt
                    required property string manifestUpdatedAt
                    required property string driftDirection

                    width: ListView.view.width
                    rowIndex: index
                    rowId: itemId
                    rowName: name
                    rowSubtitle: ui.localizedSubtitle(true, "", "", "", "", "",
                                                      installedMemberCount, memberCount, subtitle)
                    rowPortability: portability
                    rowLiveStatus: liveStatus
                    rowChecked: checked
                    rowIsStack: isStack
                    rowHasHighRiskWarning: hasHighRiskWarning
                    rowActive: true
                    rowMachineCreatedAt: machineCreatedAt
                    rowMachineModifiedAt: machineModifiedAt
                    rowManifestUpdatedAt: manifestUpdatedAt
                    rowDriftDirection: driftDirection

                    onSelectRowClicked: {
                        stackList.currentIndex = index
                        backend.selectStack(itemId)
                    }
                    onActivateRowClicked: {
                        stackList.currentIndex = index
                        backend.selectStack(itemId)
                        root.activateCurrent()
                    }
                }
            }

            // Walkthrough Mode Checklist ListView
            ListView {
                id: walkthroughList
                objectName: "walkthroughList"
                visible: root.mode === 1
                anchors.fill: parent
                anchors.margins: 6
                clip: true
                spacing: 2
                boundsBehavior: Flickable.StopAtBounds
                model: backend.walkthroughModel
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                delegate: Rectangle {
                    id: wtDelegate
                    required property int index
                    required property string entryId
                    required property bool isStack
                    required property string name
                    required property string subtitle
                    required property string liveStatus
                    required property string decision
                    required property bool manualOnly

                    readonly property bool isCurrent: !backend.walkthroughCompleted && backend.walkthroughIndex === index
                    readonly property color decColor: decision === "queued"
                                                      ? theme.accent
                                                      : (decision === "resolved" ? ui.greenColor : ui.tertiaryText)

                    width: ListView.view.width
                    height: 48
                    radius: ui.pillRadius
                    color: isCurrent ? ui.selectionColor : (wtHover.hovered ? ui.subtleFill : "transparent")

                    HoverHandler { id: wtHover }

                    Rectangle {
                        visible: wtDelegate.isCurrent
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.topMargin: 6
                        anchors.bottomMargin: 6
                        width: 3
                        radius: Math.min(2, ui.pillRadius)
                        color: theme.accent
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 8

                        Label {
                            Layout.preferredWidth: 16
                            horizontalAlignment: Text.AlignHCenter
                            text: wtDelegate.decision === "queued"
                                  ? "✓"
                                  : (wtDelegate.decision === "skipped"
                                     ? "↷"
                                     : (wtDelegate.decision === "resolved" ? "✔" : "•"))
                            font.pixelSize: ui.fontRowTitle
                            font.bold: wtDelegate.decision !== "skipped"
                            color: wtDelegate.decColor
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1

                            Label {
                                Layout.fillWidth: true
                                text: wtDelegate.name
                                font.pixelSize: ui.fontBody
                                font.weight: wtDelegate.isCurrent ? Font.DemiBold : Font.Normal
                                color: wtDelegate.decision === "skipped" ? ui.secondaryText : theme.foreground
                                elide: Text.ElideRight
                            }

                            Label {
                                Layout.fillWidth: true
                                text: wtDelegate.isStack ? qsTr("Composite Stack") : wtDelegate.subtitle
                                font.pixelSize: ui.fontCaption
                                color: ui.secondaryText
                                elide: Text.ElideRight
                            }
                        }

                        Label {
                            visible: wtDelegate.manualOnly
                            text: qsTr("Manual")
                            font.pixelSize: ui.fontCaption
                            color: ui.tertiaryText
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: backend.walkthroughJumpTo(wtDelegate.index)
                    }
                }
            }

            // Empty / Loading States (never a blank pane).
            ColumnLayout {
                anchors.centerIn: parent
                width: parent.width - 36
                spacing: 10
                visible: root.activeCount === 0

                BusyIndicator {
                    Layout.alignment: Qt.AlignHCenter
                    visible: backend.scanning && !backend.hasData
                    running: visible
                }

                Label {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    font.pixelSize: ui.fontBody
                    color: ui.secondaryText
                    text: {
                        if (backend.scanning && !backend.hasData)
                            return qsTr("Scanning Omarchy customizations…")
                        if (backend.cleanStockBox)
                            return qsTr("This machine matches stock Omarchy.")
                        if (root.mode === 1)
                            return qsTr("No pending items to walk through.")
                        if (backend.searchText.length > 0)
                            return qsTr("No matches for \"%1\"").arg(backend.searchText)
                        return qsTr("No items match your filters.")
                    }
                }

                Flow {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.maximumWidth: parent.width
                    visible: root.mode === 0 && backend.hasData && !backend.cleanStockBox
                    spacing: 8

                    OmakitButton {
                        objectName: "clearSearchEmptyBtn"
                        visible: backend.searchText.length > 0
                        compact: true
                        text: qsTr("Clear search")
                        onClicked: backend.searchText = ""
                    }

                    OmakitButton {
                        id: searchEverythingBtn
                        objectName: "searchEverythingBtn"
                        visible: backend.searchText.length > 0 && root.hasNarrowingFilters
                        compact: true
                        highlighted: true
                        text: qsTr("Search everything")
                        onClicked: {
                            backend.showPortable = true
                            backend.showPersonal = true
                            backend.showMachineSpecific = true
                            backend.showInactive = true
                            backend.showIgnored = true
                            backend.categoryFilter = ""
                            backend.statusFilter = ""
                        }
                    }

                    OmakitButton {
                        visible: backend.searchText.length === 0
                        compact: true
                        text: qsTr("Reset filters (0)")
                        onClicked: backend.resetFilters()
                    }
                }

                OmakitButton {
                    id: listEmptyOpenBtn
                    Layout.alignment: Qt.AlignHCenter
                    visible: backend.cleanStockBox
                    compact: true
                    highlighted: true
                    text: qsTr("Open Manifest")
                    onClicked: backend.openManifestDialog()
                }
            }
        }

        // Bottom list footer with visible & queued counts + batch shortcuts.
        Rectangle {
            visible: root.mode === 0
            Layout.fillWidth: true
            implicitHeight: 34
            color: ui.surfaceColor

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 1
                color: ui.borderColor
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                spacing: 6

                Label {
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    font.pixelSize: ui.fontCaption
                    color: ui.secondaryText
                    text: qsTr("%1 · %2")
                          .arg(backend.searchText.length > 0
                               ? qsTr("%Ln matches", "", root.activeCount)
                               : qsTr("%Ln shown", "", root.activeCount))
                          .arg(qsTr("%Ln queued", "", backend.queuedCount))
                }

                Label {
                    visible: root.activeCount > 0
                    text: qsTr("Select visible")
                    font.pixelSize: ui.fontCaption
                    color: theme.accent

                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -4
                        cursorShape: Qt.PointingHandCursor
                        onClicked: backend.selectAllVisible()
                    }
                }

                Label {
                    visible: backend.queuedCount > 0
                    text: qsTr("Clear")
                    font.pixelSize: ui.fontCaption
                    color: ui.secondaryText

                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -4
                        cursorShape: Qt.PointingHandCursor
                        onClicked: backend.clearQueue()
                    }
                }
            }
        }
    }
}
