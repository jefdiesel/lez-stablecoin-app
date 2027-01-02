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
                // The wallet has no way to say how much that is.
                Say {
                    objectName: "stablePrivateNativeLater"
                    visible: root.known
                    text: qsTr("The network gives part of each fee back. That part shows here only after the same account's next payment.")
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
                Say { text: qsTr("Anyone can see these. Moving something shows this account, the amount and the private account it goes to. Spending from that account later doesn't name it.") }

                Repeater {
                    // By number, so that a new reading doesn't make the rows anew and take away what
                    // somebody is looking at.
                    model: (root.funds.exposed || []).length
                    ColumnLayout {
                        id: account
                        required property int index
                        readonly property var modelData: (root.funds.exposed || [])[index] || ({})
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
                text: qsTr("A position is always public: its account, collateral, debt, every change and when it was made. The private way leaves your other accounts out of it.")
            }
            Repeater {
                model: [
                    [qsTr("Not shown"), qsTr("Which private accounts the collateral, the repaid stablecoins and the fees came from, and what they hold. One exception: if a private account is emptied, the amount shown is what it held. That happens with Max, and when one account isn't enough and the next is used too. If an account with little pays for the fees, the position gets less for later ones, and that shows.")],
                    [qsTr("Shown"), qsTr("That all transactions of one position belong together, from opening to closing. Each names the position's account. Repaying also names a second public account made for it.")],
                    [qsTr("Shown"), qsTr("The ID of every private account that receives something: minted stablecoins, returned collateral, unused fees. The app makes new ones for each position and uses them again for that position, so its withdrawals can be tied to each other. Spending from them later doesn't name them.")],
                    [qsTr("Amounts and times"), qsTr("Each amount shows when it reaches the position and when it leaves. If a public account of yours moved a similar amount to private shortly before, or receives one shortly after, people can guess that the position is yours. Few people use private transactions today, which makes the guess easier. Waiting and using other amounts helps, but doesn't rule it out.")],
                    [qsTr("Without private money for fees"), qsTr("If no private account can pay a fee, the public account pays it itself. When a position closes that way, the unused part stays on its account, where anyone can see it. The app says how much and where. Sending it to a public account of yours shows that both are yours.")],
                    [qsTr("This device"), qsTr("The app keeps a note of which accounts belong to which position. The note isn't encrypted, so whoever can read your files can read it. It holds no keys.")],
                    [qsTr("Other apps"), qsTr("They share this wallet but not the note. If one of them pays a fee from a position's account, the two are tied together in public. Look at the fee payer there first.")],
                    [qsTr("Your network node"), qsTr("Whoever runs it sees your internet address and all your public accounts together. For each private transaction it can also tell which earlier private payment is being spent, and that it came from you. When you restore a wallet, it is asked about public accounts you haven't used yet, so it knows them beforehand. What is said above holds for everybody else. Running your own node avoids this, but doesn't undo what another one has seen: set it up before you restore.")]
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
