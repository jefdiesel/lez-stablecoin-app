import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls

// A scrolling page: one column of content, centred, no wider than is easy to read.
Flickable {
    id: root

    property real maximumWidth: 1080
    default property alias content: column.data

    readonly property string windowClass: Theme.windowClass(width)
    readonly property real margin: Theme.pageMargin(width)

    clip: true
    boundsBehavior: Flickable.StopAtBounds
    contentWidth: width
    contentHeight: column.implicitHeight + 2 * margin

    function reveal(item) {
        const y = item.mapToItem(contentItem, 0, 0).y - margin
        contentY = Math.max(0, Math.min(y, contentHeight - height))
    }

    ScrollBar.vertical: LogosScrollBar {}

    ColumnLayout {
        id: column
        width: Math.min(root.width - 2 * root.margin, root.maximumWidth)
        x: (root.width - width) / 2
        y: root.margin
        spacing: Theme.spacing.large
    }
}
