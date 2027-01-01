import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls

import "StableText.js" as T

// What can cost a borrower their collateral, said before they lock any.
StableCard {
    id: root

    property var protocol: ({})

    title: qsTr("How you could lose collateral")

    component Point: LogosText {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        color: Theme.palette.textSecondary
        font.pixelSize: Theme.typography.primaryText
    }

    Point {
        color: Theme.palette.text
        text: qsTr("You lock collateral and mint stablecoins against it. The collateral must stay at least %1 of your debt, counted at the redemption price. The collateral's own market price plays no part in it. These push you toward that minimum even if you do nothing:")
            .arg(T.percent(root.protocol.minimumRatioPercent))
    }
    Point {
        text: "1.  " + qsTr("Your debt grows. The stability fee adds about %1 a year.").arg(T.percent(root.protocol.stabilityFeePerYearPercent))
    }
    Point {
        text: "2.  " + qsTr("The redemption price can rise. It is what the protocol counts each stablecoin of debt at, and it is now changing by %1 a year.").arg(T.percent(root.protocol.redemptionRatePerYearPercent))
    }
    Point {
        text: "3.  " + qsTr("The protocol's administrator can raise the minimum and the stability fee, change how strongly the redemption rate reacts, and replace the price feed. Nobody has to ask you.")
    }
    Point {
        objectName: "stableRiskClosing"
        color: Theme.palette.text
        text: qsTr("Closing costs more stablecoins than you minted, because the fee is added to the debt. You have to get the difference from somebody else.")
    }
    Point {
        color: Theme.palette.text
        text: root.protocol.liquidation ? qsTr("Below the minimum you can't mint or withdraw until you repay or add collateral. Below %1 anybody can liquidate the position: all its collateral is taken, some is paid to them and some is sold to clear the debt. What is left you can claim.").arg(T.percent(root.protocol.liquidation.ratioPercent))
            : qsTr("Below the minimum you can't mint or withdraw until you repay or add collateral. This stablecoin's program can't take collateral yet. Once liquidation is added, collateral of a position below its ratio can be sold to clear its debt.")
    }
}
