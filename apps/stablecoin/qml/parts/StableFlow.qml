pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls

import "StableText.js" as T

// The progress of one action, transaction by transaction.
StableCard {
    id: root

    property var flow: ({})
    signal dismissed()
    signal resumeRequested()
    signal stopRequested()

    readonly property string state_: T.clean(flow.state)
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

    readonly property bool stepsLeft: Number(flow.current || 0) + 1 < (flow.steps || []).length

    objectName: "stableFlow"
    visible: state_ !== ""
    title: running ? T.operationTitle(flow.kind)
        : unknown ? qsTr("%1: not confirmed").arg(T.operationTitle(flow.kind))
        : unread ? qsTr("%1: check the position").arg(T.operationTitle(flow.kind))
        : failed ? qsTr("%1: not finished").arg(T.operationTitle(flow.kind))
        : qsTr("%1: done").arg(T.operationTitle(flow.kind))
    border.color: unknown || unread ? Theme.palette.warning : failed ? Theme.palette.errorBorder : running ? Theme.palette.border : Theme.palette.successBorder

    LogosText {
        Layout.fillWidth: true
        visible: root.running
        wrapMode: Text.WordWrap
        color: Theme.palette.textSecondary
        text: (root.flow.steps || []).length > 1
            ? qsTr("This takes %1 transactions, one after the other. You can keep using the app.").arg(root.flow.steps.length)
            : qsTr("Waiting for the network to confirm it.")
    }
    LogosText {
        Layout.fillWidth: true
        objectName: "stableFlowSlow"
        visible: root.running && root.flow.canStopWaiting === true
        wrapMode: Text.WordWrap
        color: Theme.palette.warning
        text: (T.clean(root.flow.blocks) === "0"
                ? qsTr("The network is slow: it hasn't made a block since the transaction was sent.")
                : qsTr("The network is slow: blocks have come since the transaction was sent, but it isn't in one yet."))
            + " " + qsTr("That is not a failure. The app keeps waiting and never sends it twice.")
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
                    text: T.stepTitle(row.modelData.name)
                    wrapMode: Text.WordWrap
                    color: row.modelData.status === "waiting" ? Theme.palette.textSecondary : Theme.palette.text
                }
                RowLayout {
                    visible: T.clean(row.modelData.transactionId) !== ""
                    spacing: Theme.spacing.tiny
                    LogosText {
                        // As wide as its text, and wrapped where the card is narrower.
                        Layout.fillWidth: true
                        Layout.maximumWidth: Math.ceil(implicitWidth)
                        wrapMode: Text.Wrap
                        objectName: "stableFlowTransaction"
                        text: qsTr("Transaction %1").arg(T.shortId(row.modelData.transactionId))
                            + (row.modelData.feePaid ? qsTr(" · fee %1").arg(T.owed(row.modelData.feePaid)) : "")
                        color: Theme.palette.textTertiary
                        font.pixelSize: Theme.typography.secondaryText
                    }
                    LogosCopyButton {
                        value: T.clean(row.modelData.transactionId)
                        Accessible.name: qsTr("Copy transaction ID")
                    }
                }
            }
        }
    }

    LogosNotice {
        Layout.fillWidth: true
        objectName: "stableFlowError"
        shown: root.failed || root.unknown
        severity: root.unknown || root.unread ? LogosNotice.Warning : LogosNotice.Error
        message: T.explain(root.flow.error, root.flow.reason)
            + (root.doneCount === 0 ? "" : " " + (root.failed && !root.unread
                ? qsTr("The steps marked done are final. The others changed nothing.")
                : qsTr("The steps marked done are final.")))
    }
    LogosText {
        Layout.fillWidth: true
        objectName: "stableFlowStopHint"
        visible: root.running || root.unknown
        wrapMode: Text.WordWrap
        color: Theme.palette.textSecondary
        text: root.running && root.flow.canStopWaiting !== true
            ? qsTr("A block can take minutes. Three minutes after it was sent, you can stop waiting for it.")
            : (root.flow.goesOn === true && root.unknown
                ? qsTr("If it is confirmed within fifteen minutes of being sent, the app goes on with the next step.") + " "
                : root.unknown && root.stepsLeft
                ? qsTr("The app doesn't send the next step by itself any more. Once this one is confirmed, you can go on from here.") + " "
                : root.running && root.stepsLeft
                ? qsTr("If this takes more than fifteen minutes, the app won't send the next step by itself.") + " " : "")
            + (root.flow.mayBeIncluded === true
                ? qsTr("The account has moved on since it was sent, so it may have gone through already. Compare the position's numbers.") + " " : "")
            + (root.flow.canStopWaiting === true ? qsTr("You can stop waiting for it.")
                + (root.stepsLeft ? " " + qsTr("The steps after it are then not sent.") : "")
                : qsTr("Three minutes after it was sent you can stop waiting for it."))
            + " " + qsTr("It can still go through after that, and the app can't take it back. While it waits, the network refuses another transaction from the same position or fee payer, adding collateral included. If the network lost it, a new one goes through.")
    }

    LogosButtonRow {
        Layout.fillWidth: true
        visible: root.flow.canStopWaiting === true || !root.running && !root.unknown
        rightActions: [
            LogosButton {
                objectName: "stableFlowResume"
                visible: root.failed && root.flow.kind === "close"
                text: qsTr("Finish closing")
                variant: LogosButton.Variant.Primary
                onClicked: root.resumeRequested()
            },
            LogosButton {
                objectName: "stableFlowStop"
                visible: root.flow.canStopWaiting === true
                text: qsTr("Stop waiting")
                onClicked: root.stopRequested()
            },
            LogosButton {
                objectName: "stableFlowDismiss"
                visible: !root.unknown && !root.running
                text: qsTr("Dismiss")
                onClicked: root.dismissed()
            }
        ]
    }
}
