import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// Sleek Omarchy/OmaControl hairline button: flat low-alpha fill + 1px hairline
// border by default, solid accent or danger fill when highlighted/danger, zero
// raised Material drop shadows, and Omarchy's live monospace typeface.
Button {
    id: control

    property bool danger: false
    property bool compact: false

    readonly property color fg: theme.foreground
    readonly property color rawDangerColor: theme.colors.red !== undefined ? theme.colors.red : "#f7768e"
    readonly property color dangerColor: theme.light ? Qt.darker(rawDangerColor, 1.12) : rawDangerColor
    readonly property color fillColor: {
        if (control.danger && control.highlighted)
            return control.down ? Qt.darker(dangerColor, 1.12) : (control.hovered ? Qt.lighter(dangerColor, 1.06) : dangerColor)
        if (control.highlighted)
            return control.down ? Qt.darker(theme.accent, 1.12) : (control.hovered ? Qt.lighter(theme.accent, 1.06) : theme.accent)
        if (control.down)
            return Qt.rgba(fg.r, fg.g, fg.b, theme.light ? 0.12 : 0.14)
        if (control.hovered)
            return Qt.rgba(fg.r, fg.g, fg.b, theme.light ? 0.08 : 0.09)
        return Qt.rgba(fg.r, fg.g, fg.b, theme.light ? 0.035 : 0.04)
    }
    readonly property color borderColor: {
        if (control.danger && control.highlighted)
            return dangerColor
        if (control.highlighted)
            return theme.accent
        if (control.danger)
            return Qt.rgba(dangerColor.r, dangerColor.g, dangerColor.b, control.hovered ? 0.65 : 0.42)
        if (control.hovered || control.visualFocus)
            return Qt.rgba(fg.r, fg.g, fg.b, theme.light ? 0.34 : 0.30)
        return Qt.rgba(fg.r, fg.g, fg.b, theme.light ? 0.20 : 0.16)
    }
    readonly property color labelColor: {
        if (control.danger && control.highlighted) {
            const lin = function(v) { return v <= 0.04045 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4) }
            const lum = 0.2126 * lin(dangerColor.r) + 0.7152 * lin(dangerColor.g) + 0.0722 * lin(dangerColor.b)
            return lum > 0.179 ? "#000000" : "#ffffff"
        }
        if (control.highlighted)
            return theme.accentForeground
        if (control.danger)
            return dangerColor
        return theme.foreground
    }

    implicitWidth: Math.max(compact ? 28 : 44, contentLabel.implicitWidth + leftPadding + rightPadding)
    implicitHeight: compact ? 26 : 30
    topInset: 0
    bottomInset: 0
    leftInset: 0
    rightInset: 0
    topPadding: compact ? 2 : 4
    bottomPadding: compact ? 2 : 4
    leftPadding: compact ? 9 : 12
    rightPadding: compact ? 9 : 12
    focusPolicy: Qt.NoFocus
    opacity: enabled ? 1.0 : 0.45
    Accessible.role: Accessible.Button
    Accessible.name: text

    font.family: theme.fontFamily
    font.pixelSize: compact ? Math.max(10, theme.textSize - 1) : theme.textSize
    font.weight: highlighted ? Font.DemiBold : Font.Medium

    Material.elevation: 0
    Material.roundedScale: theme.radius

    background: Rectangle {
        radius: control.compact ? Math.min(4, theme.radius) : theme.radius
        color: control.fillColor
        border.width: 1
        border.color: control.borderColor
    }

    contentItem: Label {
        id: contentLabel
        text: control.text
        font: control.font
        color: control.labelColor
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}
