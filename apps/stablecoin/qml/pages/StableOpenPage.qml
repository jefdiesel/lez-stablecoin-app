import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls
import Logos.Layouts

import "../parts"
import "../parts/StableText.js" as T

// Lock collateral in a new position and, if wanted, mint against it.
ColumnLayout {
    id: root

    // "phone", "tablet" or "desktop", of the window.
    property string windowClass: "desktop"
    spacing: Theme.spacing.large

    property var backend: null
    property var runtime: null

    signal canceled()
    signal started(string ownerId)

    readonly property var protocol: backend ? backend.protocol : ({})
    readonly property var openAction: protocol.actions ? protocol.actions.open : ({})
    readonly property var collateralHolding: backend && backend.collateralHoldings.length > 0 ? backend.collateralHoldings[0] : null
    readonly property var stablecoinHolding: backend && backend.stablecoinHoldings.length > 0 ? backend.stablecoinHoldings[0] : null
    // From private accounts unless the person chooses otherwise.
    property bool hidden: true
    readonly property var privateFunds: backend ? backend.privateFunds : ({})
    // What can be locked, the way chosen.
    readonly property string available: hidden ? T.clean(privateFunds.collateral) : collateralHolding ? T.clean(collateralHolding.balance) : ""
    property string ownerId: ""
    property string startError: ""
    // Accounts that may have belonged to a private position, until the person says to use them.
    property var unsure: []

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

    // What began from private accounts goes on from there.
    property bool resumed: false
    property bool preparing: false
    property bool starting: false
    // Minting then would make a second account for a stablecoin the user may already hold.
    readonly property bool mayHaveHolding: backend !== null && !hidden && !stablecoinHolding && T.clean(backend.holdingsError) !== ""
        && mint.amount !== "" && !T.isZero(mint.amount)
    readonly property bool busy: backend && (backend.flow.state === "running" || backend.flow.state === "unknown")

    function reset() {
        collateral.clear()
        mint.clear()
        startError = ""
        ownerId = ""
        hidden = true
        resumed = false
    }
    // Goes on with an opening that stopped, on the account it began with.
    function resume(begun) {
        reset()
        ownerId = T.clean(begun.ownerId)
        resumed = true
        collateral.set(begun.collateralAmount)
        if (!T.isZero(begun.stablecoinAmount))
            mint.set(begun.stablecoinAmount)
    }

    // The account that will own the position is only created once there is an amount.
    function prepare() {
        if (root.ownerId !== "" || root.preparing || !root.backend || collateral.amount === "")
            return
        root.preparing = true
        root.runtime.watch(root.backend.prepareOwner(), function(id) {
            root.preparing = false
            root.ownerId = String(id)
            if (root.ownerId === "")
                root.startError = qsTr("The app couldn't prepare an account for the position: the network didn't answer, or the wallet made none. Nothing was sent. Go back and try again.")
        }, function(error) {
            root.preparing = false
            root.startError = String(error)
        })
    }

    readonly property string requestKey: {
        if (ownerId === "" || (!hidden && !collateralHolding) || collateral.amount === "" || T.isZero(collateral.amount) || mint.invalid)
            return ""
        const request = { operation: "open", ownerId: ownerId, collateralAmount: collateral.amount,
            stablecoinAmount: mint.amount === "" ? "0" : mint.amount }
        if (hidden)
            request.fromPrivate = true
        else
            request.userCollateralHoldingId = collateralHolding.id
        if (!hidden && stablecoinHolding)
            request.userStablecoinHoldingId = stablecoinHolding.id
        return JSON.stringify(request)
    }

    onRequestKeyChanged: unsure = []

    function submit(known) {
        const owner = root.ownerId
        root.startError = ""
        root.unsure = []
        root.payerUnread = false
        root.starting = true
        root.runtime.watch(root.backend.startOperation(Object.assign(previewer.agreed(), { knownPublic: known })), function(result) {
            root.starting = false
            if (result.status === "ok") {
                root.started(owner)
                return
            }
            if (result.preview)
                previewer.replace(result.preview)
            root.startError = T.refusal("open", result)
            root.unsure = result.error === "may_be_private" ? Array.from(result.accounts) : []
            root.payerUnread = T.clean(result.error) === "fee_payer_unread"
        }, function(error) {
            root.starting = false
            root.startError = String(error)
        })
    }

    StablePreviewer {
        id: previewer
        backend: root.backend
        runtime: root.runtime
        request: root.requestKey === "" ? null : JSON.parse(root.requestKey)
        // Kept after the preview is cleared, so the hint doesn't flicker while typing.
        onPreviewChanged: if (preview) limit.value = preview.mint
    }
    QtObject {
        id: limit
        property var value: null
    }

    LogosText {
        Layout.fillWidth: true
        text: qsTr("Open a position")
        font.pixelSize: Theme.typography.panelTitleText
        font.weight: Theme.typography.weightBold
    }

    LogosNotice {
        objectName: "stableOpenBlocked"
        Layout.fillWidth: true
        shown: root.openAction !== undefined && root.openAction.allowed === false
        severity: LogosNotice.Warning
        message: T.explain(root.openAction ? root.openAction.reason : "")
    }

    GridLayout {
        Layout.fillWidth: true
        columns: root.windowClass === "desktop" ? 2 : 1
        columnSpacing: Theme.spacing.large
        rowSpacing: Theme.spacing.large

        StableCard {
            Layout.alignment: Qt.AlignTop
            Layout.preferredWidth: 600
            title: qsTr("Your amounts")

            Flow {
                Layout.fillWidth: true
                spacing: Theme.spacing.small
                LogosButton {
                    objectName: "stableFromPrivate"
                    text: qsTr("From private accounts")
                    variant: root.hidden ? LogosButton.Variant.Primary : LogosButton.Variant.Secondary
                    onClicked: root.hidden = true
                }
                LogosButton {
                    objectName: "stableFromPublic"
                    visible: !root.resumed
                    text: qsTr("From public accounts")
                    variant: root.hidden ? LogosButton.Variant.Secondary : LogosButton.Variant.Primary
                    onClicked: root.hidden = false
                }
            }

            StableAmountField {
                id: collateral
                fieldName: "stableOpenCollateral"
                label: qsTr("Collateral to lock, in units")
                hint: root.hidden && root.available === "" ? qsTr("Reading your private accounts.")
                    : root.hidden && !T.isZero(root.available) ? qsTr("Your private accounts hold %1.").arg(T.amount(root.available))
                    : root.hidden && root.collateralHolding ? qsTr("Your private accounts hold no collateral. The Privacy page moves some there from a public account.")
                    : root.collateralHolding ? qsTr("You have %1.").arg(T.amount(root.collateralHolding.balance))
                    : root.backend && T.clean(root.backend.holdingsError) !== ""
                        ? qsTr("Some of your token accounts couldn't be read, so the app doesn't know what you have. It keeps trying.")
                        : qsTr("This wallet holds none of the collateral token, so it can't open a position yet. Send some to one of its public accounts first. The Protocol page has the token's ID.")
                maximum: root.available
                onAmountChanged: {
                    // The limit was for the amount before.
                    limit.value = null
                    root.prepare()
                }
            }
            StableAmountField {
                id: mint
                fieldName: "stableOpenMint"
                maximumText: qsTr("Suggest")
                maximum: limit.value ? limit.value.withMargin : ""
                label: qsTr("Stablecoins to mint, in units (optional)")
                hint: limit.value && collateral.amount !== "" && T.isZero(limit.value.suggested)
                    ? qsTr("Nothing can be minted against this amount. The smallest debt allowed is %1.").arg(T.owed(limit.value.minimum))
                    : limit.value && collateral.amount !== ""
                    ? (limit.value.limit === "debt_ceiling"
                        ? qsTr("At least %1, at most %2. That is all the protocol may still lend, to everybody together.").arg(T.owed(limit.value.minimum)).arg(T.amount(limit.value.suggested))
                        : limit.value.feeErodesLimit === true
                        ? qsTr("At least %1, at most %2 for this collateral if you send it within the next %3. At the most, the fee alone soon takes the position below the minimum.")
                            .arg(T.owed(limit.value.minimum)).arg(T.amount(limit.value.suggested)).arg(limit.value.usableText)
                        : qsTr("At least %1, at most %2 for this collateral.").arg(T.owed(limit.value.minimum)).arg(T.amount(limit.value.suggested)))
                        + (T.isZero(limit.value.withMargin) ? "" : " " + qsTr("%1 keeps your warning margin of %2 points.")
                            .arg(T.amount(limit.value.withMargin)).arg(T.group(limit.value.marginPercent)))
                    : qsTr("Leave it empty to only lock collateral. You can mint later.")
            }

            LogosSpinner {
                Layout.alignment: Qt.AlignHCenter
                visible: previewer.loading || root.preparing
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
                objectName: "stableOpenError"
                Layout.fillWidth: true
                shown: message !== ""
                severity: LogosNotice.Error
                message: {
                    if (root.mayHaveHolding) return T.explain("holdings_unread")
                    if (root.startError !== "") return root.startError
                    if (previewer.error !== "") return T.explain(previewer.error, previewer.reason)
                    return T.objection("open", previewer.preview)
                }
            }
            LogosButton {
                objectName: "stableOpenUseAnyway"
                visible: root.unsure.length > 0
                enabled: !root.busy && !root.starting && previewer.ready
                text: qsTr("Use them in public")
                onClicked: root.submit(root.unsure)
            }
            LogosButton {
                objectName: "stableOpenHoldingsRetry"
                visible: root.mayHaveHolding
                text: qsTr("Try again now")
                onClicked: root.backend.refreshProtocol()
            }
            // Something can be done with the accounts that were read, but one may be missing.
            LogosNotice {
                objectName: "stableOpenHoldingsIncomplete"
                Layout.fillWidth: true
                shown: !root.hidden && root.collateralHolding && !root.mayHaveHolding && root.backend !== null && T.clean(root.backend.holdingsError) === "holdings_incomplete"
                severity: LogosNotice.Warning
                title: qsTr("Some of your accounts could not be read")
                message: T.explain("holdings_incomplete")
            }
            LogosNotice {
                objectName: "stableOpenWarning"
                Layout.fillWidth: true
                shown: previewer.preview !== null && previewer.preview.allowed && previewer.preview.needsWarning === true
                severity: LogosNotice.Warning
                title: qsTr("This leaves little margin")
                message: previewer.preview && previewer.preview.after && previewer.preview.after.marginPercent
                    ? qsTr("The ratio would be %1 points above the minimum, inside your warning margin of %2. The fee and the redemption price can use that up without you doing anything.")
                        .arg(T.group(previewer.preview.after.marginPercent)).arg(T.group(previewer.preview.warningMarginPercent)) : ""
            }

            StableEarlier {
                Layout.fillWidth: true
                backend: root.backend
                ownerId: root.ownerId
            }

            LogosButtonRow {
                Layout.fillWidth: true
                stackOnPhone: false
                leftActions: [
                    LogosButton {
                        objectName: "stableOpenCancel"
                        text: qsTr("Cancel")
                        onClicked: root.canceled()
                    }
                ]
                rightActions: [
                    LogosButton {
                        objectName: "stableOpenSubmit"
                        variant: LogosButton.Variant.Primary
                        text: mint.amount === "" || T.isZero(mint.amount) ? qsTr("Lock collateral") : qsTr("Lock and mint")
                        // Not before the wallet has tried it out.
                        enabled: !root.busy && root.backend !== null && T.clean(root.backend.recordsError) === "" && !root.starting && !root.mayHaveHolding && previewer.ready
                        onClicked: root.submit([])
                    }
                ]
            }
        }

        ColumnLayout {
            Layout.alignment: Qt.AlignTop
            Layout.fillWidth: true
            Layout.preferredWidth: 440
            spacing: Theme.spacing.large

            StableRisks {
                objectName: "stableRisks"
                protocol: root.protocol
            }
            StableCard {
                title: root.hidden ? qsTr("What others can see") : qsTr("This position will be public")
                LogosText {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: Theme.palette.textSecondary
                    font.pixelSize: Theme.typography.primaryText
                    text: root.hidden ? qsTr("The position itself: its size, its ratio and every change to it. It has a new public account of its own, so that the protocol can clear its debt. What they can't see is which private account paid for it. The Privacy page has the details.")
                        : qsTr("It gets its own new public account in your wallet, so anyone can see its size and ratio. A private account isn't offered: nobody else could reach a position there, so the protocol could never clear its debt.")
                }
                StableValue {
                    visible: root.ownerId !== ""
                    label: qsTr("Position account")
                    value: T.shortId(root.ownerId)
                    full: root.ownerId
                }
            }
        }
    }
}
