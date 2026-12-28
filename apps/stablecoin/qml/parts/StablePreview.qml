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
    property string feeNote: ""
    property bool estimating: false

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
        before: T.amount(root.before.collateralAmount)
        after: T.amount(root.after.collateralAmount)
    }
    StableChange {
        label: qsTr("Debt, fee included")
        before: T.amount(root.before.debtAmount)
        after: T.amount(root.after.debtAmount)
    }
    StableChange {
        objectName: "stablePreviewRatio"
        label: qsTr("Ratio (minimum %1)").arg(T.percent(root.after.minimumRatioPercent))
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
        label: qsTr("Network fee, estimated")
        after: root.estimating ? qsTr("estimating") : root.fee === "" ? qsTr("not available") : T.amount(root.fee)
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
