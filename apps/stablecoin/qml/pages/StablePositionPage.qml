pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls
import Logos.Layouts

import "../parts"
import "../parts/StableText.js" as T

// One position: how it stands, what can be done, and where it is heading.
ColumnLayout {
    id: root

    // "phone", "tablet" or "desktop", of the window.
    property string windowClass: "desktop"
    spacing: Theme.spacing.large

    property var backend: null
    property var runtime: null
    property string ownerId: ""
    property var position: null
    property string operation: ""

    signal back()
    // Ask the page around this one to scroll there.
    signal reveal(Item item)
    signal explained(Item notice)
    signal toTop()

    readonly property string waitingCollateral: backend && backend.privateFunds.waiting ? T.clean(backend.privateFunds.waiting[ownerId]) : ""
    // Brought out for a repayment that didn't happen, on the public account made for it.
    readonly property string waitingCoins: backend && backend.privateFunds.waitingCoins ? T.clean(backend.privateFunds.waitingCoins[ownerId]) : ""
    readonly property var standing: position ? position.standing : ({})
    readonly property var actions: position ? position.actions : ({})
    // A transaction on its way, or one nobody knows the outcome of.
    readonly property bool busy: backend && (backend.flow.state === "running" || backend.flow.state === "unknown")
    // Its last transaction was applied, but the numbers here don't show it yet.
    readonly property bool behind: backend !== null && ownerId !== "" && backend.behindOwnerId === ownerId
    // Reading has gone on long enough. Say so, and stop standing in the way: every action
    // is checked against the chain again before it is sent.
    readonly property bool waiting: behind && backend.behindExpired !== true
    readonly property bool unread: backend !== null
        && (backend.positionsError !== "" || Array.from(backend.unreadAccounts).indexOf(ownerId) >= 0)
    // Missing from the list is not proof of a close. A confirmed close that a later read
    // agrees with is.
    readonly property bool closed: backend !== null && !behind && !unread && backend.flow.ownerId === ownerId
        && backend.flow.kind === "close" && backend.flow.state === "done"
    readonly property var refused: {
        const lines = []
        for (const name of ["deposit", "withdraw", "mint", "repay", "close"]) {
            const action = root.actions[name]
            if (!action || action.allowed !== false)
                continue
            const line = action.reason === "position_undercollateralized"
                ? qsTr("The ratio leaves nothing to mint or withdraw. Add collateral or repay some debt first.") : T.explain(action.reason)
            if (lines.indexOf(line) < 0)
                lines.push(line)
        }
        return lines
    }

    // `amount` is one the person asked for before. It stays theirs to change.
    function choose(name, amount) {
        operation = name
        if (amount !== undefined && !T.isZero(amount))
            panel.take(amount)
        if (name !== "")
            Qt.callLater(function() { root.reveal(actionCard) })
    }

    onPositionChanged: if (!position) operation = ""

    LogosButton {
        objectName: "stableBack"
        text: qsTr("All positions")
        onClicked: root.back()
    }

    LogosStateView {
        // The default icon is black and stays nearly invisible on the dark theme.
        iconSource: ""
        Layout.fillWidth: true
        Layout.preferredHeight: 260
        visible: root.position === null
        objectName: "stableNoPosition"
        kind: root.busy || root.waiting && !root.unread ? LogosStateView.Loading
            : root.unread ? LogosStateView.Error : LogosStateView.Empty
        title: root.busy ? qsTr("Waiting for the network")
             : root.unread ? qsTr("This position couldn't be read")
             : root.waiting ? qsTr("Waiting for the chain")
             : root.behind ? qsTr("The network doesn't show your last transaction")
             : root.closed ? qsTr("This position is closed") : qsTr("No position on this account")
        message: root.busy ? qsTr("The position appears here once its transaction is confirmed.")
               : root.unread ? qsTr("That says nothing about the position itself. The app keeps trying.")
               : root.waiting ? qsTr("The transaction is settled. The position is being read again.")
               : root.behind ? qsTr("It is settled, but every read since then is from before it. The app keeps trying.")
               : root.closed ? qsTr("Nothing is locked or owed any more.")
               : qsTr("This account holds no position. The app looks again every 30 seconds.")
    }

    LogosNotice {
        objectName: "stableOldNumbers"
        Layout.fillWidth: true
        shown: root.position !== null && (root.behind || root.unread)
        severity: LogosNotice.Warning
        title: root.waiting ? qsTr("These numbers are from before your last transaction") : qsTr("These numbers may be old")
        message: root.unread ? qsTr("The position couldn't be read just now. The app keeps trying.")
            : root.waiting ? qsTr("The position is being read again.")
            : qsTr("The app can't confirm that they include your last transaction. It keeps trying. Anything you do now is checked against the network first.")
    }

    // Collateral that reached the position's account and never got into the position.
    LogosNotice {
        objectName: "stableWaitingCollateral"
        Layout.fillWidth: true
        shown: root.position !== null && !root.busy && root.waitingCollateral !== ""
        severity: LogosNotice.Warning
        title: qsTr("%1 collateral is waiting on this position's account").arg(T.amount(root.waitingCollateral))
        message: qsTr("It isn't in the position. Add the same amount with Add collateral to use it, or move it back to a private account. Closing brings it back too.")
    }
    StableHide {
        visible: root.position !== null && !root.busy && root.waitingCollateral !== ""
        asset: "collateral"
        ownerId: root.ownerId
        balance: root.waitingCollateral
        backend: root.backend
        runtime: root.runtime
        blocked: root.busy
        onStarted: root.toTop()
    }

    LogosNotice {
        objectName: "stableWaitingCoins"
        Layout.fillWidth: true
        shown: root.position !== null && !root.busy && root.waitingCoins !== ""
        severity: LogosNotice.Warning
        title: qsTr("%1 stablecoins are waiting to repay this position").arg(T.amount(root.waitingCoins))
        message: qsTr("They are on a public account the app made for it. Repaying uses them first, or you can move them back to a private account.")
    }
    StableHide {
        visible: root.position !== null && !root.busy && root.waitingCoins !== ""
        asset: "stablecoin"
        ownerId: root.ownerId
        balance: root.waitingCoins
        backend: root.backend
        runtime: root.runtime
        blocked: root.busy
        onStarted: root.toTop()
    }

    GridLayout {
        Layout.fillWidth: true
        visible: root.position !== null
        columns: root.windowClass === "desktop" ? 2 : 1
        columnSpacing: Theme.spacing.large
        rowSpacing: Theme.spacing.large

        ColumnLayout {
            Layout.alignment: Qt.AlignTop
            Layout.fillWidth: true
            Layout.preferredWidth: 540
            spacing: Theme.spacing.large

            StableCard {
                objectName: "stablePositionCard"

                StableRiskMeter {
                    Layout.fillWidth: true
                    standing: root.standing
                }
                LogosNotice {
                    objectName: "stablePositionWarning"
                    Layout.fillWidth: true
                    shown: root.standing.status === "warning" || root.standing.status === "below_minimum"
                    severity: root.standing.status === "below_minimum" ? LogosNotice.Error : LogosNotice.Warning
                    title: root.standing.status === "below_minimum" ? qsTr("Below the minimum") : qsTr("Close to the minimum")
                    message: root.standing.status === "below_minimum"
                        ? qsTr("You can't mint or withdraw. Add collateral or repay to bring it back.") + " " + (root.backend && root.backend.protocol.liquidation
                            ? qsTr("Below %1 it can be liquidated, and then loses all its collateral.").arg(T.percent(root.backend.protocol.liquidation.ratioPercent))
                            : qsTr("Once the protocol gets liquidation, a position like this can lose its collateral."))
                        : qsTr("Add collateral or repay some debt to get more room. It keeps moving toward the minimum while the fee is charged or the redemption price rises.")
                }
                StableValue {
                    objectName: "stableCollateral"
                    label: qsTr("Collateral locked")
                    value: T.amount(root.standing.collateralAmount)
                    full: T.clean(root.standing.collateralAmount)
                }
                StableValue {
                    objectName: "stableDebt"
                    label: qsTr("Debt, fee included")
                    value: T.group(root.standing.debtText)
                    full: T.clean(root.standing.debtText)
                }
                StableValue {
                    objectName: "stablePayoff"
                    visible: root.standing.status !== "no_debt"
                    label: qsTr("To clear it now, in whole units")
                    value: T.owed(root.standing.debtAmount)
                    full: T.clean(root.standing.debtAmount)
                }
                StableValue {
                    visible: root.standing.status !== "no_debt"
                    label: qsTr("Redemption price now")
                    value: T.group(root.standing.redemptionPriceText)
                    full: T.clean(root.standing.redemptionPriceText)
                }
                StableValue {
                    visible: root.standing.status !== "no_debt"
                    label: qsTr("Reaches the minimum at")
                    value: T.group(root.standing.redemptionPriceAtMinimumText)
                    full: T.clean(root.standing.redemptionPriceAtMinimumText)
                }
                StableValue {
                    visible: root.standing.status !== "no_debt" && root.standing.status !== "below_minimum"
                    label: qsTr("Rise that would take")
                    value: T.percent(root.standing.redemptionPriceRisePercent)
                }
                StableValue {
                    label: qsTr("Position account (public)")
                    value: root.position ? T.shortId(root.position.ownerId) : ""
                    full: root.position ? T.clean(root.position.ownerId) : ""
                }
                LogosText {
                    Layout.fillWidth: true
                    text: root.position ? qsTr("As of %1").arg(root.position.snapshot.text) : ""
                    color: Theme.palette.textTertiary
                    font.pixelSize: Theme.typography.secondaryText
                }
            }

            Item {
                id: actionCard
                Layout.fillWidth: true
                implicitHeight: root.operation === "" ? choices.implicitHeight : panel.implicitHeight

                StableCard {
                    id: choices
                    width: parent.width
                    visible: root.operation === ""
                    title: qsTr("Change this position")

                    Flow {
                        Layout.fillWidth: true
                        spacing: Theme.spacing.small

                        Repeater {
                            model: ["deposit", "repay", "mint", "withdraw", "close"]
                            LogosButton {
                                required property string modelData
                                objectName: "stableAction_" + modelData
                                text: T.operationTitle(modelData)
                                enabled: !root.busy && !root.waiting && root.actions[modelData] !== undefined && root.actions[modelData].allowed === true
                                onClicked: root.choose(modelData)
                            }
                        }
                    }
                    Repeater {
                        model: root.refused
                        LogosText {
                            required property string modelData
                            objectName: "stableRefusal"
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            text: modelData
                            color: Theme.palette.textSecondary
                            font.pixelSize: Theme.typography.secondaryText
                        }
                    }
                }
                StableOperationPanel {
                    id: panel
                    width: parent.width
                    visible: root.operation !== ""
                    operation: root.operation
                    position: root.position || ({})
                    backend: root.backend
                    runtime: root.runtime
                    onCanceled: root.operation = ""
                    onExplained: function(notice) { root.explained(notice) }
                    onStarted: {
                        root.operation = ""
                        root.toTop()
                    }
                }
            }
        }

        StableProjection {
            objectName: "stableProjection"
            Layout.alignment: Qt.AlignTop
            Layout.preferredWidth: 540
            backend: root.backend
            runtime: root.runtime
            ownerId: root.position ? T.clean(root.position.ownerId) : ""
            revision: [root.standing.collateralAmount, root.standing.normalizedDebtAmount,
                root.backend ? root.backend.protocol.revision : ""].map(T.clean).join("/")
        }
    }
}
