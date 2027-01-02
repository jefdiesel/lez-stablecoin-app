pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls

import "StableText.js" as T

// What the private way sends, before anything is sent: each transaction, how long this device
// works on it, and what anybody can read in it afterwards.
ColumnLayout {
    id: root

    // [{ name, proof }] from estimateFee.
    property var steps: []
    // The answer of estimateFee: what leaves private accounts of the network's token, how much of
    // it is fees, and what stays with the position.
    property var money: null
    // Of the last proof on this device; 0 before the first.
    property int proofSeconds: 0
    // False: this version holds no image of the stablecoin's or the token's program.
    property bool programsKnown: true

    readonly property int proofs: {
        let count = 0
        for (const step of root.steps || [])
            if (step.proof) ++count
        return count
    }

    // The network's own token moves without a program of anybody's.
    readonly property bool runsPrograms: (root.steps || []).some(function(step) {
        return step.proof === true && step.name !== "fund" && step.name !== "refund"
    })
    readonly property bool closing: (root.steps || []).some(function(step) { return step.name === "close" || step.name === "sweep" })

    spacing: Theme.spacing.medium

    LogosText {
        Layout.fillWidth: true
        objectName: "stablePrivateTime"
        wrapMode: Text.WordWrap
        font.weight: Theme.typography.weightBold
        text: root.proofs === 0
            ? T.plural(root.steps.length, qsTr("%1 transaction.").arg(root.steps.length), qsTr("%1 transactions, one after the other.").arg(root.steps.length))
            : root.steps.length === 1 ? qsTr("1 transaction. This computer has to prove it: %1, plus the block.").arg(T.proofTime(1, root.proofSeconds))
            : qsTr("%1 transactions. This computer has to prove %2 of them: %3 in all, plus the blocks.")
                .arg(root.steps.length).arg(root.proofs).arg(T.proofTime(root.proofs, root.proofSeconds))
    }
    LogosText {
        Layout.fillWidth: true
        objectName: "stablePrivateMemory"
        visible: root.proofs > 0
        wrapMode: Text.WordWrap
        color: Theme.palette.textSecondary
        text: qsTr("While it proves, Basecamp can need about 10 GB of memory. Close other big programs first.")
    }
    readonly property bool funds: root.money !== null && !T.isZero(root.money.setAside)
    readonly property bool stays: root.money !== null && !T.isZero(root.money.stays)

    LogosText {
        Layout.fillWidth: true
        visible: root.money !== null
        text: qsTr("The network's own token")
        font.weight: Theme.typography.weightBold
        wrapMode: Text.WordWrap
    }
    StableValue {
        objectName: "stableMoneyLeaves"
        visible: root.money !== null && !T.isZero(root.money.leaves)
        label: qsTr("Leaves your private accounts, about")
        value: root.money ? T.owed(root.money.leaves) : ""
        full: root.money ? T.clean(root.money.leaves) : ""
        strong: true
    }
    StableValue {
        objectName: "stableMoneyFees"
        visible: root.money !== null && T.clean(root.money.fees) !== ""
        label: root.steps.length === 1 ? qsTr("Network fee, about") : qsTr("Network fees of all %1 transactions, about").arg(root.steps.length)
        value: root.money ? T.owed(root.money.fees) : ""
        full: root.money ? T.clean(root.money.fees) : ""
    }
    StableValue {
        objectName: "stableMoneyMost"
        visible: root.money !== null && T.clean(root.money.most) !== ""
        // No limit can be signed for an account that isn't to be named. It is compared right before.
        label: root.proofs > 0 ? qsTr("At most, unless the network's price jumps during a proof") : qsTr("At most")
        value: root.money ? T.owed(root.money.most) : ""
        full: root.money ? T.clean(root.money.most) : ""
    }
    StableValue {
        objectName: "stableMoneyStays"
        visible: root.stays
        label: root.closing ? qsTr("Stays on the position's public account, about") : qsTr("Stays with the position for later fees, about")
        value: root.money ? T.amount(root.money.stays) : ""
        full: root.money ? T.clean(root.money.stays) : ""
    }
    LogosText {
        Layout.fillWidth: true
        visible: root.stays || root.funds
        objectName: "stableMoneyBack"
        wrapMode: Text.WordWrap
        color: Theme.palette.textSecondary
        text: qsTr("The position pays its fees from its own account. What is left there comes back to a private account when you close the position, less the fee for moving it. If no private account can pay that fee, the rest stays on the position's public account.")
    }

    LogosNotice {
        objectName: "stableUnknownPrograms"
        Layout.fillWidth: true
        shown: !root.programsKnown && root.runsPrograms
        severity: LogosNotice.Error
        title: qsTr("This app doesn't know these programs")
        message: qsTr("Your computer runs the stablecoin's programs to make the proof. This version has nothing to compare them with, so it doesn't run them. Only the network's own token can move to private here.")
    }

    Repeater {
        model: root.steps
        ColumnLayout {
            id: row
            required property var modelData
            required property int index
            Layout.fillWidth: true
            spacing: Theme.spacing.tiny

            LogosText {
                Layout.fillWidth: true
                objectName: "stablePrivateStep"
                wrapMode: Text.WordWrap
                text: (row.index + 1) + ".  " + T.stepTitle(row.modelData.name)
            }
            LogosText {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: Theme.palette.textSecondary
                font.pixelSize: Theme.typography.secondaryText
                text: T.becomesPublic(row.modelData.name)
            }
        }
    }
}
