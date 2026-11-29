import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Item {
    id: root

    required property var ui
    readonly property bool searchFocused: searchField.activeFocus

    signal searchSubmitted()
    signal searchCancelled()

    function focusSearch() {
        searchField.forceActiveFocus()
        searchField.selectAll()
    }

    function openCategoryPopup() {
        if (!backend.stacksScope)
            categoryCombo.popup.open()
    }

    implicitHeight: filterColumn.implicitHeight + 20

    Connections {
        target: backend
        function onFilterStateChanged() {
            if (searchField.text !== backend.searchText)
                searchField.text = backend.searchText
        }
    }

    ColumnLayout {
        id: filterColumn
        anchors.fill: parent
        anchors.margins: 10
        spacing: 8

        // Row 1: Search field (Material TextField floats placeholderText cleanly).
        RowLayout {
            Layout.fillWidth: true
            spacing: 4

            TextField {
                id: searchField
                objectName: "searchField"
                Layout.fillWidth: true
                implicitHeight: 34
                topInset: 0
                bottomInset: 0
                leftInset: 0
                rightInset: 0
                topPadding: 6
                bottomPadding: 6
                leftPadding: 10
                rightPadding: clearSearchBtn.visible ? 30 : 10
                verticalAlignment: TextInput.AlignVCenter
                // Hide placeholder while text is entered so Material's floating
                // label never collides with the top border of the 34px box.
                placeholderText: text.length > 0 ? "" : qsTr("Search packages, plugins, configs, paths… (/)")
                font.family: ui.uiFont
                font.pixelSize: ui.fontCaption
                color: theme.foreground
                placeholderTextColor: ui.tertiaryText
                Material.roundedScale: theme.radius
                selectByMouse: true
                background: Rectangle {
                    radius: ui.pillRadius
                    color: ui.recessedColor
                    border.width: 1
                    border.color: searchField.activeFocus ? theme.accent : ui.controlBorder
                }
                onTextEdited: backend.searchText = text
                Keys.onReturnPressed: root.searchSubmitted()
                Keys.onEnterPressed: root.searchSubmitted()
                Keys.onEscapePressed: {
                    if (text.length > 0) {
                        text = ""
                        backend.searchText = ""
                    }
                    root.searchCancelled()
                }

                ToolButton {
                    id: clearSearchBtn
                    objectName: "clearSearchBtn"
                    anchors.right: parent.right
                    anchors.rightMargin: 4
                    anchors.verticalCenter: parent.verticalCenter
                    visible: searchField.text.length > 0
                    width: 24
                    height: 24
                    topInset: 0
                    bottomInset: 0
                    leftInset: 0
                    rightInset: 0
                    padding: 0
                    focusPolicy: Qt.NoFocus
                    text: "×"
                    Material.roundedScale: theme.radius
                    contentItem: Label {
                        text: clearSearchBtn.text
                        font.pixelSize: ui.fontRowTitle
                        font.bold: true
                        color: clearSearchBtn.hovered ? theme.foreground : ui.secondaryText
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    onClicked: {
                        searchField.text = ""
                        backend.searchText = ""
                        searchField.forceActiveFocus()
                    }
                }
            }
        }

        // Row 2: Portability filter chips [1] Portable, [2] Personal, [3] Machine.
        Flow {
            Layout.fillWidth: true
            spacing: 6

            Repeater {
                model: [
                    {
                        key: "1",
                        label: qsTr("Portable"),
                        count: backend.portableCount,
                        active: backend.showPortable,
                        accent: theme.accent,
                        toggle: function() { backend.showPortable = !backend.showPortable }
                    },
                    {
                        key: "2",
                        label: qsTr("Personal"),
                        count: backend.personalCount,
                        active: backend.showPersonal,
                        accent: ui.yellowColor,
                        toggle: function() { backend.showPersonal = !backend.showPersonal }
                    },
                    {
                        key: "3",
                        label: qsTr("Machine"),
                        count: backend.machineSpecificCount,
                        active: backend.showMachineSpecific,
                        accent: ui.cyanColor,
                        toggle: function() { backend.showMachineSpecific = !backend.showMachineSpecific }
                    }
                ]

                delegate: Rectangle {
                    required property var modelData
                    implicitWidth: chipRow.implicitWidth + 14
                    implicitHeight: 26
                    radius: ui.pillRadius
                    color: modelData.active ? ui.alpha(modelData.accent, ui.pillAlpha) : "transparent"
                    border.width: 1
                    border.color: modelData.active ? ui.alpha(modelData.accent, 0.45) : ui.borderColor

                    RowLayout {
                        id: chipRow
                        anchors.centerIn: parent
                        spacing: 4

                        Label {
                            text: modelData.key
                            font.pixelSize: ui.fontCaption
                            font.bold: true
                            color: modelData.active ? modelData.accent : ui.tertiaryText
                        }
                        Label {
                            text: modelData.label
                            font.pixelSize: ui.fontCaption
                            font.weight: modelData.active ? Font.DemiBold : Font.Normal
                            color: modelData.active ? theme.foreground : ui.secondaryText
                        }
                        Label {
                            text: ui.formatNumber(modelData.count)
                            font.pixelSize: ui.fontCaption
                            color: modelData.active ? ui.secondaryText : ui.tertiaryText
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: modelData.toggle()
                    }
                }
            }
        }

        // Row 3: Scope toggle (Stacks | Items) + Show Inactive toggle.
        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 30
                radius: ui.pillRadius
                color: ui.recessedColor
                border.width: 1
                border.color: ui.borderColor

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 2
                    spacing: 2

                    Rectangle {
                        objectName: "scopeStacksBtn"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        radius: ui.pillRadius
                        color: backend.stacksScope ? theme.accent : "transparent"

                        Label {
                            anchors.centerIn: parent
                            width: parent.width - 8
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                            text: qsTr("Stacks (%1)").arg(ui.formatNumber(backend.totalStackCount))
                            font.pixelSize: ui.fontCaption
                            font.weight: backend.stacksScope ? Font.DemiBold : Font.Normal
                            color: backend.stacksScope ? theme.accentForeground : ui.secondaryText
                        }
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: backend.stacksScope = true
                        }
                    }

                    Rectangle {
                        objectName: "scopeItemsBtn"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        radius: ui.pillRadius
                        color: !backend.stacksScope ? theme.accent : "transparent"

                        Label {
                            objectName: "itemCount"
                            anchors.centerIn: parent
                            width: parent.width - 8
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                            text: qsTr("%Ln items", "", backend.totalItemCount)
                            font.pixelSize: ui.fontCaption
                            font.weight: !backend.stacksScope ? Font.DemiBold : Font.Normal
                            color: !backend.stacksScope ? theme.accentForeground : ui.secondaryText
                        }
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: backend.stacksScope = false
                        }
                    }
                }
            }

            Rectangle {
                visible: !backend.stacksScope
                implicitWidth: inactiveRow.implicitWidth + 14
                implicitHeight: 30
                radius: ui.pillRadius
                color: backend.showInactive ? ui.alpha(theme.accent, ui.pillAlpha) : "transparent"
                border.width: 1
                border.color: backend.showInactive ? ui.alpha(theme.accent, 0.45) : ui.borderColor

                RowLayout {
                    id: inactiveRow
                    anchors.centerIn: parent
                    spacing: 4

                    Rectangle {
                        Layout.preferredWidth: 6
                        Layout.preferredHeight: 6
                        radius: 3
                        color: backend.showInactive ? theme.accent : ui.tertiaryText
                    }
                    Label {
                        text: qsTr("Inactive")
                        font.pixelSize: ui.fontCaption
                        color: backend.showInactive ? theme.foreground : ui.secondaryText
                    }
                }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: backend.showInactive = !backend.showInactive
                }
            }
        }

        // Row 4: Category dropdown (Items scope only, OmaControl hairline chrome).
        ComboBox {
            id: categoryCombo
            objectName: "categoryCombo"
            visible: !backend.stacksScope
            Layout.fillWidth: true
            implicitHeight: 30
            topInset: 0
            bottomInset: 0
            leftInset: 0
            rightInset: 0
            font.family: ui.uiFont
            font.pixelSize: ui.fontCaption
            Material.roundedScale: theme.radius
            focusPolicy: Qt.NoFocus
            model: backend.categoryOptions
            background: Rectangle {
                radius: ui.pillRadius
                color: categoryCombo.hovered ? ui.subtleFill : ui.controlFill
                border.width: 1
                border.color: categoryCombo.popup.visible ? theme.accent : ui.controlBorder
            }
            contentItem: Label {
                leftPadding: 10
                rightPadding: 28
                text: categoryCombo.displayText
                font: categoryCombo.font
                color: theme.foreground
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
            }
            popup: Popup {
                y: categoryCombo.height + 2
                width: categoryCombo.width
                implicitHeight: Math.min(300, contentItem.implicitHeight + 8)
                padding: 4
                background: Rectangle {
                    color: theme.background
                    border.width: 1
                    border.color: ui.controlBorder
                    radius: ui.pillRadius
                }
                contentItem: ListView {
                    clip: true
                    implicitHeight: contentHeight
                    model: categoryCombo.popup.visible ? categoryCombo.delegateModel : null
                    currentIndex: categoryCombo.highlightedIndex
                    ScrollIndicator.vertical: ScrollIndicator {}
                }
            }
            currentIndex: {
                const opts = backend.categoryOptions
                for (let i = 0; i < opts.length; ++i) {
                    if (opts[i].id === backend.categoryFilter)
                        return i
                }
                return 0
            }
            displayText: {
                const opts = backend.categoryOptions
                if (currentIndex >= 0 && currentIndex < opts.length) {
                    const opt = opts[currentIndex]
                    return qsTr("%1 (%2)").arg(ui.categoryLabel(opt.id)).arg(ui.formatNumber(opt.count))
                }
                return ui.categoryLabel("")
            }
            onActivated: function(idx) {
                const opts = backend.categoryOptions
                if (idx >= 0 && idx < opts.length)
                    backend.categoryFilter = opts[idx].id
            }
            delegate: ItemDelegate {
                id: catDelegate
                required property var modelData
                required property int index
                width: categoryCombo.width - 8
                implicitHeight: 28
                highlighted: categoryCombo.highlightedIndex === index
                background: Rectangle {
                    radius: ui.pillRadius
                    color: catDelegate.highlighted ? ui.selectionColor : (catDelegate.hovered ? ui.subtleFill : "transparent")
                }
                contentItem: RowLayout {
                    spacing: 8
                    Label {
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        text: ui.categoryLabel(modelData.id)
                        font.family: ui.uiFont
                        font.pixelSize: ui.fontCaption
                        color: theme.foreground
                    }
                    Label {
                        text: ui.formatNumber(modelData.count)
                        font.family: ui.uiFont
                        font.pixelSize: ui.fontCaption
                        color: ui.secondaryText
                    }
                }
            }
        }

        // Row 5: Status filter chips (compact, only non-zero or active statuses shown).
        Flow {
            Layout.fillWidth: true
            spacing: 4

            Repeater {
                model: [
                    { id: "", label: qsTr("All"), count: backend.totalItemCount, color: theme.accent, alwaysShow: true },
                    { id: "not_installed", label: qsTr("Missing"), count: backend.missingCount, color: theme.accent, alwaysShow: false },
                    { id: "installed", label: qsTr("Installed"), count: backend.installedCount, color: ui.greenColor, alwaysShow: false },
                    { id: "differs", label: qsTr("Differs"), count: backend.differsCount, color: ui.yellowColor, alwaysShow: false },
                    { id: "removed_from_stock", label: qsTr("Removed"), count: backend.removedStockCount, color: ui.redColor, alwaysShow: false },
                    { id: "manual_only", label: qsTr("Manual"), count: backend.manualCount, color: ui.secondaryText, alwaysShow: false }
                ]

                delegate: Rectangle {
                    required property var modelData
                    readonly property bool selected: backend.statusFilter === modelData.id
                    visible: modelData.alwaysShow || modelData.count > 0 || selected
                    implicitWidth: statusChipLabel.implicitWidth + 12
                    implicitHeight: 22
                    radius: ui.pillRadius
                    color: selected ? ui.alpha(modelData.color, ui.pillAlpha) : "transparent"
                    border.width: 1
                    border.color: selected ? ui.alpha(modelData.color, 0.5) : ui.borderColor

                    Label {
                        id: statusChipLabel
                        anchors.centerIn: parent
                        text: modelData.id === ""
                              ? modelData.label
                              : qsTr("%1 %2").arg(modelData.label).arg(ui.formatNumber(modelData.count))
                        font.pixelSize: ui.fontCaption
                        font.weight: selected ? Font.DemiBold : Font.Normal
                        color: selected ? (modelData.id === "" ? theme.accent : modelData.color) : ui.secondaryText
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: backend.statusFilter = (selected && modelData.id !== "") ? "" : modelData.id
                    }
                }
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
