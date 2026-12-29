import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls

import "StableText.js" as T

// Protocol-wide conditions a borrower should know before anything else.
ColumnLayout {
    id: root

    property var protocol: ({})
    property string error: ""

    readonly property var feed: protocol.priceFeed || ({})
    readonly property bool loaded: protocol.snapshot !== undefined

    spacing: Theme.spacing.medium
    // Not `visible`, which a hidden parent turns off for its children too.
    readonly property bool needed: failed.shown || frozen.shown || stale.shown || paused.shown
    visible: needed

    LogosNotice {
        id: failed
        objectName: "stableProtocolError"
        Layout.fillWidth: true
        shown: root.error !== ""
        severity: LogosNotice.Error
        title: root.loaded ? qsTr("These numbers may be old") : qsTr("The protocol can't be read")
        message: T.explain(root.error)
    }
    LogosNotice {
        id: frozen
        objectName: "stableFrozenNotice"
        Layout.fillWidth: true
        shown: root.protocol.isFrozen === true
        severity: LogosNotice.Warning
        title: qsTr("The protocol is frozen")
        message: qsTr("You can still add collateral, repay, and close. Opening, minting, and withdrawing while you have debt are off until it is unfrozen.")
    }
    LogosNotice {
        id: stale
        objectName: "stableStaleNotice"
        Layout.fillWidth: true
        shown: root.loaded && root.feed.status !== "fresh" && root.feed.status !== "unknown"
        severity: LogosNotice.Warning
        title: root.feed.status === "stale" ? qsTr("The price feed is out of date") : qsTr("There is no usable market price")
        message: (root.feed.status === "stale"
            ? qsTr("The last market price is %1 old and the limit is %2. ").arg(root.feed.ageText).arg(root.feed.maximumAgeText) : "")
            + qsTr("Until a new price arrives, the redemption rate keeps its current value, and the redemption price stops moving seven days after its last update. Everything you can do with a position still works.")
    }
    LogosNotice {
        id: paused
        objectName: "stablePausedNotice"
        Layout.fillWidth: true
        shown: root.protocol.isFeePaused === true || root.protocol.isRedemptionPricePaused === true
        severity: LogosNotice.Info
        title: root.protocol.isRedemptionPricePaused !== true ? qsTr("The stability fee has paused")
            : root.protocol.isFeePaused !== true ? qsTr("The redemption price has paused")
            : qsTr("The stability fee and the redemption price have paused")
        message: (root.protocol.isRedemptionPricePaused === true && root.protocol.isFeePaused === true
                ? qsTr("Each stops seven days after its last update.") : qsTr("It stops seven days after its last update."))
            + (root.protocol.isFeePaused === true ? " " + qsTr("The fee is charged again as soon as anyone sends an update.") : "")
            + (root.protocol.isRedemptionPricePaused === true ? " " + qsTr("The redemption price moves again only with an update that finds a usable market price.") : "")
    }
}
