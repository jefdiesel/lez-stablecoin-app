pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls
import Logos.Layouts

import "StableText.js" as T

// What became of this wallet's own positions that were liquidated. Every number is from the
// auction on the chain, through liquidation_module. What can't be known is said in words.
ColumnLayout {
    id: root

    property var backend: null
    property var runtime: null
    property bool blocked: false

    signal started()

    readonly property var found: backend && backend.liquidations ? backend.liquidations : ({})
    readonly property string reading: T.clean(found.state)
    readonly property bool whole: reading === "ready" && found.coverage === "complete"
    readonly property var rows: {
        const rank = ["claimable", "open", "finished"]
        return Array.from(root.found.rows || []).sort(function(a, b) {
            return rank.indexOf(a.status) - rank.indexOf(b.status) || Number(b.openedAt) - Number(a.openedAt)
        })
    }
    readonly property string line: {
        switch (root.reading) {
        case "missing": return qsTr("Liquidated positions aren't shown: the Liquidations app isn't installed.")
        case "never": return qsTr("This stablecoin takes no liquidations, so none of your positions was liquidated.")
        case "none": return qsTr("Liquidated positions aren't shown: the Liquidations app on this device isn't set to this stablecoin.")
        case "failed": return root.rows.length > 0 ? qsTr("The liquidations couldn't be read just now, so these may be old. The app keeps trying.")
            : qsTr("Liquidated positions couldn't be read just now. The app keeps trying.")
        case "ready": break
        default: return ""
        }
        if (root.whole)
            return root.rows.length > 0 ? "" : qsTr("None of your positions was liquidated, up to block %1.").arg(T.clean(root.found.lastBlock))
        if (root.found.looking === true)
            return qsTr("Looking for liquidations of your positions: block %1 of %2.").arg(T.clean(root.found.scannedTo)).arg(T.clean(root.found.lastBlock))
        if (root.found.coverage === "node_behind")
            return qsTr("The network's answer is from before blocks already read, so a liquidation may be missing here. The app keeps trying.")
        return root.rows.length > 0 ? qsTr("Not all blocks were looked at yet, so another liquidation may be missing here.")
            : qsTr("No liquidation of your positions found so far, but not all blocks were looked at yet.")
    }

    visible: line !== "" || rows.length > 0
    spacing: Theme.spacing.medium

    LogosText {
        Layout.fillWidth: true
        visible: root.rows.length > 0
        text: qsTr("Liquidated positions")
        font.pixelSize: Theme.typography.panelTitleText
        font.weight: Theme.typography.weightBold
        wrapMode: Text.WordWrap
    }

    Repeater {
        // By place: the rows are made again on every read, and a claim being looked at must stay.
        model: root.rows.length
        StableCard {
            id: card
            required property int index
            readonly property var row: root.rows[index] || ({})
            readonly property string owner: T.clean(row.positionId)
            property var plan: null
            property bool working: false
            property string problem: ""
            property var unsure: []

            objectName: "stableLiquidated"
            title: row.status === "claimable" ? qsTr("Collateral to claim")
                : row.status === "open" ? qsTr("Its collateral is being sold") : qsTr("Liquidated")

            readonly property bool funded: plan !== null && plan.steps !== undefined && plan.steps.length > 1
            readonly property string key: owner + "/" + T.clean(row.auctionId) + "/" + T.clean(row.status)
            onKeyChanged: { plan = null; problem = ""; working = false; unsure = [] }

            function ask() {
                const key = card.key
                card.problem = ""
                card.working = true
                root.runtime.watch(root.backend.previewClaim({ ownerId: card.owner, auctionId: T.clean(card.row.auctionId) }), function(result) {
                    if (key !== card.key)
                        return
                    card.working = false
                    if (result.status === "ok")
                        card.plan = result
                    else
                        card.problem = T.explain(result.error, result.reason)
                }, function() {
                    if (key !== card.key)
                        return
                    card.working = false
                    card.problem = T.explain("account_read_failed")
                })
            }
            function send(known) {
                const key = card.key
                card.unsure = []
                card.problem = ""
                card.working = true
                root.runtime.watch(root.backend.startOperation({ operation: "claim", ownerId: card.owner,
                    auctionId: T.clean(card.row.auctionId), toId: T.clean(card.plan.toId), userCollateralHoldingId: T.clean(card.plan.toId),
                    collateralAmount: T.clean(card.plan.collateral), payerId: T.clean(card.plan.payerId), agreedFee: T.priceOf(card.plan), knownPublic: known,
                    earlier: (root.backend.earlierTransactions || []).length }), function(result) {
                    if (result.status === "ok")
                        root.started()
                    if (key !== card.key)
                        return
                    card.working = false
                    const unsure = result.error === "may_be_private" ? Array.from(result.accounts) : []
                    if (unsure.length === 0)
                        card.plan = null
                    card.unsure = unsure
                    if (result.status !== "ok")
                        card.problem = T.explain(result.error, unsure.length > 0 ? unsure : result.reason)
                }, function(error) {
                    if (key !== card.key)
                        return
                    card.working = false
                    card.problem = String(error)
                })
            }

            StableValue {
                label: qsTr("Account")
                value: T.shortId(card.owner)
                full: card.owner
            }
            StableValue {
                objectName: "stableLiquidatedAt"
                label: qsTr("Liquidated")
                value: T.moment(card.row.openedAt)
            }
            StableValue {
                objectName: "stableSeized"
                label: qsTr("Collateral taken")
                value: T.fromChain(card.row.collateralSeized)
                full: T.clean(card.row.collateralSeized)
            }
            StableValue {
                objectName: "stableCleared"
                label: qsTr("Debt cleared")
                value: T.fromChain(card.row.debtToCover)
                full: T.clean(card.row.debtToCover)
            }
            StableValue {
                objectName: "stablePenalty"
                label: qsTr("Penalty: collateral paid to the liquidator")
                value: T.fromChain(card.row.reward)
                full: T.clean(card.row.reward)
            }
            StableValue {
                objectName: "stableSold"
                label: card.row.status === "open" ? qsTr("Collateral sold so far") : qsTr("Collateral sold to cover the debt")
                value: T.fromChain(card.row.collateralSold)
                full: T.clean(card.row.collateralSold)
            }
            StableValue {
                objectName: "stableReturned"
                strong: card.row.status === "claimable"
                label: card.row.status === "claimable" ? qsTr("Yours to claim")
                    : card.row.status === "open" ? qsTr("Not sold yet") : qsTr("Claimed back")
                value: T.fromChain(card.row.status === "finished" ? card.row.collateralClaimed : card.row.collateralLeft)
                full: T.clean(card.row.status === "finished" ? card.row.collateralClaimed : card.row.collateralLeft)
            }
            LogosText {
                objectName: "stableLiquidatedNote"
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: Theme.palette.textSecondary
                font.pixelSize: Theme.typography.secondaryText
                text: (card.row.status === "open" ? qsTr("You can claim what is left once the debt is covered. It can be nothing.") + " " : "")
                    + qsTr("Buyers also get a discount that grows with time. What it cost you isn't on the chain.")
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: card.plan !== null
                spacing: Theme.spacing.small
                StableValue {
                    label: qsTr("Goes to")
                    value: card.plan ? T.shortId(card.plan.toId) : ""
                    full: card.plan ? T.clean(card.plan.toId) : ""
                }
                StableValue {
                    objectName: "stableClaimPayer"
                    visible: !card.funded && full !== ""
                    label: qsTr("Fee paid by")
                    value: card.plan ? T.shortId(card.plan.payerId) : ""
                    full: card.plan ? T.clean(card.plan.payerId) : ""
                }
                StablePrivateSteps {
                    objectName: "stableClaimSteps"
                    Layout.fillWidth: true
                    visible: card.funded
                    steps: card.funded ? card.plan.steps : []
                    money: card.funded ? card.plan : null
                    proofSeconds: root.backend ? root.backend.proofSeconds : 0
                    programsKnown: !root.backend || root.backend.protocol.programsKnown !== false
                }
                StableValue {
                    visible: !card.funded
                    objectName: "stableClaimFee"
                    label: qsTr("Network fee, about")
                    value: card.plan ? T.owed(card.plan.estimatedFee) : ""
                    full: card.plan ? T.clean(card.plan.estimatedFee) : ""
                }
                StableValue {
                    visible: !card.funded
                    objectName: "stableClaimMost"
                    label: qsTr("Network fee at most")
                    value: card.plan ? T.owed(card.plan.most) : ""
                    full: card.plan ? T.clean(card.plan.most) : ""
                }
                LogosText {
                    objectName: "stableClaimPublic"
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: Theme.palette.textSecondary
                    text: (card.funded ? qsTr("This account can't pay the fee, so a private account gives it some first. What is left stays there until you move it on the Privacy page.")
                        : qsTr("One transaction without a proof. It usually takes a block or two.")) + " "
                        + (card.plan && card.plan.ownAccount === true
                        ? qsTr("Public: the amount, and that it goes to the position's own account. From the position's page you can then move it to a private account.")
                        : qsTr("Public: the position's account, the amount, the account it goes to and the one that pays the fee."))
                }
            }
            LogosNotice {
                objectName: "stableClaimError"
                Layout.fillWidth: true
                shown: card.problem !== ""
                severity: LogosNotice.Error
                message: card.problem
            }
            LogosButton {
                objectName: "stableClaimUseAnyway"
                visible: card.unsure.length > 0 && card.plan !== null
                enabled: !root.blocked && !card.working
                text: qsTr("Use them in public")
                onClicked: card.send(card.unsure)
            }
            LogosButtonRow {
                Layout.fillWidth: true
                visible: card.row.status === "claimable"
                leftActions: [
                    LogosButton {
                        objectName: "stableClaimCancel"
                        visible: card.plan !== null
                        text: qsTr("Cancel")
                        enabled: !card.working
                        onClicked: card.plan = null
                    }
                ]
                rightActions: [
                    LogosButton {
                        objectName: "stableClaim"
                        variant: LogosButton.Variant.Primary
                        enabled: !root.blocked && !card.working
                        text: card.working ? qsTr("Checking…") : card.plan !== null ? qsTr("Claim %1").arg(T.amount(card.plan.collateral)) : qsTr("Claim")
                        onClicked: card.plan !== null ? card.send([]) : card.ask()
                    }
                ]
            }
        }
    }

    LogosText {
        objectName: "stableLiquidationsLine"
        Layout.fillWidth: true
        visible: root.line !== ""
        text: root.line
        wrapMode: Text.WordWrap
        color: Theme.palette.textSecondary
        font.pixelSize: Theme.typography.secondaryText
    }
    LogosText {
        objectName: "stableLookStopped"
        Layout.fillWidth: true
        visible: root.found.error === "look_stopped"
        text: qsTr("It stopped because the network didn't answer. It goes on from there.")
        wrapMode: Text.WordWrap
        color: Theme.palette.textSecondary
        font.pixelSize: Theme.typography.secondaryText
    }
    LogosButton {
        objectName: "stableLook"
        visible: root.reading === "ready" && !root.whole && root.found.coverage !== "node_behind"
        text: root.found.looking === true ? qsTr("Stop") : qsTr("Look through all blocks")
        onClicked: root.runtime.watch(root.backend.lookForLiquidations(root.found.looking !== true), function() {}, function() {})
    }
    LogosText {
        Layout.fillWidth: true
        visible: root.reading === "ready" && !root.whole && root.found.looking !== true && root.found.coverage !== "node_behind"
        text: qsTr("The first time, that downloads the whole chain since the start block the Liquidations app is set to. It can be stopped and goes on from there.")
        wrapMode: Text.WordWrap
        color: Theme.palette.textTertiary
        font.pixelSize: Theme.typography.secondaryText
    }
}
