pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls
import Logos.Layouts
import Logos.Wallet

// The app's bar with the wallet control, over the tabs.
Item {
    id: root

    property int currentIndex: 0
    property var backend: null
    property var accountModel: null
    property var runtime: null

    implicitHeight: column.implicitHeight

    onCurrentIndexChanged: if (tabBar.currentIndex !== root.currentIndex) tabBar.currentIndex = root.currentIndex

    ColumnLayout {
        id: column
        anchors.fill: parent
        spacing: 0

        LogosPageBar {
            id: pageBar
            Layout.fillWidth: true
            title: qsTr("Stablecoin")
            actions: [
                WalletControl {
                    objectName: "stableWalletControl"
                    compact: pageBar.phone
                    wallet: root.backend
                    accountModel: root.accountModel
                    viewportWidth: root.width
                    watchCall: function(result, success, failure) {
                        root.runtime.watch(result, success, failure)
                    }
                }
            ]
        }

        LogosTabBar {
            id: tabBar
            Layout.fillWidth: true
            currentIndex: 0
            // TabBar sets its own currentIndex on a click.
            onCurrentIndexChanged: if (root.currentIndex !== tabBar.currentIndex) root.currentIndex = tabBar.currentIndex

            LogosTabButton {
                objectName: "stablePositionsTab"
                text: qsTr("Positions")
                Accessible.name: qsTr("Open %1").arg(text)
            }
            LogosTabButton {
                objectName: "stablePrivacyTab"
                text: qsTr("Privacy")
                Accessible.name: qsTr("Open %1").arg(text)
            }
            LogosTabButton {
                objectName: "stableProtocolTab"
                text: qsTr("Protocol")
                Accessible.name: qsTr("Open %1").arg(text)
            }
        }
    }
}
