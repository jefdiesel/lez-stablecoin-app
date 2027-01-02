import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls
import Logos.Layouts

// Creates a wallet, then shows its recovery phrase until the user says it is
// backed up. Or makes the wallet of a phrase the user has. Nothing closes it
// while it works or while the phrase shows.
LogosDialog {
    id: root

    property string walletHome: ""
    property string mnemonic: ""
    // Why creating the wallet failed; the fields' own errors are apart.
    property string errorText: ""
    property string passwordError: ""
    property string confirmError: ""
    property bool busy: false
    property bool syncing: false
    property bool syncProgressKnown: false
    property int syncCurrentBlock: 0
    property int syncTargetBlock: 0
    property int syncRemainingBlocks: 0
    property string syncError: ""

    // Whether the app can restore a wallet, and why it last couldn't.
    property bool canRestore: false
    property string restoreError: ""
    property bool restoreMode: false
    property bool restoring: false
    property string phraseError: ""

    readonly property bool showingPhrase: root.mnemonic.length > 0

    signal createRequested(string password)
    // Without a password: search the wallet that was just found deeper.
    signal restoreRequested(string password, string phrase)
    signal copyRequested(string text)
    signal cancelSyncRequested()
    // The phrase is written down, or the wallet is opened without it.
    signal phraseConfirmed()
    // Nobody confirmed the phrase of the wallet here, as when Basecamp ended while it was shown.
    property bool unconfirmed: false

    function tryCreate() {
        root.errorText = ""
        root.phraseError = root.restoreMode && phraseField.text.trim() === "" ? qsTr("Enter your recovery phrase.") : ""
        root.passwordError = root.deeper ? "" : passwordField.text.length === 0 ? qsTr("Password cannot be empty.") : ""
        root.confirmError = !root.deeper && root.passwordError.length === 0 && passwordField.text !== confirmField.text
            ? qsTr("Passwords do not match.") : ""
        if (root.passwordError.length > 0 || root.confirmError.length > 0 || root.phraseError.length > 0)
            return
        if (root.restoreMode)
            root.restoreRequested(root.deeper ? "" : passwordField.text, phraseField.text)
        else
            root.createRequested(passwordField.text)
    }

    // The phrase isn't kept longer than it is used.
    function forgetPhrase() {
        phraseField.text = ""
        phraseShown.checked = false
    }

    function explainRestore(code) {
        if (code.startsWith("phrase_word:"))
            return qsTr("Word %1 isn't a recovery word. Check its spelling.").arg(code.slice(12))
        switch (code.split(":")[0]) {
        case "phrase_length": return qsTr("A recovery phrase has 12, 15, 18, 21 or 24 words, with a space between them.")
        case "": return ""
        case "save_failed": return qsTr("The wallet could not be saved on this computer. These words are all there is of it: write them down. Then make room on the disk, start Basecamp again and restore the wallet from them.")
        case "folder_unwritable": return qsTr("Nothing can be written to the wallet's folder, so nothing was changed. Make room on the disk, or check that the folder is yours, then try again.")
        case "phrase_unconfirmed": return qsTr("Nobody confirmed that the recovery phrase of this wallet was written down, and it can't be shown again. Without it, everything in this wallet is lost if this computer breaks.")
        case "restore_unfinished": return qsTr("The last wallet here wasn't finished. Restore it from your phrase, or create a new one.")
        case "phrase_checksum":
        case "invalid_phrase": return qsTr("This isn't a valid recovery phrase. Check the words and their order.")
        case "wallet_exists": return qsTr("There is a wallet here already, so nothing was changed.")
        case "restart_needed": return qsTr("A wallet that wasn't finished is still open. Quit Basecamp and open it again, then try once more.")
        case "restore_running": return qsTr("Another app or another copy of Basecamp is making or restoring a wallet here. Wait until it is done.")
        case "reopen_needed": return qsTr("Quit Basecamp and open it again, then unlock the wallet with its new password. Until then it can't send or show anything, here or in other apps.")
        case "other_phrase": return qsTr("This is another phrase than the one of this wallet. Nothing was changed.")
        case "restore_failed": return qsTr("The search for your accounts stopped. Nothing is lost: check your connection and start again.")
        case "capability_unavailable": return qsTr("This app can't restore a wallet.")
        default: return qsTr("The wallet could not be restored.")
        }
    }
    function restoreRefused() {
        root.forgetPhrase()
        root.errorText = root.explainRestore(root.restoreError)
    }
    // Everything was found, and the wallet waits for the next start.
    readonly property bool restored: root.restoreMode && root.restoreError.startsWith("reopen_needed")
    onRestoreErrorChanged: {
        if (!root.opened || !root.restoreMode || root.restoreError === "")
            return
        if (root.restoreError.startsWith("reopen_needed")) {
            root.depth = Number(root.restoreError.split(":")[1]) || 7
            root.deeper = false
            return
        }
        // What a deeper search left undone is a restore from the start.
        if (root.deeper && ["restore_failed", "restart_needed"].indexOf(root.restoreError) >= 0)
            root.deeper = false
        root.restoreRefused()
    }
    // Somebody misses an account. A search ends when this many in a row were never used.
    property bool deeper: false
    // How many layers the last search had, and the next one would have, as in LogosWalletProvider.
    property int depth: 7
    readonly property int deepest: 13
    readonly property int nextDepth: Math.min(Math.max(root.depth + 2, 9), root.deepest)
    function unusedInARow(layers) { return Number(Math.pow(2, layers - 2)).toLocaleString(Qt.locale("en_US"), "f", 0) }
    onRestoringChanged: {
        if (!root.restoring)
            return
        root.forgetPhrase()
        passwordField.text = ""
        confirmField.text = ""
        root.firstBlock = -1
        root.timeLeft = ""
    }

    // How long the rest takes at the speed of this search so far.
    property int firstBlock: -1
    property double firstAt: 0
    property string timeLeft: ""
    property var now: function() { return Date.now() }
    onSyncCurrentBlockChanged: {
        if (!root.restoring || !root.syncProgressKnown)
            return
        // A deeper search starts at the first block again.
        if (root.firstBlock < 0 || root.syncCurrentBlock < root.firstBlock) {
            root.firstBlock = root.syncCurrentBlock
            root.firstAt = root.now()
            root.timeLeft = ""
            return
        }
        const seconds = (root.now() - root.firstAt) / 1000
        const read = root.syncCurrentBlock - root.firstBlock
        if (seconds < 30 || read <= 0)
            return
        const minutes = Math.ceil((root.syncTargetBlock - root.syncCurrentBlock) * seconds / read / 60)
        root.timeLeft = minutes <= 1 ? qsTr("About a minute left.") : qsTr("About %1 minutes left.").arg(minutes)
    }

    parent: Overlay.overlay
    title: root.showingPhrase ? qsTr("Back up recovery phrase")
         : root.unconfirmed ? qsTr("Recovery phrase not confirmed")
         : root.restoreMode ? qsTr("Restore wallet") : qsTr("Create wallet")
    preferredWidth: 420
    fullPage: true
    closePolicy: root.busy || root.restoring || root.showingPhrase
        ? Popup.NoAutoClose
        : Popup.CloseOnEscape | Popup.CloseOnPressOutside

    onAboutToShow: {
        passwordField.text = ""
        confirmField.text = ""
        acknowledgement.checked = false
        root.forgetPhrase()
        root.phraseError = ""
        root.passwordError = ""
        root.confirmError = ""
        root.mnemonic = ""
        root.deeper = false
        root.depth = 7
        root.unconfirmed = root.restoreError === "phrase_unconfirmed"
        root.restoreMode = root.canRestore && root.restoreError === "restore_unfinished"
        root.errorText = root.restoreMode ? root.explainRestore(root.restoreError) : ""
    }
    onClosed: {
        root.forgetPhrase()
        root.mnemonic = ""
        passwordField.text = ""
        confirmField.text = ""
    }
    onOpened: passwordField.forceActiveFocus()

    body: ColumnLayout {
        spacing: Theme.spacing.large

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing.large
            visible: !root.unconfirmed && !root.showingPhrase && !root.restoring && (!root.restored || root.deeper)

            LogosText {
                Layout.fillWidth: true
                text: root.deeper
                    ? qsTr("Looks further, until %1 accounts in a row were never used. It reads the whole chain again and takes several times as long as the first search. If it is cut off, you start again from your phrase.")
                        .arg(root.unusedInARow(root.nextDepth))
                    : root.restoreMode
                    ? qsTr("Restoring downloads the whole chain. At the end of 2026 that was 1.5 GB and about 25 minutes on the public testnet, and it grows. The time left is shown after half a minute. If Basecamp is closed meanwhile, it starts over. The network node is asked about all public accounts of this phrase, also ones you'll only use later. For privacy, set up your own node first.")
                    : root.walletHome.length > 0
                    ? qsTr("Wallet will be stored at %1").arg(root.walletHome)
                    : qsTr("Wallet will use default storage")
                color: Theme.palette.textSecondary
                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
            }

            LogosFormField {
                Layout.fillWidth: true
                visible: root.restoreMode
                label: qsTr("Recovery phrase")
                error: root.phraseError

                LogosTextField {
                    id: phraseField
                    objectName: "walletPhraseField"
                    textInput.Accessible.name: phraseField.Accessible.name
                    textInput.Accessible.description: phraseField.Accessible.description
                    textInput.inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                    placeholderText: qsTr("Your words, in order")
                    // Hidden, it can't be copied from the field either.
                    echoMode: phraseShown.checked ? TextInput.Normal : TextInput.Password
                    enabled: !root.busy
                }
            }

            LogosCheckbox {
                id: phraseShown
                objectName: "walletPhraseShown"
                Layout.fillWidth: true
                visible: root.restoreMode
                text: qsTr("Show the words")
            }

            LogosFormField {
                Layout.fillWidth: true
                visible: !root.deeper
                label: root.restoreMode ? qsTr("New password") : qsTr("Password")
                error: root.passwordError

                LogosTextField {
                    id: passwordField
                    objectName: "walletPasswordField"
                    textInput.Accessible.name: passwordField.Accessible.name
                    textInput.Accessible.description: passwordField.Accessible.description
                    placeholderText: qsTr("Password")
                    echoMode: TextInput.Password
                    enabled: !root.busy
                    Keys.onReturnPressed: root.tryCreate()
                }
            }

            LogosFormField {
                Layout.fillWidth: true
                visible: !root.deeper
                label: qsTr("Confirm password")
                error: root.confirmError

                LogosTextField {
                    id: confirmField
                    objectName: "walletConfirmPasswordField"
                    textInput.Accessible.name: confirmField.Accessible.name
                    textInput.Accessible.description: confirmField.Accessible.description
                    placeholderText: qsTr("Confirm password")
                    echoMode: TextInput.Password
                    enabled: !root.busy
                    Keys.onReturnPressed: root.tryCreate()
                }
            }

            LogosNotice {
                objectName: "walletCreateError"
                Layout.fillWidth: true
                shown: root.errorText.length > 0
                severity: LogosNotice.Error
                message: root.errorText
            }

            LogosButton {
                objectName: "walletRestoreModeButton"
                Layout.fillWidth: true
                visible: root.canRestore && !root.deeper
                enabled: !root.busy
                text: root.restoreMode ? qsTr("Create a new wallet instead") : qsTr("I have a recovery phrase")
                onClicked: {
                    root.restoreMode = !root.restoreMode
                    root.forgetPhrase()
                    root.errorText = ""
                    root.phraseError = ""
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing.large
            visible: root.unconfirmed

            LogosText {
                objectName: "walletUnconfirmedText"
                Layout.fillWidth: true
                text: root.explainRestore("phrase_unconfirmed")
                wrapMode: Text.WordWrap
            }
            LogosText {
                Layout.fillWidth: true
                text: qsTr("If you have the words, open it. If you don't, create a new wallet: this one stays in the same folder under another name. Is there something in it already? Then open it and send that to a wallet whose words you have.")
                color: Theme.palette.textSecondary
                wrapMode: Text.WordWrap
            }
            LogosNotice {
                objectName: "walletUnconfirmedError"
                Layout.fillWidth: true
                shown: root.errorText.length > 0
                severity: LogosNotice.Error
                message: root.errorText
            }
            LogosButton {
                objectName: "walletReplaceButton"
                Layout.fillWidth: true
                text: qsTr("Create a new wallet")
                onClicked: {
                    root.errorText = ""
                    root.unconfirmed = false
                    passwordField.forceActiveFocus()
                }
            }
        }

        LogosNotice {
            objectName: "walletRestoring"
            Layout.fillWidth: true
            shown: root.restoring
            severity: LogosNotice.Info
            title: qsTr("Searching for your accounts")
            message: (root.syncProgressKnown
                ? qsTr("%1 of %2 blocks read.").arg(root.syncCurrentBlock).arg(root.syncTargetBlock)
                : qsTr("Starting.")) + (root.timeLeft !== "" ? " " + root.timeLeft : "") + " "
                + qsTr("Keep Basecamp open and this computer online: if this is cut off, it starts over.")
        }

        LogosNotice {
            objectName: "walletRestored"
            Layout.fillWidth: true
            shown: root.restored && !root.restoring && !root.deeper
            severity: LogosNotice.Success
            title: qsTr("The search is done")
            message: root.explainRestore("reopen_needed")
        }
        LogosText {
            objectName: "walletSearchedTo"
            Layout.fillWidth: true
            visible: root.restored && !root.restoring && !root.deeper
            text: qsTr("The search stopped where %1 accounts in a row were never used, for public and private accounts apart, or after 4,095 of each. An account after such a gap isn't found. Every valid phrase opens a wallet, so if yours seems empty after the restart, check the phrase.")
                .arg(root.unusedInARow(root.depth))
            color: Theme.palette.textSecondary
            wrapMode: Text.WordWrap
        }
        LogosButton {
            objectName: "walletSearchDeeperButton"
            Layout.fillWidth: true
            visible: root.restored && !root.restoring && !root.deeper && root.depth < root.deepest
            text: qsTr("Search deeper")
            onClicked: root.deeper = true
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing.large
            visible: root.showingPhrase

            LogosText {
                Layout.fillWidth: true
                text: qsTr("Write these words down in order. Anyone with this phrase can control this wallet.")
                color: Theme.palette.textSubtle
                wrapMode: Text.WordWrap
            }

            LogosFrame {
                Layout.fillWidth: true
                backgroundColor: Theme.palette.backgroundTertiary
                borderColor: Theme.palette.borderSubtle

                LogosText {
                    id: phraseLabel
                    objectName: "walletMnemonic"
                    width: parent.width
                    text: root.mnemonic
                    font.weight: Theme.typography.weightBold
                    wrapMode: Text.WordWrap
                }
            }

            LogosNotice {
                objectName: "walletSyncStatus"
                Layout.fillWidth: true
                shown: root.syncing || root.syncError.length > 0
                severity: root.syncError.length > 0 ? LogosNotice.Error : LogosNotice.Info
                // The status as text, for the tests.
                readonly property string text: message
                message: root.syncError === "save_failed" ? root.explainRestore(root.syncError)
                    : root.syncError.length > 0
                    ? qsTr("Synchronization failed: %1").arg(root.syncError)
                    : root.syncProgressKnown && root.syncTargetBlock > 0
                        ? qsTr("Synchronizing wallet: %1 / %2 (%3 blocks left)")
                            .arg(root.syncCurrentBlock)
                            .arg(root.syncTargetBlock)
                            .arg(root.syncRemainingBlocks)
                        : qsTr("Synchronizing wallet…")
            }

            LogosButton {
                objectName: "walletCancelSyncButton"
                Layout.fillWidth: true
                visible: root.syncing
                text: qsTr("Cancel synchronization")
                onClicked: root.cancelSyncRequested()
            }

            LogosButton {
                Layout.fillWidth: true
                text: qsTr("Copy recovery phrase")
                onClicked: root.copyRequested(root.mnemonic)
            }

            LogosText {
                objectName: "walletCopyWarning"
                Layout.fillWidth: true
                text: qsTr("A copy stays on the clipboard, where other programs can read it, until you copy something else.")
                color: Theme.palette.textSubtle
                wrapMode: Text.WordWrap
            }

            LogosCheckbox {
                id: acknowledgement
                objectName: "walletBackupAcknowledgement"
                Layout.fillWidth: true
                text: qsTr("I have safely backed up my recovery phrase")
            }
        }
    }

    leftActions: [
        LogosButton {
            visible: !root.showingPhrase && !root.restoring
            text: root.restored && !root.deeper ? qsTr("Close") : qsTr("Cancel")
            enabled: !root.busy
            onClicked: {
                root.forgetPhrase()
                if (root.restored && root.deeper)
                    root.deeper = false
                else
                    root.close()
            }
        }
    ]

    rightActions: [
        LogosButton {
            id: createButton
            objectName: "createWalletButton"
            visible: !root.unconfirmed && !root.showingPhrase && (!root.restored || root.deeper)
            variant: LogosButton.Variant.Primary
            text: root.restoring ? qsTr("Restoring...") : root.busy ? qsTr("Creating...")
                : root.deeper ? qsTr("Search deeper") : root.restoreMode ? qsTr("Restore wallet") : qsTr("Create wallet")
            enabled: !root.busy && !root.restoring
            onClicked: root.tryCreate()
        },
        LogosButton {
            objectName: "walletContinueButton"
            visible: root.showingPhrase
            variant: LogosButton.Variant.Primary
            text: qsTr("Continue")
            enabled: acknowledgement.checked
            onClicked: {
                root.phraseConfirmed()
                root.close()
            }
        },
        LogosButton {
            objectName: "walletOpenUnconfirmedButton"
            visible: root.unconfirmed
            variant: LogosButton.Variant.Primary
            text: qsTr("Open this wallet")
            enabled: !root.busy
            onClicked: root.phraseConfirmed()
        }
    ]
}
