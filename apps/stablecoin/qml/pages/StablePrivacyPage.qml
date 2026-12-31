pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls
import Logos.Layouts

import "../parts"
import "../parts/StableText.js" as T

// What the wallet holds privately, how to get something there, and what each step shows.
ColumnLayout {
    id: root

    property string windowClass: "desktop"
    property var backend: null
    property var runtime: null

    signal started()

    readonly property var funds: backend ? backend.privateFunds : ({})
    readonly property bool known: funds.native !== undefined
    readonly property bool busy: backend !== null && (backend.flow.state === "running" || backend.flow.state === "unknown")

    spacing: Theme.spacing.large

    component Say: LogosText {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        color: Theme.palette.textSecondary
    }

    LogosStateView {
        iconSource: ""
        Layout.fillWidth: true
        Layout.preferredHeight: 200
        visible: root.backend === null || !root.backend.isWalletOpen
        title: qsTr("Connect a wallet to see its private accounts")
        message: qsTr("Use the wallet button at the top.")
    }

    GridLayout {
        Layout.fillWidth: true
        visible: root.backend !== null && root.backend.isWalletOpen
        columns: root.windowClass === "desktop" ? 2 : 1
        columnSpacing: Theme.spacing.large
        rowSpacing: Theme.spacing.large

        ColumnLayout {
            Layout.alignment: Qt.AlignTop
            Layout.fillWidth: true
            Layout.preferredWidth: 540
            spacing: Theme.spacing.large

            StableCard {
                objectName: "stablePrivateFunds"
                title: qsTr("In your private accounts")
                LogosSpinner {
                    visible: !root.known && T.clean(root.backend ? root.backend.privateError : "") === ""
                    running: visible
                    Accessible.name: qsTr("Reading your private accounts")
                }
                StableValue {
                    visible: root.known
                    objectName: "stablePrivateCollateral"
                    label: qsTr("Collateral")
                    value: T.amount(root.funds.collateral)
                    full: T.clean(root.funds.collateral)
                }
                StableValue {
                    visible: root.known
                    objectName: "stablePrivateStablecoins"
                    label: qsTr("Stablecoins")
                    value: T.amount(root.funds.stablecoin)
                    full: T.clean(root.funds.stablecoin)
                }
                StableValue {
                    visible: root.known
                    objectName: "stablePrivateNative"
                    label: qsTr("Network token, for fees")
                    value: T.amount(root.funds.native)
                    full: T.clean(root.funds.native)
                }
                LogosNotice {
                    Layout.fillWidth: true
                    shown: root.backend !== null && T.clean(root.backend.privateError) !== ""
                    severity: LogosNotice.Warning
                    message: root.backend ? T.explain(root.backend.privateError) : ""
                }
            }

            StableCard {
                objectName: "stablePublicFunds"
                visible: root.known && (root.funds.exposed || []).length > 0
                title: qsTr("In your public accounts")
                Say { text: qsTr("Anyone can see these. Moving something names the private account it goes to, once. Spending from that account later doesn't.") }

                Repeater {
                    model: root.funds.exposed || []
                    ColumnLayout {
                        id: account
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: Theme.spacing.small

                        StableValue {
                            label: qsTr("Account")
                            value: T.shortId(account.modelData.id)
                            full: T.clean(account.modelData.id)
                        }
                        Repeater {
                            model: ["collateral", "stablecoin", "native"]
                            StableHide {
                                required property string modelData
                                asset: modelData
                                ownerId: T.clean(account.modelData.id)
                                balance: T.clean(account.modelData[modelData])
                                backend: root.backend
                                runtime: root.runtime
                                blocked: root.busy
                                onStarted: root.started()
                            }
                        }
                    }
                }
            }
        }

        StableCard {
            objectName: "stablePrivacyTable"
            Layout.alignment: Qt.AlignTop
            Layout.fillWidth: true
            Layout.preferredWidth: 540
            title: qsTr("What others can see")
            Say {
                color: Theme.palette.text
                text: qsTr("A position is always public: its account, collateral, debt, every change and when it was made. The private way hides whose it is, not what it is.")
            }
            Repeater {
                model: [
                    [qsTr("Hidden"), qsTr("Which private account the collateral, the stablecoins and the fees came from, and what that account holds.")],
                    [qsTr("Visible"), qsTr("That the same amount arrived just before the position was opened. Few people use private transactions today, so equal amounts and close times can point to you.")],
                    [qsTr("Visible"), qsTr("The new private accounts that minted stablecoins and returned collateral go to. They are used for one position only, and what you do with them later doesn't name them.")],
                    [qsTr("Visible"), qsTr("That all transactions of one position belong together, closing included.")],
                    [qsTr("Visible to your node"), qsTr("The network node this wallet asks sees your internet address and which public accounts you ask about. Run your own to avoid that.")],
                    [qsTr("Not hidden"), qsTr("If a private account got its money from a public account of yours shortly before, that move is public. Wait, and move other amounts than you lock.")]
                ]
                ColumnLayout {
                    id: line
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: Theme.spacing.tiny
                    LogosText {
                        Layout.fillWidth: true
                        text: line.modelData[0]
                        font.weight: Theme.typography.weightBold
                    }
                    Say { text: line.modelData[1] }
                }
            }
        }
    }
}
