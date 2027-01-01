import QtQuick
import QtQuick.Layouts

import Logos.Controls

import "StableText.js" as T

// Shown while this device proves a private transaction.
LogosNotice {
    id: root

    property string since: ""
    property int usual: 0
    property int minutes: 0

    objectName: "stableProving"
    shown: since !== ""
    severity: LogosNotice.Info
    title: qsTr("This computer is proving a private transaction")
    message: (minutes < 1 ? qsTr("It has just begun.") : T.plural(minutes, qsTr("It has been at it for %1 minute.").arg(minutes), qsTr("It has been at it for %1 minutes.").arg(minutes)))
        + " " + (usual > 0 ? qsTr("The last one took %1.").arg(T.proofTime(1, usual)) : qsTr("One takes several minutes."))
        + " " + qsTr("The wallet answers nothing else until it is done. If you close Basecamp now, nothing is lost: the app finds out later whether this was sent, and sends nothing else for it until then.")

    onSinceChanged: count()
    function count() { root.minutes = root.since === "" ? 0 : Math.max(0, Math.floor((Date.now() - Number(root.since)) / 60000)) }

    Timer {
        interval: 10000
        repeat: true
        running: root.since !== ""
        onTriggered: root.count()
    }
}
