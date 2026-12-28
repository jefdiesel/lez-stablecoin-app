import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls

import "StableText.js" as T

// What the app doesn't know about transactions it sent before, beside every button that
// sends another: ones the user stopped waiting for, and notes that can't be read.
ColumnLayout {
    id: root

    property var backend: null
    // The position the button is for.
    property string ownerId: ""

    readonly property var earlier: backend && backend.earlierTransactions ? backend.earlierTransactions : []
    readonly property var here: earlier.filter(function(entry) { return entry.ownerId === ownerId })
    readonly property string problem: backend ? T.clean(backend.recordsError) : ""

    spacing: Theme.spacing.medium
    visible: earlier.length > 0 || problem !== ""

    LogosNotice {
        objectName: "stableEarlierNotice"
        Layout.fillWidth: true
        shown: root.earlier.length > 0
        severity: LogosNotice.Warning
        title: root.here.length > 0
            ? qsTr("An earlier transaction for this position can still go through")
            : qsTr("An earlier transaction can still go through")
        message: {
            const entry = root.here.length > 0 ? root.here[0] : root.earlier[0]
            if (!entry)
                return ""
            const id = T.clean(entry.transactionId)
            return qsTr("You stopped waiting for \"%1\"%2, and it isn't settled.").arg(T.operationTitle(entry.kind))
                    .arg(id === "" ? "" : qsTr(" (transaction %1)").arg(T.shortId(id)))
                + " " + (root.here.length > 0
                    ? qsTr("It may be carried out as well as what you do now. ") : "")
                + qsTr("While it waits, the network refuses another transaction from the same position or fee payer. If the network lost it, a new one goes through.")
        }
    }
    LogosNotice {
        objectName: "stableRecordsNotice"
        Layout.fillWidth: true
        shown: root.problem !== ""
        severity: LogosNotice.Warning
        title: qsTr("Nothing can be sent right now")
        message: T.explain(root.problem)
    }
    LogosButton {
        objectName: "stableRecordsAside"
        visible: root.problem === "records_damaged"
        text: qsTr("I checked my positions, go on")
        onClicked: root.backend.setRecordsAside()
    }
}
