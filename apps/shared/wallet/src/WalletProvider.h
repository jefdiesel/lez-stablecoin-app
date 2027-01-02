#pragma once

#include <QString>
#include <QVector>

#include <functional>

enum class WalletFailure {
    None,
    WalletMissing,
    WalletUnavailable,
    OpenFailed,
    // The storage is encrypted and no password, or a wrong one, was given.
    WrongPassword,
    CreateFailed,
    SaveFailed,
    ReadFailed,
    CapabilityUnavailable,
    // There is a wallet already. A restore never replaces one.
    WalletExists,
    InvalidPhrase,
    // The phrase was read, but the chain couldn't be searched to the end.
    RestoreFailed,
    // An earlier try left the wallet open with another password; only a new start closes it.
    RestartNeeded,
    // Another app or another running copy of it is restoring a wallet in the same place.
    RestoreRunning,
    // A restore found everything. The open wallet only knows the address it was restored
    // through, so it can be used after the next start.
    ReopenNeeded,
    OtherPhrase,
    // A wallet whose restore didn't get to the end, or whose phrase was never shown.
    Unfinished,
    // Nobody said that they have the phrase of this wallet, as when Basecamp ended with it on the screen.
    PhraseUnconfirmed,
    // Nothing can be written beside the wallet: a full disk, or a folder of somebody else.
    FolderUnwritable,
};

QString walletFailureCode(WalletFailure failure);

struct WalletPaths {
    QString config;
    QString storage;
    // Empty for an unencrypted storage.
    QString password;
    bool requirePasswordCheck = false;
    // Making a wallet: whoever asks was told that the phrase of the one here was never confirmed,
    // and wants another. That one is kept under another name.
    bool replaceUnconfirmed = false;
};

struct WalletAccountRead {
    QString accountId;
    QString status = QStringLiteral("read_failed");
    // The native balance, a little-endian u128.
    QString balanceHex;

    bool ok() const { return status == QStringLiteral("ok"); }
};

struct WalletAccount {
    QString address;
    QString balance;
    bool isPublic = true;
};

// The smallest fee reserve LEZ admits a wallet-built public transaction with:
// the wallet's 2,000,000 gas limit and one data byte at the minimum base fees
// (8). A balance below it can never pay; one above may still fall short when
// base fees rise or a transaction carries more data.
inline constexpr char MIN_FEE_RESERVE[] = "16000008";

// Compares u128 decimal strings without narrowing them.
bool balanceLess(QString left, QString right);

// Marks a storage whose restore didn't get to the end. It isn't the user's wallet yet.
QString unfinishedRestorePath(const QString& storage);
// Held while a wallet is being restored there.
QString restoreLockPath(const QString& storage);
// Beside a new wallet from before its phrase is shown until somebody says that they have it.
QString unconfirmedPhrasePath(const QString& storage);
// There is a wallet with such a note.
bool phraseIsUnconfirmed(const QString& storage);
// The settings a wallet is restored with. They exist for a moment, and name an address that is
// gone after the restore.
QString restoreSettingsPath(const QString& storage);
// Removes such settings if the app was ended in that moment, unless a restore is running.
void removeRestoreSettings(const QString& storage);

// Overwrites a text that must not stay in memory, for everybody who shares its storage, and
// empties it. Only for the last user of a text that isn't built into the program.
void wipe(QString& secret);

// The phrase in small letters with one space between words, in storage of its own.
QString tidyPhrase(const QString& phrase);

// What is wrong with a recovery phrase: phrase_length, phrase_word:<which one, from 1>,
// phrase_checksum, or nothing. The phrase itself is never in the answer.
QString recoveryPhraseProblem(const QString& phrase);

// A public account whose balance covers the fee-payer selection floor.
bool canPayFees(const WalletAccount& account, const QString& minimumBalance);

struct WalletSyncProgress {
    bool known = false;
    quint64 currentBlock = 0;
    quint64 targetBlock = 0;
    quint64 remainingBlocks = 0;
};

struct WalletSnapshot {
    WalletFailure failure = WalletFailure::None;
    QVector<WalletAccount> accounts;
    QVector<WalletAccountRead> publicAccountReads;
    quint64 lastSyncedBlock = 0;
    quint64 currentBlockHeight = 0;
    QString sequencerAddress;

    bool ok() const { return failure == WalletFailure::None; }
};

struct WalletSession {
    WalletFailure failure = WalletFailure::None;
    WalletSnapshot snapshot;
    bool adopted = false;

    bool ok() const { return failure == WalletFailure::None; }
};

struct WalletCreation {
    WalletFailure failure = WalletFailure::None;
    QString mnemonic;
    WalletSnapshot snapshot;

    bool ok() const { return failure == WalletFailure::None; }
};

struct WalletAccountCreation {
    WalletFailure failure = WalletFailure::None;
    QString accountId;
    WalletAccountRead publicAccount;
    WalletSnapshot snapshot;

    bool ok() const { return failure == WalletFailure::None; }
};

class WalletProvider {
public:
    using SessionCallback = std::function<void(WalletSession)>;
    using SnapshotCallback = std::function<void(WalletSnapshot)>;
    using HeightCallback = std::function<void(qint64)>;
    using ProgressCallback = std::function<void(WalletSyncProgress)>;
    using RestoreCallback = std::function<void(WalletFailure)>;

    virtual ~WalletProvider() = default;

    virtual WalletSession connect(const WalletPaths& paths) = 0;
    virtual void connectAsync(const WalletPaths& paths,
                              SessionCallback callback,
                              ProgressCallback progress = {}) = 0;
    virtual WalletCreation createWallet(const WalletPaths& paths,
                                        const QString& password) = 0;
    // The person has the phrase of the wallet made here. Fails while another copy is still showing it,
    // or if the note can't be removed.
    virtual WalletFailure confirmPhrase(const WalletPaths& paths) = 0;
    // How many layers the last restore searched. It ends after 2^(layers - 2) unused accounts in a row.
    virtual unsigned searchedDepth() const { return 0; }
    // Makes the wallet of a recovery phrase and finds its accounts on the chain, which reads
    // every block: many minutes, in which the wallet answers nothing else. lez_core can't go on
    // with a search that stopped, so that one starts at the first block again.
    virtual void restoreWalletAsync(const WalletPaths&, const QString& /*password*/,
                                    const QString& /*mnemonic*/, RestoreCallback callback,
                                    ProgressCallback = {})
    {
        callback(WalletFailure::CapabilityUnavailable);
    }
    virtual WalletSnapshot snapshot(bool forceRefresh = false) = 0;
    virtual void snapshotAsync(bool forceRefresh,
                                SnapshotCallback callback,
                                ProgressCallback progress = {}) = 0;
    // The sequencer's current block height without syncing the wallet; -1 when unknown.
    virtual void currentBlockHeightAsync(HeightCallback callback) = 0;
    virtual void clearSnapshot() = 0;
    virtual WalletAccountCreation createAccount(bool isPublic) = 0;
    virtual WalletAccountRead readPublicAccount(const QString& accountId) const = 0;
    virtual void disconnect() = 0;
};
