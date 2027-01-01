import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls

import "StableText.js" as T

// Ratio, minimum and margin, always the three together. The bar starts at the minimum
// and ends at twice the minimum: an empty bar means nothing is left.
ColumnLayout {
    id: root

    property var standing: ({})
    property bool compact: false

    readonly property string status: T.clean(standing.status)
    readonly property bool hasDebt: status !== "" && status !== "no_debt"
    readonly property color tone: status === "below_minimum" ? Theme.palette.error
        : status === "warning" ? Theme.palette.warning
        : Theme.palette.success

    spacing: Theme.spacing.small

    Flow {
        Layout.fillWidth: true
        spacing: Theme.spacing.medium

        LogosText {
            objectName: "stableRatio"
            text: root.hasDebt ? T.percent(root.standing.ratioPercent) : qsTr("No debt")
            font.pixelSize: root.compact ? Theme.typography.panelTitleText : Theme.typography.titleText
            font.weight: Theme.typography.weightBold
            color: root.hasDebt ? root.tone : Theme.palette.text
            Accessible.name: qsTr("Collateral ratio %1").arg(text)
        }

        LogosBadge {
            visible: root.hasDebt
            text: T.statusTitle(root.standing)
            color: root.tone
        }
    }

    Rectangle {
        Layout.fillWidth: true
        visible: root.hasDebt
        implicitHeight: 8
        radius: height / 2
        color: Theme.palette.surface

        Rectangle {
            height: parent.height
            radius: parent.radius
            width: Math.max(parent.height, parent.width * T.barPosition(root.standing.ratioPercent, root.standing.minimumRatioPercent))
            color: root.tone
        }
    }

    LogosText {
        Layout.fillWidth: true
        objectName: "stableMargin"
        wrapMode: Text.WordWrap
        color: Theme.palette.textSecondary
        font.pixelSize: Theme.typography.primaryText
        text: !root.hasDebt
            ? (String(root.standing.collateralAmount) === "0"
                ? qsTr("Nothing is owed, and no collateral is locked.")
                : qsTr("Nothing is owed, so this collateral is not at risk."))
            : root.status === "below_minimum"
                ? qsTr("Minimum %1. This position is %2 points below it.")
                    .arg(T.percent(root.standing.minimumRatioPercent)).arg(T.group(root.standing.marginPercent).replace("-", ""))
                : qsTr("Minimum %1. Margin: %2 points above it.")
                    .arg(T.percent(root.standing.minimumRatioPercent)).arg(T.group(root.standing.marginPercent))
    }
}
