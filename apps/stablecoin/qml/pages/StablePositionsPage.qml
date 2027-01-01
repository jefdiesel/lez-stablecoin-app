pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls
import Logos.Layouts

import "../parts"
import "../parts/StableText.js" as T

// The wallet's positions, the ones closest to trouble first.
ColumnLayout {
    id: root

    // "phone", "tablet" or "desktop", of the window.
    property string windowClass: "desktop"
    spacing: Theme.spacing.large

    property var backend: null
    property var runtime: null

    signal claimStarted()
    signal openRequested()
    signal selected(string ownerId)
    // An opening or a closing that stopped partway.
    signal resumeRequested(var begun)
    signal takeBackRequested(string ownerId)
    signal leaveRequested(string ownerId)

    readonly property bool busy: backend !== null && (backend.flow.state === "running" || backend.flow.state === "unknown")
    readonly property bool connected: backend !== null && backend.isWalletOpen
    readonly property var openAction: backend && backend.protocol.actions ? backend.protocol.actions.open : null
    readonly property var rows: {
        const rank = ["below_minimum", "warning", "healthy", "no_debt"]
        const list = root.backend ? Array.from(root.backend.positions) : []
        return list.sort(function(a, b) { return rank.indexOf(a.standing.status) - rank.indexOf(b.standing.status) })
    }

    GridLayout {
        Layout.fillWidth: true
        visible: root.rows.length > 0
        columns: root.windowClass === "phone" ? 1 : 2
        rowSpacing: Theme.spacing.medium
        columnSpacing: Theme.spacing.large

        LogosText {
            Layout.fillWidth: true
            elide: Text.ElideRight
            text: qsTr("Your positions")
            font.pixelSize: Theme.typography.panelTitleText
            font.weight: Theme.typography.weightBold
        }
        LogosButton {
            objectName: "stableOpenPosition"
            variant: LogosButton.Variant.Primary
            Layout.fillWidth: root.windowClass === "phone"
            text: qsTr("Open a position")
            enabled: root.openAction !== null && root.openAction.allowed === true
            onClicked: root.openRequested()
        }
    }

    LogosNotice {
        objectName: "stablePositionsError"
        Layout.fillWidth: true
        shown: root.backend !== null && root.backend.positionsError !== ""
        severity: LogosNotice.Error
        title: qsTr("Your positions could not be read")
        message: root.backend ? T.explain(root.backend.positionsError) : ""
    }
    LogosNotice {
        objectName: "stableListBehind"
        Layout.fillWidth: true
        shown: root.connected && root.backend.behindOwnerId !== ""
        severity: LogosNotice.Warning
        title: qsTr("The list doesn't show your last transaction yet")
        message: root.connected && root.backend.behindExpired === true
            ? qsTr("It is settled, but every read since then is from before it. The app keeps trying.")
            : qsTr("It is settled. Your positions are being read again.")
    }
    LogosNotice {
        Layout.fillWidth: true
        shown: root.backend !== null && root.backend.unreadAccounts.length > 0
        severity: LogosNotice.Warning
        title: qsTr("Some accounts could not be read")
        message: root.backend ? qsTr("%1 of this wallet's accounts did not answer. A position on one of them would be missing from this list.").arg(root.backend.unreadAccounts.length) : ""
    }

    Repeater {
        model: root.connected && !root.busy ? root.backend.privateFunds.unfinished || [] : []
        StableCard {
            id: begun
            required property var modelData
            objectName: "stableUnfinished"
            readonly property bool mintLeft: begun.modelData.operation === "open" && begun.modelData.hasPosition === true
            title: begun.modelData.operation === "close" ? qsTr("Closing isn't finished")
                : begun.mintLeft ? qsTr("The stablecoins weren't minted") : qsTr("Opening isn't finished")
            LogosText {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: Theme.palette.textSecondary
                text: begun.modelData.operation === "close"
                    ? qsTr("Something of position %1 is still on public accounts of yours. The app reads from the chain what is done and does the rest.").arg(T.shortId(begun.modelData.ownerId))
                    : begun.mintLeft
                    ? qsTr("Position %1 is open and holds its collateral. Minting the %2 stablecoins you asked for with it didn't happen.")
                        .arg(T.shortId(begun.modelData.ownerId)).arg(T.amount(begun.modelData.stablecoinAmount))
                    : qsTr("Account %1 is ready for a position of %2 collateral. The app reads from the chain what is done and does the rest.")
                        .arg(T.shortId(begun.modelData.ownerId)).arg(T.amount(begun.modelData.collateralAmount))
            }
            LogosButtonRow {
                Layout.fillWidth: true
                leftActions: [
                    LogosButton {
                        objectName: "stableTakeBack"
                        visible: begun.modelData.operation === "open" && begun.modelData.hasPosition !== true
                        text: qsTr("Take it back")
                        onClicked: root.takeBackRequested(T.clean(begun.modelData.ownerId))
                    },
                    LogosButton {
                        objectName: "stableLeaveIt"
                        visible: begun.mintLeft
                        text: qsTr("Leave it without")
                        onClicked: root.leaveRequested(T.clean(begun.modelData.ownerId))
                    }
                ]
                rightActions: [
                    LogosButton {
                        objectName: "stableResume"
                        variant: LogosButton.Variant.Primary
                        text: begun.mintLeft ? qsTr("Mint them") : qsTr("Go on")
                        onClicked: root.resumeRequested(begun.modelData)
                    }
                ]
            }
        }
    }

    LogosCardGrid {
        Layout.fillWidth: true
        visible: root.rows.length > 0
        minimumCellWidth: 320
        maximumColumns: 3

        Repeater {
            model: root.rows
            StableCard {
                id: card
                required property var modelData
                objectName: "stablePositionRow"

                StableRiskMeter {
                    Layout.fillWidth: true
                    compact: true
                    standing: card.modelData.standing
                }
                StableValue {
                    label: qsTr("Collateral")
                    value: T.amount(card.modelData.standing.collateralAmount)
                    full: T.clean(card.modelData.standing.collateralAmount)
                }
                StableValue {
                    label: qsTr("Debt")
                    value: T.group(card.modelData.standing.debtText)
                    full: T.clean(card.modelData.standing.debtText)
                }
                StableValue {
                    label: qsTr("Account")
                    value: T.shortId(card.modelData.ownerId)
                    full: T.clean(card.modelData.ownerId)
                }
                LogosButton {
                    objectName: "stableManage"
                    Layout.fillWidth: true
                    text: qsTr("Manage")
                    Accessible.name: qsTr("Manage position %1").arg(T.shortId(card.modelData.ownerId))
                    onClicked: root.selected(card.modelData.ownerId)
                }
            }
        }
    }

    LogosStateView {
        // The default icon is black and stays nearly invisible on the dark theme.
        iconSource: ""
        objectName: "stableEmpty"
        Layout.fillWidth: true
        Layout.preferredHeight: 280
        // A failed read has its own notice above. It doesn't mean there are none.
        visible: root.rows.length === 0 && !(root.connected && root.backend.positionsError !== "")
        kind: root.connected && !root.backend.positionsLoaded && root.backend.positionsError === "" ? LogosStateView.Loading : LogosStateView.Empty
        title: !root.connected ? qsTr("Connect a wallet to see your positions")
            : kind === LogosStateView.Loading ? qsTr("Reading your positions") : qsTr("No positions yet")
        message: !root.connected ? qsTr("Use the wallet button at the top.")
            : kind === LogosStateView.Loading ? "" : qsTr("Lock collateral, and mint stablecoins against it if you want to.")
        rightActions: [
            LogosButton {
                objectName: "stableOpenFirst"
                visible: root.connected && root.backend.positionsLoaded && (root.backend.behindOwnerId === "" || root.backend.behindExpired === true)
                variant: LogosButton.Variant.Primary
                text: qsTr("Open a position")
                enabled: root.openAction !== null && root.openAction.allowed === true
                onClicked: root.openRequested()
            }
        ]
    }

    StableLiquidations {
        objectName: "stableLiquidations"
        Layout.fillWidth: true
        backend: root.connected && root.backend.positionsLoaded ? root.backend : null
        runtime: root.runtime
        blocked: root.busy
        onStarted: root.claimStarted()
    }

    StableRisks {
        visible: root.rows.length === 0 && root.backend !== null && root.backend.protocol.snapshot !== undefined
        protocol: root.backend ? root.backend.protocol : ({})
    }
}
