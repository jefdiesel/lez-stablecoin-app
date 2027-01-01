import QtQuick

import Stablecoin.Operation

import "StableText.js" as T

// The progress of one action, in this app's words. The card itself is shared:
// apps/shared/operation/qml/OperationProgress.qml.
StableProgress {
    // Whether the position is one that is paid for from private accounts.
    property bool privatePosition: false

    namePrefix: "stableFlow"
    titleOf: T.operationTitle
    stepTitleOf: T.stepTitle
    explain: function(error, reason) {
        return flow.untouched === true && (error === "restored" || error === "submission_unknown")
            ? T.explain("untouched") : T.explain(error, reason)
    }
    amountText: T.owed
    checkHint: qsTr("Compare the position's numbers.")
    unreadTitle: qsTr("%1: check the position")
    blockedHint: qsTr("While it waits, the network refuses another transaction from the same position or fee payer, adding collateral included.")
    stuckText: function(name) { return T.isPrivateStep(name, privatePosition) ? T.stuckPrivately() : "" }
    resumeText: flow.kind === "close" ? qsTr("Finish closing") : ""
}
