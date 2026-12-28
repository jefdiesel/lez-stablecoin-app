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

    // Nothing comes after an operation that can't be worked out: then only what is now.
    readonly property bool changes: before !== "" && after !== "" && before !== after
    readonly property string result: after === "" ? before : after
    readonly property bool stacked: labelText.implicitWidth + oneLine + Theme.spacing.large > width
    readonly property real oneLine: (changes ? beforeText.implicitWidth + values.spacing : 0) + (changes ? arrow.implicitWidth + afterRow.spacing : 0) + afterText.implicitWidth

    Layout.fillWidth: true
    implicitHeight: root.stacked ? labelText.implicitHeight + values.implicitHeight + Theme.spacing.tiny
                                 : Math.max(labelText.implicitHeight, values.implicitHeight)

    Accessible.role: Accessible.StaticText
    Accessible.name: root.changes ? qsTr("%1: from %2 to %3").arg(label).arg(before).arg(after)
                                  : qsTr("%1: %2").arg(label).arg(result)

    LogosText {
        id: labelText
        width: Math.min(implicitWidth, root.width)
        wrapMode: Text.WordWrap
        text: root.label
        color: Theme.palette.textSecondary
        font.pixelSize: Theme.typography.primaryText
    }

    // Two long amounts don't fit beside each other: the new one goes to a line of its own.
    Flow {
        id: values
        width: Math.min(Math.ceil(root.oneLine), root.width)
        x: root.stacked ? 0 : root.width - width
        y: root.stacked ? labelText.height + Theme.spacing.tiny : 0
        spacing: Theme.spacing.small

        LogosText {
            id: beforeText
            width: Math.min(implicitWidth, root.width)
            wrapMode: Text.Wrap
            visible: root.changes
            text: T.breakable(root.before)
            color: Theme.palette.textTertiary
            font.pixelSize: Theme.typography.primaryText
        }
        Row {
            id: afterRow
            spacing: Theme.spacing.small

            LogosText {
                id: arrow
                visible: root.changes
                text: "→"
                color: Theme.palette.textTertiary
                font.pixelSize: Theme.typography.primaryText
            }
            LogosText {
                id: afterText
                objectName: "stableChangeAfter"
                width: Math.min(implicitWidth, root.width - (root.changes ? arrow.implicitWidth + afterRow.spacing : 0))
                wrapMode: Text.Wrap
                text: T.breakable(root.result)
                color: root.afterColor
                font.pixelSize: Theme.typography.primaryText
                font.weight: Theme.typography.weightBold
            }
        }
    }
}
