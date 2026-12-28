import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls
import Logos.Layouts

import "../parts"
import "../parts/StableText.js" as T

// The protocol's current state, and the one setting this app has.
ColumnLayout {
    id: root

    // "phone", "tablet" or "desktop", of the window.
    property string windowClass: "desktop"
    spacing: Theme.spacing.large

    property var backend: null
    property var runtime: null

    readonly property var protocol: backend ? backend.protocol : ({})
    readonly property bool connected: backend !== null && backend.isWalletOpen
    readonly property bool loaded: protocol.snapshot !== undefined
    readonly property var feed: protocol.priceFeed || ({})
    property string marginError: ""

    LogosStateView {
        // The default icon is black and stays nearly invisible on the dark theme.
        iconSource: ""
        Layout.fillWidth: true
        Layout.preferredHeight: 260
        visible: !root.loaded
        kind: !root.connected ? LogosStateView.Empty
            : root.backend.protocolError !== "" ? LogosStateView.Error : LogosStateView.Loading
        title: !root.connected ? qsTr("Connect a wallet to see the protocol")
            : kind === LogosStateView.Error ? qsTr("The protocol can't be read") : qsTr("Reading the protocol")
        message: root.connected ? T.explain(root.backend.protocolError) : qsTr("The app reads the network through your wallet's connection.")
        rightActions: [
            LogosButton {
                visible: root.backend !== null && root.backend.protocolError !== ""
                text: qsTr("Try again")
                onClicked: root.runtime.watch(root.backend.refreshProtocol(), function() {}, function() {})
            }
        ]
    }

    LogosCardGrid {
        Layout.fillWidth: true
        visible: root.loaded
        minimumCellWidth: 150
        maximumColumns: 4

        LogosStatCard {
            label: qsTr("Minimum ratio")
            value: T.percent(root.protocol.minimumRatioPercent)
            caption: qsTr("collateral to debt")
        }
        LogosStatCard {
            label: qsTr("Stability fee")
            value: T.percent(root.protocol.stabilityFeePerYearPercent)
            caption: root.protocol.isFeePaused ? qsTr("a year, paused") : qsTr("a year, added to debt")
        }
        LogosStatCard {
            label: qsTr("Redemption rate")
            value: T.percent(root.protocol.redemptionRatePerYearPercent)
            caption: qsTr("a year")
        }
        LogosStatCard {
            label: qsTr("Status")
            value: root.protocol.isFrozen ? qsTr("Frozen") : qsTr("Active")
            severity: root.protocol.isFrozen ? LogosStatCard.Warning : LogosStatCard.None
            caption: root.protocol.isFrozen ? qsTr("no new debt") : qsTr("all actions on")
        }
    }

    GridLayout {
        Layout.fillWidth: true
        visible: root.loaded
        columns: root.windowClass === "desktop" ? 2 : 1
        columnSpacing: Theme.spacing.large
        rowSpacing: Theme.spacing.large

        StableCard {
            Layout.alignment: Qt.AlignTop
            Layout.preferredWidth: 540
            title: qsTr("Prices and limits")

            StableValue {
                objectName: "stableRedemptionPrice"
                label: qsTr("Redemption price")
                value: T.group(root.protocol.redemptionPriceText)
                full: T.clean(root.protocol.redemptionPriceText)
                strong: true
            }
            StableValue {
                label: qsTr("Market price from the feed")
                value: root.feed.marketPriceText ? T.group(root.feed.marketPriceText) : qsTr("none")
                full: T.clean(root.feed.marketPriceText)
            }
            StableValue {
                objectName: "stableFeedAge"
                label: qsTr("Age of that price")
                value: root.feed.ageText ? qsTr("%1 (limit %2)").arg(root.feed.ageText).arg(root.feed.maximumAgeText) : qsTr("unknown")
                valueColor: root.feed.status === "stale" ? Theme.palette.warning : Theme.palette.text
            }
            StableValue {
                label: qsTr("Smallest debt allowed")
                value: T.amount(root.protocol.minimumDebtAmount)
                full: T.clean(root.protocol.minimumDebtAmount)
            }
            StableValue {
                label: qsTr("Can still be minted by everyone")
                value: T.amount(root.protocol.remainingUnderCeiling)
                full: T.clean(root.protocol.remainingUnderCeiling)
            }
            StableValue {
                label: qsTr("Collateral token")
                value: T.shortId(root.protocol.collateralDefinitionId)
                full: T.clean(root.protocol.collateralDefinitionId)
            }
            StableValue {
                label: qsTr("Stablecoin token")
                value: T.shortId(root.protocol.stablecoinDefinitionId)
                full: T.clean(root.protocol.stablecoinDefinitionId)
            }
            LogosText {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: Theme.palette.textTertiary
                font.pixelSize: Theme.typography.secondaryText
                text: root.loaded ? qsTr("As of %1. Amounts are whole token units: the token program doesn't store decimals.").arg(root.protocol.snapshot.text) : ""
            }
        }

        ColumnLayout {
            Layout.alignment: Qt.AlignTop
            Layout.fillWidth: true
            Layout.preferredWidth: 540
            spacing: Theme.spacing.large

            StableCard {
                title: qsTr("When to warn you")

                LogosFormField {
                    Layout.fillWidth: true
                    label: qsTr("Warning margin, in percentage points above the minimum")
                    help: qsTr("With 20, a position with a minimum of 150% shows a warning from 170% down. This changes the warnings only, not the protocol's rule.")
                    error: root.marginError

                    RowLayout {
                        spacing: Theme.spacing.small
                        LogosTextField {
                            id: margin
                            objectName: "stableMarginField"
                            Layout.fillWidth: true
                            text: root.backend ? root.backend.warningMarginPercent : ""
                            Accessible.name: qsTr("Warning margin")
                        }
                        LogosButton {
                            objectName: "stableMarginSave"
                            text: qsTr("Save")
                            enabled: root.backend !== null && margin.text !== root.backend.warningMarginPercent
                            onClicked: root.runtime.watch(root.backend.setWarningMargin(margin.text.trim()), function(ok) {
                                root.marginError = ok ? "" : qsTr("Enter a whole number from 0 to 100.")
                            }, function(error) { root.marginError = String(error) })
                        }
                    }
                }
            }
            StableRisks {
                protocol: root.protocol
            }
        }
    }
}
