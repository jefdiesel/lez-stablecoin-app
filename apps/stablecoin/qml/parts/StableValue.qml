import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls

import "StableText.js" as T

// A label and its value on one line, or under each other where they don't fit. The value
// may be shortened; `full` is what the copy button gives.
Item {
    id: root

    property string label: ""
    property string value: ""
    property string full: ""
    property string unit: ""
    property color valueColor: Theme.palette.text
    property bool strong: false
    // Keeps values in line with others on the card that have a copy button.
    property bool copyColumn: true

    // From widths that stacking doesn't change. Asking the row itself would loop: stacking
    // hides the empty copy column, and the narrower row would then fit again.
    readonly property bool stacked: labelText.implicitWidth + valueText.implicitWidth
        + (full !== "" || copyColumn ? copyButton.implicitWidth + valueRow.spacing : 0) + Theme.spacing.large > width

    Layout.fillWidth: true
    implicitWidth: 200
    implicitHeight: root.stacked ? labelText.implicitHeight + valueRow.implicitHeight + Theme.spacing.tiny
                                 : Math.max(labelText.implicitHeight, valueRow.implicitHeight)

    LogosText {
        id: labelText
        text: root.label
        color: Theme.palette.textSecondary
        font.pixelSize: Theme.typography.primaryText
        width: Math.min(implicitWidth, root.width)
        wrapMode: Text.WordWrap
        y: root.stacked ? 0 : (root.height - height) / 2
    }

    RowLayout {
        id: valueRow
        x: root.stacked ? 0 : root.width - width
        y: root.stacked ? labelText.height + Theme.spacing.tiny : (root.height - height) / 2
        width: Math.min(implicitWidth, root.width)
        spacing: Theme.spacing.tiny

        LogosText {
            id: valueText
            Layout.fillWidth: true
            readonly property string plain: root.unit === "" ? root.value : root.value + " " + root.unit
            objectName: "stableValueText"
            text: T.breakable(plain)
            color: root.valueColor
            font.pixelSize: Theme.typography.primaryText
            font.weight: root.strong ? Theme.typography.weightBold : Theme.typography.weightMedium
            wrapMode: Text.Wrap
            Accessible.name: root.label + ": " + plain
        }

        LogosCopyButton {
            id: copyButton
            visible: root.full !== "" || root.copyColumn && !root.stacked
            opacity: root.full === "" ? 0 : 1
            enabled: root.full !== ""
            value: root.full
            Accessible.name: qsTr("Copy %1").arg(root.label)
        }
    }
}
