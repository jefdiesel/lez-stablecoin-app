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
    // What the position's account is given for fees, or empty.
    property string setAside: ""
    // Of the last proof on this device; 0 before the first.
    property int proofSeconds: 0

    readonly property int proofs: {
        let count = 0
        for (const step of root.steps || [])
            if (step.proof) ++count
        return count
    }

    spacing: Theme.spacing.medium

    LogosText {
        Layout.fillWidth: true
        objectName: "stablePrivateTime"
        wrapMode: Text.WordWrap
        font.weight: Theme.typography.weightBold
        text: root.proofs === 0
            ? T.plural(root.steps.length, qsTr("%1 transaction.").arg(root.steps.length), qsTr("%1 transactions, one after the other.").arg(root.steps.length))
            : qsTr("%1 transactions. This computer has to prove %2 of them: %3 in all, plus the blocks.")
                .arg(root.steps.length).arg(root.proofs).arg(T.proofTime(root.proofs, root.proofSeconds))
    }
    LogosText {
        Layout.fillWidth: true
        visible: root.setAside !== ""
        objectName: "stablePrivateSetAside"
        wrapMode: Text.WordWrap
        color: Theme.palette.textSecondary
        text: qsTr("%1 of the network's token goes to the position's account to pay its fees, now and later. Closing sends what is left back to you. A last small part stays if no private account can pay that fee.").arg(T.amount(root.setAside))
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
