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
    property bool shown: true

    readonly property var earlier: backend && backend.earlierTransactions ? backend.earlierTransactions : []
    readonly property var here: earlier.filter(function(entry) { return entry.ownerId === ownerId })
    // One that is no longer waiting, and that the user hasn't said to have seen.
    readonly property var over: earlier.filter(function(entry) { return T.clean(entry.settled) !== "" })[0] || null
    readonly property var first: over ? over : here.length > 0 ? here[0] : earlier.length > 0 ? earlier[0] : null
    readonly property string problem: backend ? T.clean(backend.recordsError) : ""

    spacing: Theme.spacing.medium
    visible: shown && (earlier.length > 0 || problem !== "")

    LogosNotice {
        objectName: "stableEarlierNotice"
        Layout.fillWidth: true
        shown: root.earlier.length > 0
        severity: LogosNotice.Warning
        title: root.over ? T.settledTitle(root.over) : root.here.length > 0
            ? (first && first.mayBeIncluded === true ? qsTr("An earlier transaction for this position isn't settled")
                : qsTr("An earlier transaction for this position can still go through"))
            : (first && first.mayBeIncluded === true ? qsTr("An earlier transaction isn't settled")
                : qsTr("An earlier transaction can still go through"))
        message: {
            if (!first)
                return ""
            const id = T.clean(first.transactionId)
            const stopped = qsTr("You stopped waiting for \"%1\"%2.").arg(T.operationTitle(first.kind))
                .arg(id === "" ? "" : qsTr(" (transaction %1)").arg(T.shortId(id)))
            if (root.over)
                return stopped + " " + T.settledText(root.over)
            if (first.mayBeIncluded === true)
                return stopped + " " + qsTr("The account has moved on since, so it may have gone through already, or another one took its place. The app can't tell which. Compare the position's numbers with what you did, so that you don't do it twice.")
            return stopped + " " + qsTr("If it still waits, the network refuses a new one from the same position or fee payer until it is carried out. If the network lost it, a new one goes through.")
                + (root.here.length > 0 ? " " + qsTr("If it is carried out first, what you do now comes on top of it.") : "")
        }
    }
    LogosButton {
        objectName: "stableEarlierSeen"
        visible: root.over !== null
        text: qsTr("I have seen this, go on")
        onClicked: root.backend.dismissEarlier(root.over.recordId)
    }
    LogosNotice {
        objectName: "stableRecordsNotice"
        Layout.fillWidth: true
        shown: root.problem !== ""
        severity: LogosNotice.Warning
        title: qsTr("Nothing can be sent right now")
        message: T.explain(root.problem, root.backend ? T.clean(root.backend.recordsFile) : "")
    }
    LogosNotice {
        objectName: "stableAsideError"
        Layout.fillWidth: true
        shown: root.problem === "records_damaged" && T.clean(root.backend.asideError) !== ""
        severity: LogosNotice.Error
        message: root.backend ? T.explain(root.backend.asideError, T.clean(root.backend.recordsFile)) : ""
    }
    LogosButton {
        objectName: "stableRecordsAside"
        visible: root.problem === "records_damaged"
        text: qsTr("I checked my positions, go on")
        onClicked: root.backend.setRecordsAside()
    }
}
