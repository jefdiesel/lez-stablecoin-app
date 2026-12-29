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

    // Only as far as needed: `item` whole on the page, with a little room. The layout around
    // it takes some frames to settle, so for a second it is followed, unless the user scrolls.
    function show(item) {
        following.item = item
        following.left = 20
        following.restart()
    }
    onMovementStarted: following.stop()
    Timer {
        id: following
        property Item item: null
        property int left: 0
        interval: 50
        repeat: true
        onTriggered: {
            if (--left < 0 || !item || !item.visible)
                stop()
            else
                root.follow(item)
        }
    }
    function follow(item) {
        const y = item.mapToItem(contentItem, 0, 0).y
        const top = Math.min(contentY, y - margin)
        contentY = Math.max(0, Math.min(Math.max(top, y + item.height + margin - height), contentHeight - height))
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
