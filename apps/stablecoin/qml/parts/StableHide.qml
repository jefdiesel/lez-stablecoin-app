import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls
import Logos.Wallet

import "StableText.js" as T

// One balance of a public account, and the way to a private one: first what it takes, then
// the button that sends it.
ColumnLayout {
    id: root

    property string asset: ""
    property string ownerId: ""
    property string balance: ""
    property var backend: null
    property var runtime: null
    property bool blocked: false

    // Set while the person looks at what it takes.
    property var plan: null
    property bool working: false
    property string problem: ""

    signal started()

    visible: !T.isZero(balance)
    Layout.fillWidth: true
    spacing: Theme.spacing.small

    onBalanceChanged: { plan = null; problem = "" }
    // The row can become another account's. Nothing agreed or typed for the one before counts.
    onOwnerIdChanged: { plan = null; problem = ""; amount.clear() }

    function request() {
        const asked = { operation: "hide", ownerId: root.ownerId, assets: [root.asset], fromPrivate: true }
        if (root.asset === "native" && amount.amount !== "")
            asked.nativeAmount = amount.amount
        return asked
    }
    function ask() {
        root.problem = ""
        root.working = true
        const asked = root.ownerId + root.balance
        root.runtime.watch(root.backend.estimateFee(root.request()), function(result) {
            root.working = false
            if (asked !== root.ownerId + root.balance)
                return
            if (result.status === "ok")
                root.plan = result
            else
                root.problem = T.explain(result.error, result.shortBy)
        }, function() {
            root.working = false
            root.problem = T.explain("account_read_failed")
        })
    }
    function send() {
        root.problem = ""
        root.working = true
        const asked = Object.assign(root.request(), { agreedFee: T.priceOf(root.plan), earlier: (root.backend.earlierTransactions || []).length })
        root.runtime.watch(root.backend.startOperation(asked), function(result) {
            root.working = false
            root.plan = null
            if (result.status === "ok")
                root.started()
            else
                root.problem = T.explain(result.error, result.shortBy)
        }, function(error) {
            root.working = false
            root.problem = String(error)
        })
    }

    StableValue {
        label: T.assetName(root.asset)
        value: T.amount(root.balance)
        full: root.balance
    }
    StableAmountField {
        id: amount
        visible: root.asset === "native" && root.plan === null
        // What is being checked is what the next press sends.
        enabled: !root.working
        fieldName: "stableHideAmount"
        label: qsTr("How much to move")
        hint: qsTr("Leave it empty to move all of it. If no private account can pay the fee, the fee stays.")
        onAmountChanged: root.problem = ""
    }
    StableValue {
        objectName: "stableMoves"
        visible: root.plan !== null && T.clean(root.plan.moves) !== ""
        label: qsTr("Moves to a private account")
        value: root.plan ? T.amount(root.plan.moves) : ""
        full: root.plan ? T.clean(root.plan.moves) : ""
        strong: true
    }
    StablePrivateSteps {
        programsKnown: !root.backend || root.backend.protocol.programsKnown !== false
        Layout.fillWidth: true
        visible: root.plan !== null
        steps: root.plan ? root.plan.steps : []
        money: root.plan
        proofSeconds: root.backend ? root.backend.proofSeconds : 0
    }
    FeeReserveNotice {
        objectName: "stableHideReserve"
        Layout.fillWidth: true
        visible: root.asset === "native" && shown
        held: root.balance
        moves: root.plan ? T.clean(root.plan.moves) : ""
        // Otherwise a private account pays.
        fee: root.plan && T.isZero(root.plan.leaves) ? T.clean(root.plan.fees) : ""
    }
    LogosNotice {
        Layout.fillWidth: true
        objectName: "stableHideError"
        shown: root.problem !== ""
        severity: LogosNotice.Error
        message: root.problem
    }
    LogosButton {
        objectName: "stableHide_" + root.asset
        enabled: !root.blocked && !root.working && !amount.invalid
        variant: root.plan ? LogosButton.Variant.Primary : LogosButton.Variant.Secondary
        text: root.working ? qsTr("Checking…") : root.plan ? qsTr("Move it now") : qsTr("Move to private")
        onClicked: root.plan ? root.send() : root.ask()
    }
}
