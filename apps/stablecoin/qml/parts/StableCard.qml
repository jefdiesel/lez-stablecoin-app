import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls

// A titled surface for a group of values.
Rectangle {
    id: root

    property string title: ""
    default property alias content: column.data

    Layout.fillWidth: true
    implicitWidth: 300
    implicitHeight: column.implicitHeight + 2 * Theme.spacing.large
    radius: Theme.spacing.radiusLarge
    color: Theme.palette.backgroundSecondary
    border.width: Theme.size.borderWidth
    border.color: Theme.palette.borderSubtle

    ColumnLayout {
        id: column
        x: Theme.spacing.large
        y: Theme.spacing.large
        width: root.width - 2 * Theme.spacing.large
        spacing: Theme.spacing.medium

        LogosText {
            Layout.fillWidth: true
            visible: root.title !== ""
            text: root.title
            font.pixelSize: Theme.typography.subtitleText
            font.weight: Theme.typography.weightBold
            wrapMode: Text.WordWrap
        }
    }
}
