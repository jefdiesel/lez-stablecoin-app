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

    property bool starting: false

    readonly property bool usesCollateral: operation === "deposit" || operation === "withdraw"
    readonly property bool closing: operation === "close"
    readonly property var standing: position.standing || ({})
    readonly property var collateralHolding: backend && backend.collateralHoldings.length > 0 ? backend.collateralHoldings[0] : null
    readonly property var stablecoinHolding: backend && backend.stablecoinHoldings.length > 0 ? backend.stablecoinHoldings[0] : null
    // Paid for from private accounts: everything goes back the same way.
    readonly property var privateFunds: backend ? backend.privateFunds : ({})
    readonly property bool mayBePrivate: (privateFunds.unknown || []).indexOf(T.clean(position.ownerId)) >= 0
    // Only for those: the person chose the public way.
    property bool inPublic: false
    onMayBePrivateChanged: inPublic = false
    readonly property bool hidden: (privateFunds.owners || []).indexOf(T.clean(position.ownerId)) >= 0 || (mayBePrivate && !inPublic)
    // Accounts that may have belonged to a private position, until the person says to use them.
    property var unsure: []
    // The position is empty and nobody knows why: closing it takes a clear yes.
    property bool unread: false
    readonly property string collateralBalance: hidden ? T.clean(privateFunds.collateral) : collateralHolding ? T.clean(collateralHolding.balance) : ""
    readonly property string stablecoinBalance: hidden ? T.clean(privateFunds.stablecoin) : stablecoinHolding ? T.clean(stablecoinHolding.balance) : ""
    readonly property bool owes: !T.isZero(standing.normalizedDebtAmount)
    // A transaction on its way, or one nobody knows the outcome of.
    readonly property bool busy: backend && (backend.flow.state === "running" || backend.flow.state === "unknown")
    property string startError: ""

    // Whoever pressed the button should see why nothing happened, also where the message is
    // below or above what the window shows.
    signal explained(Item notice)
    onStartErrorChanged: if (startError !== "") explained(errorNotice)

    // The refusal was that the balance that pays the fee hadn't been read. Once it is it says so,
    // rather than vanish: that can be a moment after the press.
    property bool payerUnread: false
    Connections {
        target: root.backend
        function onFeePayerReadChanged() {
            if (!root.payerUnread || !root.backend.feePayerRead)
                return
            root.payerUnread = false
            root.startError = T.explain("fee_payer_read")
        }
    }

    // The refusal was about the amount to close with, and the app takes a new one itself.
    property bool renewing: false
    readonly property string unreadHoldings: backend && T.clean(backend.holdingsError) !== ""
        ? qsTr("Some of your token accounts couldn't be read, so the app doesn't know what you can use. It keeps trying.") : ""
    // Without this it would make a second account for a stablecoin the user already holds.
    readonly property bool mayHaveHolding: !hidden && operation === "mint" && !stablecoinHolding && unreadHoldings !== ""

    readonly property string blocker: {
        if (hidden)
            return ""
        if ((privateFunds.unsure || []).indexOf(T.clean(position.ownerId)) >= 0)
            return T.explain("position_unsure")
        if ((operation === "deposit" || operation === "withdraw" || (closing && !T.isZero(standing.collateralAmount))) && !collateralHolding)
            return unreadHoldings !== "" ? unreadHoldings : qsTr("This wallet has no account that holds the collateral token, so there is nowhere to move it from or to.")
        if ((operation === "repay" || (closing && owes)) && !stablecoinHolding)
            return unreadHoldings !== "" ? unreadHoldings : qsTr("This wallet has no account that holds this stablecoin, so there is nothing to repay with.")
        if (mayHaveHolding)
            return T.explain("holdings_unread")
        return ""
    }

    readonly property var limits: operation === "withdraw" ? position.withdraw
        : operation === "mint" ? position.mint
        : operation === "repay" ? position.repay : null

    // What there is to pay with, or empty while nobody knows. None is 0 only if all was read.
    readonly property string have: {
        const held = operation === "repay" ? stablecoinBalance : collateralBalance
        const all = backend !== null && T.clean(hidden ? backend.privateError : backend.holdingsError) === ""
        return held !== "" ? held : !hidden && all && backend.positionsLoaded === true ? "0" : ""
    }

    readonly property string hint: {
        switch (operation) {
        case "deposit": return have === "" ? qsTr("The app couldn't read yet how much collateral you have. It keeps trying.")
            : qsTr("You have %1 %2.").arg(T.amount(have)).arg(hidden ? qsTr("in private accounts") : qsTr("in this wallet"))
        case "withdraw":
        case "mint":
            if (!limits) return ""
            return (T.isZero(limits.withMargin)
                    ? qsTr("Any amount leaves less than your warning margin of %1 points.").arg(T.group(limits.marginPercent))
                    : qsTr("Suggest fills in %1, which keeps your warning margin of %2 points.").arg(T.amount(limits.withMargin)).arg(T.group(limits.marginPercent)))
                + " " + (limits.limit === "debt_ceiling"
                    ? qsTr("The limit is %1. That is all the protocol may still lend, to everybody together.").arg(T.amount(limits.suggested))
                    : limits.feeErodesLimit === true && limits.limit !== "none"
                    ? qsTr("The limit is %1 if you send it within the next %2. At the limit the fee alone soon takes the position below the minimum.").arg(T.amount(limits.suggested)).arg(limits.usableText)
                    : qsTr("The limit is %1.").arg(T.amount(limits.suggested)))
        case "repay": return limits ? (have === "" ? qsTr("You owe %1 now. The app couldn't read yet how many stablecoins you have.").arg(T.owed(limits.full))
                : qsTr("You owe %1 now and have %2.").arg(T.owed(limits.full)).arg(T.amount(have)))
            + " " + qsTr("All adds a little for the fee, enough if you send it within the next %1; only what you owe is taken.").arg(limits.usableText) : ""
        }
        return ""
    }

    // What closing may burn. It grows with the fee at every read, and a new amount means a
    // new trial by the wallet: so it is kept while that runs, and for a while after. The
    // module offers an amount that covers the debt for much longer than that.
    property string closingAmount: ""
    property string closingDebt: ""
    property double closingSince: 0
    function renewClosing(force) {
        // Not `closing`, which may not have followed yet.
        if (root.operation !== "close" || !root.position.repay)
            return
        const debt = T.clean(root.standing.normalizedDebtAmount)
        const old = Date.now() - root.closingSince > 90000 && previewer.settled
        if (!force && !old && debt === root.closingDebt)
            return
        root.closingDebt = debt
        root.closingSince = Date.now()
        root.closingAmount = root.owes ? T.clean(root.position.repay.fullWithAllowance) : ""
    }
    onPositionChanged: renewClosing(false)

    // Built from the inputs only, so a refresh in the background doesn't clear a preview.
    readonly property string requestKey: {
        if (operation === "" || blocker !== "" || !position.ownerId)
            return ""
        const amount = closing ? closingAmount : field.amount
        if ((!closing || owes) && (amount === "" || T.isZero(amount)))
            return ""
        const request = { operation: operation, ownerId: position.ownerId }
        if (closing || operation === "repay" || operation === "mint")
            request.stablecoinAmount = closing ? "" : amount
        else
            request.collateralAmount = amount
        if (hidden)
            request.fromPrivate = true
        if (!hidden && (usesCollateral || closing) && collateralHolding)
            request.userCollateralHoldingId = collateralHolding.id
        if (!hidden && !usesCollateral && stablecoinHolding)
            request.userStablecoinHoldingId = stablecoinHolding.id
        // Closing is shown as its first step: the full repayment, or without debt the
        // withdrawal of all collateral.
        if (closing)
            request.preview = owes
                ? { operation: "repay", ownerId: position.ownerId, stablecoinAmount: closingAmount,
                    userStablecoinHoldingId: request.userStablecoinHoldingId }
                : { operation: "withdraw", ownerId: position.ownerId, collateralAmount: standing.collateralAmount }
        return JSON.stringify(request)
    }

    function submit(known, without) {
        if (root.starting)
            return
        root.startError = ""
        root.unsure = []
        root.unread = false
        const more = {}
        if (known)
            more.knownPublic = known
        if (without)
            more.withoutLiquidations = true
        root.payerUnread = false
        root.renewing = false
        root.starting = true
        // The choice above says what the public way shows of the position itself.
        if (root.mayBePrivate && !root.hidden)
            more.knownPublic = (more.knownPublic || []).concat([T.clean(root.position.ownerId)])
        root.runtime.watch(root.backend.startOperation(Object.assign(previewer.agreed(), more)), function(result) {
            root.starting = false
            if (result.status === "ok") {
                root.started()
                return
            }
            if (result.preview)
                previewer.replace(result.preview)
            root.renewClosing(true)
            // And once more with the next read: this one can be from before the click.
            root.closingSince = 0
            root.startError = T.refusal(root.operation, result)
            root.unsure = result.error === "may_be_private" ? Array.from(result.accounts) : []
            root.unread = result.error === "liquidations_unread"
            root.payerUnread = T.clean(result.error) === "fee_payer_unread"
            root.renewing = root.closing && result.preview !== undefined
                && (result.preview.allowed !== true || T.clean(result.preview.violationLater) !== "")
        }, function(error) {
            root.starting = false
            root.startError = String(error)
        })
    }

    onRequestKeyChanged: { unsure = []; unread = false }
    function take(amount) { field.set(amount) }
    onOperationChanged: { field.clear(); startError = ""; inPublic = false; payerUnread = false; renewing = false; renewClosing(true) }

    objectName: "stableOperation"
    title: T.operationTitle(operation)

    StablePreviewer {
        id: previewer
        backend: root.backend
        runtime: root.runtime
        request: root.requestKey === "" ? null : JSON.parse(root.requestKey)
        onReadyChanged: {
            if (!ready || !root.renewing)
                return
            root.renewing = false
            root.startError = ""
        }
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

    LogosNotice {
        objectName: "stableMayBePrivate"
        Layout.fillWidth: true
        shown: root.mayBePrivate
        severity: LogosNotice.Info
        title: qsTr("Was this opened from private accounts?")
        message: qsTr("The app has no note about it. That is so after a wallet was restored, and for positions from other apps. From private accounts nothing more is shown. From public ones, anyone can see that the accounts you use now and this position are yours.")
    }
    Flow {
        Layout.fillWidth: true
        visible: root.mayBePrivate
        spacing: Theme.spacing.small
        LogosButton {
            objectName: "stableWayPrivate"
            text: qsTr("Private accounts")
            variant: root.hidden ? LogosButton.Variant.Primary : LogosButton.Variant.Secondary
            onClicked: root.inPublic = false
        }
        LogosButton {
            objectName: "stableWayPublic"
            text: qsTr("Public accounts")
            variant: root.hidden ? LogosButton.Variant.Secondary : LogosButton.Variant.Primary
            onClicked: root.inPublic = true
        }
    }

    StableAmountField {
        id: field
        visible: !root.closing
        fieldName: "stableAmount"
        label: root.usesCollateral ? qsTr("Collateral, in units") : qsTr("Stablecoins, in units")
        hint: root.hint
        onAmountChanged: root.startError = ""
        maximumText: root.operation === "repay" ? qsTr("All") : root.operation === "deposit" ? qsTr("Max") : qsTr("Suggest")
        maximum: {
            switch (root.operation) {
            case "deposit": return root.collateralBalance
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
        value: root.position.repay ? T.owed(root.position.repay.full) : ""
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
        request: previewer.request
        backend: root.backend
        fee: previewer.fee
        most: previewer.most
        feeNote: previewer.feeNote
        estimating: previewer.estimating
    }
    StablePrivateSteps {
        Layout.fillWidth: true
        objectName: "stablePrivateSteps"
        visible: previewer.steps.length > 0
        programsKnown: !root.backend || root.backend.protocol.programsKnown !== false
        steps: previewer.steps
        money: previewer.money
        proofSeconds: root.backend ? root.backend.proofSeconds : 0
    }

    LogosNotice {
        id: errorNotice
        objectName: "stableOperationError"
        Layout.fillWidth: true
        shown: message !== ""
        severity: LogosNotice.Error
        message: {
            if (root.blocker !== "") return root.blocker
            if (root.startError !== "") return root.startError
            if (previewer.error !== "") return T.explain(previewer.error, previewer.reason)
            return T.objection(root.operation, previewer.preview)
        }
    }
    LogosButton {
        objectName: "stableUseAnyway"
        visible: root.unsure.length > 0
        enabled: !root.busy && !root.starting && previewer.ready
        text: qsTr("Use them in public")
        onClicked: root.submit(root.unsure, false)
    }
    LogosButton {
        objectName: "stableCloseAnyway"
        visible: root.unread
        enabled: !root.busy && !root.starting && previewer.ready
        text: qsTr("Close it anyway")
        onClicked: root.submit(null, true)
    }
    LogosButton {
        objectName: "stableHoldingsRetry"
        visible: root.blocker !== "" && root.unreadHoldings !== ""
        text: qsTr("Try again now")
        onClicked: root.backend.refreshProtocol()
    }
    // Something can be done with the accounts that were read, but one may be missing.
    LogosNotice {
        objectName: "stableHoldingsIncomplete"
        Layout.fillWidth: true
        shown: root.blocker === "" && root.backend !== null && T.clean(root.backend.holdingsError) === "holdings_incomplete"
        severity: LogosNotice.Warning
        title: qsTr("Some of your accounts could not be read")
        message: T.explain("holdings_incomplete")
    }
    LogosNotice {
        objectName: "stableOperationWarning"
        Layout.fillWidth: true
        shown: previewer.preview !== null && previewer.preview.allowed && previewer.preview.needsWarning === true
        severity: LogosNotice.Warning
        title: qsTr("This leaves little margin")
        message: previewer.preview && previewer.preview.after && previewer.preview.after.marginPercent
            ? qsTr("The ratio would be %1 points above the minimum, inside your warning margin of %2. The fee and the redemption price can use that up without you doing anything.")
                .arg(T.group(previewer.preview.after.marginPercent)).arg(T.group(previewer.preview.warningMarginPercent)) : ""
    }

    LogosNotice {
        objectName: "stableOperationStaysClose"
        Layout.fillWidth: true
        shown: previewer.preview !== null && previewer.preview.allowed && previewer.preview.staysClose === true
        severity: LogosNotice.Warning
        title: previewer.preview && previewer.preview.after && previewer.preview.after.status === "below_minimum"
            ? qsTr("Still below the minimum") : qsTr("Still close to the minimum")
        message: qsTr("This helps, but the ratio stays inside your warning margin of %1 points.").arg(previewer.preview ? T.group(previewer.preview.warningMarginPercent) : "")
    }

    StableEarlier {
        Layout.fillWidth: true
        backend: root.backend
        ownerId: T.clean(root.position.ownerId)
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
                // Not before the wallet has tried it out.
                enabled: !root.busy && root.backend !== null && T.clean(root.backend.recordsError) === "" && !root.starting && root.blocker === "" && previewer.ready
                    && (root.closing || previewer.preview.changesNothing !== true)
                onClicked: root.submit(null, false)
            }
        ]
    }
}
