pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls

// The progress of one action, transaction by transaction: what OperationFlow::value()
// says, shown the same way in every app.
//
// No app uses this file under its own name. Basecamp runs all apps in one process, and Qt
// takes two QML types of the same name and module for the same type, so a second app could
// get the first one's copy. Each app sets LOGOS_OPERATION_QML_URI and
// LOGOS_OPERATION_QML_TYPE to names of its own, and CMake makes that module from this file.
Rectangle {
    id: root

    property var flow: ({})

    // The app's own words. The functions take what the flow holds and return text.
    required property var titleOf       // (kind): the action, as a heading
    required property var stepTitleOf   // (name): one of its transactions
    required property var explain       // (error, reason): what happened and what helps
    required property var amountText    // (feePaid): a fee, grouped or shortened
    // Follows "The account has moved on since it was sent, so it may have gone through already."
    required property string checkHint
    // Heading of an action whose outcome can't be read; %1 is its title.
    required property string unreadTitle
    // What the network refuses while the transaction waits.
    required property string blockedHint
    // The button that takes a failed action up again; none while it is empty.
    property string resumeText: ""
    // What the app does before anything is sent, while that takes long. Empty: it waits for the
    // network.
    property string workText: ""
    // (name): why the network may never take the transaction of this step, and what helps. Empty
    // where nothing of the kind is known. Shown once a few blocks have come without it.
    property var stuckText: function(name) { return "" }
    // Before the objectName of every part, for tests.
    property string namePrefix: "operation"

    signal dismissed()
    signal resumeRequested()
    signal stopRequested()

    function clean(value) {
        return String(value === undefined || value === null ? "" : value)
    }
    function shortId(id) {
        const text = clean(id)
        return text.length > 13 ? text.slice(0, 6) + "…" + text.slice(-4) : text
    }

    readonly property string state_: clean(flow.state)
    readonly property bool running: state_ === "running"
    // Sent, or perhaps sent, and not settled yet.
    readonly property bool unknown: state_ === "unknown"
    readonly property bool failed: state_ === "failed"
    // How it ended isn't known, so it can't be called unfinished either.
    readonly property bool unread: failed && flow.error === "outcome_unreadable"
    readonly property int doneCount: {
        let count = 0
        for (const step of root.flow.steps || [])
            if (step.status === "done") ++count
        return count
    }

    // Several copies of an app can run, and only one of them sends the steps. The others see the
    // same action through its note, and can't tell what that one does next.
    readonly property bool maySendElsewhere: failed && (flow.error === "interrupted" || flow.error === "records_taken")

    // A block takes what waits, unless there is too much of it or it can't be taken at all.
    readonly property int blocksToExpect: 3
    readonly property var currentStep: (flow.steps || [])[Number(flow.current || 0)] || ({})
    readonly property string stuck: (running || unknown) && flow.mayBeIncluded !== true && clean(currentStep.transactionId) !== ""
        && Number(flow.blocks || 0) >= blocksToExpect ? stuckText(clean(currentStep.name)) : ""

    readonly property bool stepsLeft: Number(flow.current || 0) + 1 < (flow.steps || []).length

    readonly property string title: running ? titleOf(flow.kind)
        : unknown ? qsTr("%1: not confirmed").arg(titleOf(flow.kind))
        : unread ? unreadTitle.arg(titleOf(flow.kind))
        : failed ? qsTr("%1: not finished").arg(titleOf(flow.kind))
        : qsTr("%1: done").arg(titleOf(flow.kind))

    objectName: namePrefix
    visible: state_ !== ""
    Layout.fillWidth: true
    implicitWidth: 300
    implicitHeight: column.implicitHeight + 2 * Theme.spacing.large
    radius: Theme.spacing.radiusLarge
    color: Theme.palette.backgroundSecondary
    border.width: Theme.size.borderWidth
    border.color: unknown || unread ? Theme.palette.warning : failed ? Theme.palette.errorBorder : running ? Theme.palette.border : Theme.palette.successBorder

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
        LogosText {
            Layout.fillWidth: true
            visible: root.running
            wrapMode: Text.WordWrap
            color: Theme.palette.textSecondary
            objectName: root.namePrefix + "Working"
            text: root.workText !== "" ? root.workText : (root.flow.steps || []).length > 1
                ? qsTr("This takes %1 transactions, one after the other. You can keep using the app.").arg(root.flow.steps.length)
                : qsTr("Waiting for the network to confirm it.")
        }
        LogosText {
            Layout.fillWidth: true
            objectName: root.namePrefix + "Slow"
            visible: root.running && root.flow.canStopWaiting === true
            wrapMode: Text.WordWrap
            color: Theme.palette.warning
            text: (root.clean(root.flow.blocks) === "0"
                    ? qsTr("The network is slow: it hasn't made a block since the transaction was sent.")
                    : qsTr("The network is slow: blocks have come since the transaction was sent, but it isn't in one yet."))
                + " " + qsTr("That is not a failure. The app keeps waiting, and won't send it again by itself.")
        }

        Repeater {
            model: root.flow.steps || []

            RowLayout {
                id: row
                required property var modelData
                required property int index

                Layout.fillWidth: true
                spacing: Theme.spacing.medium

                Item {
                    Layout.preferredWidth: 20
                    Layout.preferredHeight: 20
                    Layout.alignment: Qt.AlignTop

                    LogosSpinner {
                        anchors.fill: parent
                        visible: row.modelData.status === "pending" || row.modelData.status === "submitting"
                        running: visible
                    }
                    LogosText {
                        anchors.centerIn: parent
                        visible: row.modelData.status !== "pending" && row.modelData.status !== "submitting"
                        text: row.modelData.status === "done" ? "✓" : row.modelData.status === "unknown" || row.modelData.status === "failed" && root.unread ? "?"
                            : row.modelData.status === "failed" ? "✕" : String(row.index + 1)
                        color: row.modelData.status === "done" ? Theme.palette.success
                            : row.modelData.status === "unknown" || row.modelData.status === "failed" && root.unread ? Theme.palette.warning
                            : row.modelData.status === "failed" ? Theme.palette.error : Theme.palette.textTertiary
                        font.weight: Theme.typography.weightBold
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacing.tiny

                    LogosText {
                        Layout.fillWidth: true
                        text: root.stepTitleOf(row.modelData.name)
                        wrapMode: Text.WordWrap
                        color: row.modelData.status === "waiting" ? Theme.palette.textSecondary : Theme.palette.text
                    }
                    RowLayout {
                        visible: root.clean(row.modelData.transactionId) !== ""
                        spacing: Theme.spacing.tiny
                        LogosText {
                            // As wide as its text, and wrapped where the card is narrower.
                            Layout.fillWidth: true
                            Layout.maximumWidth: Math.ceil(implicitWidth)
                            wrapMode: Text.Wrap
                            objectName: root.namePrefix + "Transaction"
                            text: qsTr("Transaction %1").arg(root.shortId(row.modelData.transactionId))
                                + (row.modelData.feePaid ? qsTr(" · fee %1").arg(root.amountText(row.modelData.feePaid)) : "")
                            color: Theme.palette.textTertiary
                            font.pixelSize: Theme.typography.secondaryText
                        }
                        LogosCopyButton {
                            value: root.clean(row.modelData.transactionId)
                            Accessible.name: qsTr("Copy transaction ID")
                        }
                    }
                }
            }
        }

        LogosNotice {
            Layout.fillWidth: true
            objectName: root.namePrefix + "Error"
            // One notice says it: why it isn't confirmed is the more useful one.
            shown: root.failed || root.unknown && !(root.stuck !== "" && root.flow.error === "inclusion_timeout")
            severity: root.unknown || root.unread ? LogosNotice.Warning : LogosNotice.Error
            message: root.explain(root.flow.error, root.flow.reason)
                + (root.doneCount === 0 ? "" : " " + (root.failed && !root.unread && !root.maySendElsewhere
                    ? qsTr("The steps marked done are final. The others changed nothing.")
                    : qsTr("The steps marked done are final.")))
        }
        LogosNotice {
            Layout.fillWidth: true
            objectName: root.namePrefix + "Stuck"
            shown: root.stuck !== ""
            severity: LogosNotice.Warning
            message: root.stuck
        }
        LogosText {
            Layout.fillWidth: true
            objectName: root.namePrefix + "StopHint"
            visible: root.running && root.workText === "" || root.unknown
            wrapMode: Text.WordWrap
            color: Theme.palette.textSecondary
            text: root.running && root.flow.canStopWaiting !== true
                ? qsTr("A block can take minutes. Three minutes after it was sent, you can stop waiting for it.")
                : (root.flow.goesOn === true && root.unknown
                    ? qsTr("If it is confirmed within fifteen minutes of being sent, the app goes on with the next step.") + " "
                    : root.unknown && root.stepsLeft
                    ? qsTr("The next step isn't sent from here by itself. Another running copy of the app may still send it. Once this one is confirmed, look at the current state first, then go on from here if something is left.") + " "
                    : root.running && root.stepsLeft
                    ? qsTr("If this takes more than fifteen minutes, the app won't send the next step by itself.") + " " : "")
                + (root.flow.mayBeIncluded === true
                    ? qsTr("The account has moved on since it was sent, so it may have gone through already.") + " " + root.checkHint + " " : "")
                + (root.flow.canStopWaiting === true ? qsTr("You can stop waiting for it.")
                    + (root.stepsLeft ? " " + qsTr("The steps after it are then not sent.") : "")
                    : qsTr("Three minutes after it was sent you can stop waiting for it."))
                + " " + qsTr("It can still go through after that, and the app can't take it back.") + " " + root.blockedHint
                + (root.stuckText(root.clean(root.currentStep.name)) !== "" ? "" : " " + qsTr("If the network lost it, a new one goes through."))
        }

        LogosButtonRow {
            Layout.fillWidth: true
            visible: root.flow.canStopWaiting === true || !root.running && !root.unknown
            rightActions: [
                LogosButton {
                    objectName: root.namePrefix + "Resume"
                    visible: root.failed && root.resumeText !== ""
                    text: root.resumeText
                    variant: LogosButton.Variant.Primary
                    onClicked: root.resumeRequested()
                },
                LogosButton {
                    objectName: root.namePrefix + "Stop"
                    visible: root.flow.canStopWaiting === true
                    text: qsTr("Stop waiting")
                    onClicked: root.stopRequested()
                },
                LogosButton {
                    objectName: root.namePrefix + "Dismiss"
                    visible: !root.unknown && !root.running
                    text: qsTr("Dismiss")
                    onClicked: root.dismissed()
                }
            ]
        }
    }
}
