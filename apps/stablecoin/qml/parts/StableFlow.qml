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

    readonly property string state_: T.clean(flow.state)
    readonly property bool running: state_ === "running"
    readonly property bool failed: state_ === "failed"
    readonly property int doneCount: {
        let count = 0
        for (const step of root.flow.steps || [])
            if (step.status === "done") ++count
        return count
    }

    objectName: "stableFlow"
    visible: state_ !== ""
    title: running ? T.operationTitle(flow.kind)
        : failed ? qsTr("%1: not finished").arg(T.operationTitle(flow.kind))
        : qsTr("%1: done").arg(T.operationTitle(flow.kind))
    border.color: failed ? Theme.palette.errorBorder : running ? Theme.palette.border : Theme.palette.successBorder

    LogosText {
        Layout.fillWidth: true
        visible: root.running
        wrapMode: Text.WordWrap
        color: Theme.palette.textSecondary
        text: (root.flow.steps || []).length > 1
            ? qsTr("This takes %1 transactions, one after the other. You can keep using the app.").arg(root.flow.steps.length)
            : qsTr("Waiting for the network to confirm it.")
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
                    text: row.modelData.status === "done" ? "✓" : row.modelData.status === "failed" ? "✕" : String(row.index + 1)
                    color: row.modelData.status === "done" ? Theme.palette.success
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
                        text: qsTr("Transaction %1").arg(T.shortId(row.modelData.transactionId))
                            + (row.modelData.feePaid ? qsTr(" · fee %1").arg(T.amount(row.modelData.feePaid)) : "")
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
        shown: root.failed
        severity: LogosNotice.Error
        message: T.explain(root.flow.error, root.flow.reason)
            + (root.doneCount > 0 ? " " + qsTr("The steps marked done are final. Nothing after them happened.") : "")
    }

    LogosButtonRow {
        Layout.fillWidth: true
        visible: !root.running
        rightActions: [
            LogosButton {
                objectName: "stableFlowResume"
                visible: root.failed && root.flow.kind === "close"
                text: qsTr("Finish closing")
                variant: LogosButton.Variant.Primary
                onClicked: root.resumeRequested()
            },
            LogosButton {
                objectName: "stableFlowDismiss"
                text: qsTr("Dismiss")
                onClicked: root.dismissed()
            }
        ]
    }
}
