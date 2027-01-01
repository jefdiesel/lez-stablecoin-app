import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls

import "StableText.js" as T

// What an operation does, from stablecoin_module.previewOperation.
ColumnLayout {
    id: root

    property var preview: null
    property string fee: ""
    property string most: ""
    property string feeNote: ""
    property bool estimating: false
    // The question, and the backend it goes to: whose accounts, which program and network.
    property var request: null
    property var backend: null

    readonly property var protocol: backend ? backend.protocol : ({})
    readonly property var collateral: T.pair(before.collateralAmount, after.collateralAmount)

    component Detail: StableValue {
        property string account
        visible: account !== ""
        value: T.shortId(account)
        full: account
    }

    readonly property var before: preview && preview.before ? preview.before : ({})
    readonly property var after: preview && preview.after ? preview.after : ({})
    readonly property color tone: after.status === "below_minimum" ? Theme.palette.error
        : after.status === "warning" ? Theme.palette.warning : Theme.palette.text

    function ratio(standing) {
        return standing.status === undefined ? "" : standing.status === "no_debt" ? qsTr("no debt") : T.percent(standing.ratioPercent)
    }
    function price(standing) {
        return standing.status === undefined ? "" : standing.status === "no_debt" ? qsTr("none") : T.group(standing.redemptionPriceAtMinimumText)
    }

    spacing: Theme.spacing.medium

    StableChange {
        label: qsTr("Collateral locked")
        before: root.collateral[0]
        after: root.collateral[1]
    }
    StableChange {
        label: qsTr("Debt, fee included")
        before: T.group(root.before.debtText)
        after: T.group(root.after.debtText)
    }
    StableChange {
        objectName: "stablePreviewRatio"
        label: qsTr("Ratio (minimum %1)").arg(T.percent(root.after.minimumRatioPercent || root.before.minimumRatioPercent))
        before: root.ratio(root.before)
        after: root.ratio(root.after)
        afterColor: root.tone
    }
    StableChange {
        visible: root.after.status !== undefined && root.after.status !== "no_debt"
        label: qsTr("Margin above the minimum")
        before: root.before.marginPercent ? qsTr("%1 points").arg(T.group(root.before.marginPercent)) : ""
        after: qsTr("%1 points").arg(T.group(root.after.marginPercent))
        afterColor: root.tone
    }
    StableChange {
        label: qsTr("Reaches the minimum if the redemption price hits")
        before: root.price(root.before)
        after: root.price(root.after)
    }
    StableChange {
        objectName: "stablePreviewFee"
        label: qsTr("Network fee in the network's own token, about")
        after: root.estimating ? qsTr("estimating") : root.fee === "" ? qsTr("not available") : T.owed(root.fee)
    }
    StableChange {
        objectName: "stablePreviewMost"
        visible: root.most !== ""
        label: qsTr("Network fee at most")
        after: T.owed(root.most)
    }
    Detail {
        objectName: "stablePreviewFeePayer"
        label: root.request && root.request.fromPrivate === true
            ? qsTr("Network fee paid by, except a first or last step that a private account pays") : qsTr("Network fee paid by")
        account: root.request && root.request.fromPrivate === true ? T.clean(root.request.ownerId)
            : root.backend ? T.clean(root.backend.feePayerId) : ""
    }
    Detail {
        objectName: "stablePreviewCollateralAccount"
        label: qsTr("Collateral account")
        account: root.request ? T.clean(root.request.userCollateralHoldingId) : ""
    }
    Detail {
        objectName: "stablePreviewStablecoinAccount"
        label: qsTr("Stablecoin account")
        account: root.request ? T.clean(root.request.userStablecoinHoldingId) : ""
    }
    Detail {
        objectName: "stablePreviewProgram"
        label: qsTr("Stablecoin program")
        account: T.clean(root.protocol.programId)
    }
    StableValue {
        objectName: "stablePreviewNetwork"
        label: qsTr("Network")
        value: root.backend ? T.clean(root.backend.sequencerAddr) || qsTr("inside this wallet") : ""
        full: root.backend ? T.clean(root.backend.sequencerAddr) : ""
    }

    LogosText {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        color: Theme.palette.textTertiary
        font.pixelSize: Theme.typography.secondaryText
        text: (root.feeNote === "" ? "" : root.feeNote + " ")
            + qsTr("Calculated for %1. The fee and the redemption price keep moving, so the values can differ slightly when the transaction goes through.")
                .arg(root.preview && root.preview.snapshot ? root.preview.snapshot.text : "")
    }
}
