import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls
import Logos.Layouts

import "StableText.js" as T

// One operation on one position: the amount, what it changes, and the button.
StableCard {
    id: root

    property string operation: ""
    property var position: ({})
    property var backend: null
    property var runtime: null

    signal canceled()
    signal started()

    readonly property bool usesCollateral: operation === "deposit" || operation === "withdraw"
    readonly property bool closing: operation === "close"
    readonly property var standing: position.standing || ({})
    readonly property var collateralHolding: backend && backend.collateralHoldings.length > 0 ? backend.collateralHoldings[0] : null
    readonly property var stablecoinHolding: backend && backend.stablecoinHoldings.length > 0 ? backend.stablecoinHoldings[0] : null
    readonly property bool owes: !T.isZero(standing.normalizedDebtAmount)
    readonly property bool busy: backend && backend.flow.state === "running"
    property string startError: ""

    readonly property string blocker: {
        if ((operation === "deposit" || operation === "withdraw" || (closing && !T.isZero(standing.collateralAmount))) && !collateralHolding)
            return qsTr("This wallet has no account that holds the collateral token, so there is nowhere to move it from or to.")
        if ((operation === "repay" || (closing && owes)) && !stablecoinHolding)
            return qsTr("This wallet has no account that holds this stablecoin, so there is nothing to repay with.")
        return ""
    }

    readonly property var limits: operation === "withdraw" ? position.withdraw
        : operation === "mint" ? position.mint
        : operation === "repay" ? position.repay : null

    readonly property string hint: {
        switch (operation) {
        case "deposit": return qsTr("You have %1 in this wallet.").arg(collateralHolding ? T.amount(collateralHolding.balance) : "0")
        case "withdraw":
        case "mint":
            if (!limits) return ""
            return (T.isZero(limits.withMargin)
                    ? qsTr("Any amount leaves less than your warning margin of %1 points.").arg(T.group(limits.marginPercent))
                    : qsTr("Suggest fills in %1, which keeps your warning margin of %2 points.").arg(T.amount(limits.withMargin)).arg(T.group(limits.marginPercent)))
                + " " + qsTr("The limit is %1. At the limit the fee alone soon takes the position below the minimum.").arg(T.amount(limits.suggested))
        case "repay": return limits ? qsTr("You owe %1 now and have %2. All adds a little for the fee of the next %3; only what you owe is taken.").arg(T.amount(limits.full)).arg(stablecoinHolding ? T.amount(stablecoinHolding.balance) : "0").arg(limits.allowanceText) : ""
        }
        return ""
    }

    // Built from the inputs only, so a refresh in the background doesn't clear a preview.
    readonly property string requestKey: {
        if (operation === "" || blocker !== "" || !position.ownerId)
            return ""
        const amount = closing ? (owes ? position.repay.fullWithAllowance : "") : field.amount
        if (closing ? !owes : (amount === "" || T.isZero(amount)))
            return ""
        const request = { operation: operation, ownerId: position.ownerId }
        if (closing || operation === "repay" || operation === "mint")
            request.stablecoinAmount = closing ? "" : amount
        else
            request.collateralAmount = amount
        if ((usesCollateral || closing) && collateralHolding)
            request.userCollateralHoldingId = collateralHolding.id
        if (!usesCollateral && stablecoinHolding)
            request.userStablecoinHoldingId = stablecoinHolding.id
        return JSON.stringify(request)
    }

    function requestFor(key) {
        if (key === "")
            return null
        const request = JSON.parse(key)
        // Closing is shown as its first step, the full repayment.
        if (root.closing)
            request.preview = { operation: "repay", ownerId: request.ownerId,
                stablecoinAmount: root.position.repay.fullWithAllowance,
                userStablecoinHoldingId: request.userStablecoinHoldingId }
        return request
    }

    function submit() {
        const request = root.closing
            ? { operation: "close", ownerId: root.position.ownerId,
                userCollateralHoldingId: root.collateralHolding ? root.collateralHolding.id : "",
                userStablecoinHoldingId: root.stablecoinHolding ? root.stablecoinHolding.id : "" }
            : previewer.answered
        root.startError = ""
        root.runtime.watch(root.backend.startOperation(request), function(result) {
            if (result.status === "ok") root.started()
            else root.startError = T.explain(result.error, result.reason)
        }, function(error) { root.startError = String(error) })
    }

    onOperationChanged: { field.clear(); startError = "" }

    objectName: "stableOperation"
    title: T.operationTitle(operation)

    StablePreviewer {
        id: previewer
        backend: root.backend
        runtime: root.runtime
        request: root.requestFor(root.requestKey)
    }

    LogosText {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        color: Theme.palette.textSecondary
        text: {
            switch (root.operation) {
            case "deposit": return qsTr("More collateral makes the position safer. You can withdraw it again as long as the ratio stays at or above the minimum.")
            case "withdraw": return qsTr("Taking collateral out lowers the ratio and brings the position closer to the minimum.")
            case "mint": return qsTr("Minting adds to your debt, which grows with the stability fee until you repay it.")
            case "repay": return qsTr("Repaying lowers your debt and raises the ratio.")
            case "close": return root.owes
                ? qsTr("Repays the whole debt, returns all of the collateral and closes the position. If it stops partway, you can continue from there.")
                : qsTr("Returns all of the collateral and closes the position. If it stops partway, you can continue from there.")
            }
            return ""
        }
    }

    StableAmountField {
        id: field
        visible: !root.closing
        fieldName: "stableAmount"
        label: root.usesCollateral ? qsTr("Collateral, in units") : qsTr("Stablecoins, in units")
        hint: root.hint
        maximumText: root.operation === "repay" ? qsTr("All") : root.operation === "deposit" ? qsTr("Max") : qsTr("Suggest")
        maximum: {
            switch (root.operation) {
            case "deposit": return root.collateralHolding ? root.collateralHolding.balance : ""
            case "withdraw":
            case "mint": return root.limits ? root.limits.withMargin : ""
            case "repay": return root.limits ? root.limits.fullWithAllowance : ""
            }
            return ""
        }
    }

    StableValue {
        visible: root.closing && root.owes
        label: qsTr("Stablecoins you repay, about")
        value: root.position.repay ? T.amount(root.position.repay.full) : ""
        full: root.position.repay ? T.clean(root.position.repay.full) : ""
    }
    StableValue {
        visible: root.closing
        label: qsTr("Collateral you get back")
        value: T.amount(root.standing.collateralAmount)
        full: T.clean(root.standing.collateralAmount)
        strong: true
    }

    LogosSpinner {
        Layout.alignment: Qt.AlignHCenter
        visible: previewer.loading
        running: visible
        Accessible.name: qsTr("Calculating")
    }

    StablePreview {
        Layout.fillWidth: true
        objectName: "stablePreview"
        visible: previewer.preview !== null
        preview: previewer.preview
        fee: previewer.fee
        feeNote: previewer.feeNote
        estimating: previewer.estimating
    }

    LogosNotice {
        objectName: "stableOperationError"
        Layout.fillWidth: true
        shown: message !== ""
        severity: LogosNotice.Error
        message: {
            if (root.blocker !== "") return root.blocker
            if (root.startError !== "") return root.startError
            if (previewer.error !== "") return T.explain(previewer.error, previewer.reason)
            const p = previewer.preview
            if (p && p.allowed && p.violationLater)
                return qsTr("This is within the limit now, but the fee or the redemption price would break it within %1, before the transaction is sure to land. Use a little less.").arg(p.allowanceText)
            if (!p || p.allowed) return ""
            return T.explain(p.violation || p.violationLater)
                + (p.shortBy && !T.isZero(p.shortBy) ? " " + qsTr("You are short by %1.").arg(T.amount(p.shortBy)) : "")
        }
    }
    LogosNotice {
        objectName: "stableOperationWarning"
        Layout.fillWidth: true
        shown: previewer.preview !== null && previewer.preview.allowed && previewer.preview.needsWarning === true
        severity: LogosNotice.Warning
        title: qsTr("This leaves little margin")
        message: previewer.preview && previewer.preview.after.marginPercent
            ? qsTr("The ratio would be %1 points above the minimum, inside your warning margin of %2. The fee and the redemption price can use that up without you doing anything.")
                .arg(T.group(previewer.preview.after.marginPercent)).arg(T.group(previewer.preview.warningMarginPercent)) : ""
    }

    LogosButtonRow {
        Layout.fillWidth: true
        stackOnPhone: false
        leftActions: [
            LogosButton {
                objectName: "stableOperationCancel"
                text: qsTr("Cancel")
                onClicked: root.canceled()
            }
        ]
        rightActions: [
            LogosButton {
                objectName: "stableOperationSubmit"
                variant: LogosButton.Variant.Primary
                text: T.operationTitle(root.operation)
                enabled: !root.busy && root.blocker === ""
                    && (root.closing && !root.owes || previewer.answered !== null && previewer.preview.allowed === true && !previewer.preview.violationLater && previewer.preview.changesNothing !== true)
                onClicked: root.submit()
            }
        ]
    }
}
