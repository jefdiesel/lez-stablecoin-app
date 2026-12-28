import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls

import "StableText.js" as T

// One line of a preview: what a value is now and what it becomes.
Item {
    id: root

    property string label: ""
    property string before: ""
    property string after: ""
    property color afterColor: Theme.palette.text

    readonly property bool changes: before !== "" && before !== after
    readonly property bool stacked: labelText.implicitWidth + values.implicitWidth + Theme.spacing.large > width

    Layout.fillWidth: true
    implicitHeight: root.stacked ? labelText.implicitHeight + values.implicitHeight + Theme.spacing.tiny
                                 : Math.max(labelText.implicitHeight, values.implicitHeight)

    Accessible.role: Accessible.StaticText
    Accessible.name: root.changes ? qsTr("%1: from %2 to %3").arg(label).arg(before).arg(after)
                                  : qsTr("%1: %2").arg(label).arg(after)

    LogosText {
        id: labelText
        width: Math.min(implicitWidth, root.width)
        wrapMode: Text.WordWrap
        text: root.label
        color: Theme.palette.textSecondary
        font.pixelSize: Theme.typography.primaryText
    }

    Row {
        id: values
        x: root.stacked ? 0 : root.width - width
        y: root.stacked ? labelText.height + Theme.spacing.tiny : 0
        spacing: Theme.spacing.small

        LogosText {
            visible: root.changes
            text: root.before
            color: Theme.palette.textTertiary
            font.pixelSize: Theme.typography.primaryText
        }
        LogosText {
            visible: root.changes
            text: "→"
            color: Theme.palette.textTertiary
            font.pixelSize: Theme.typography.primaryText
        }
        LogosText {
            text: root.after
            color: root.afterColor
            font.pixelSize: Theme.typography.primaryText
            font.weight: Theme.typography.weightBold
        }
    }
}
