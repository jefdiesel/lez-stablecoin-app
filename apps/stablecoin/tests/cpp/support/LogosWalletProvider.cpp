// The shared wallet's provider with a wallet that is always there: two accounts, open.
#include "LogosWalletProvider.h"

#include <QMap>

struct LogosWalletProvider::Impl {
};

// The tests set these.
QString walletSequencerAddress = QStringLiteral("http://127.0.0.1:1");
int walletAccountsCreated = 0;
// The network didn't answer for any balance. The wallet passes it on as an empty one.
bool walletBalancesUnread = false;
// Only the payer's, and whether the other account could pay as well.
bool walletPayerUnread = false;
bool walletMeFunded = false;
// Accounts besides the two, as the wallet lists them: whether each is public.
QMap<QString, bool> walletOthers;
// What a restore ends with.
WalletFailure walletRestoreEnd = WalletFailure::CapabilityUnavailable;
// It has more than the payer.
bool walletMeRich = false;

namespace {

WalletSnapshot opened()
{
    WalletSnapshot snapshot;
    snapshot.accounts = { { QStringLiteral("payer"), QStringLiteral("99999999999"), true },
                          { QStringLiteral("me"), QStringLiteral("0"), true } };
    for (auto other = walletOthers.cbegin(); other != walletOthers.cend(); ++other)
        snapshot.accounts << WalletAccount { other.key(), QStringLiteral("0"), other.value() };
    if (walletBalancesUnread)
        for (WalletAccount& account : snapshot.accounts)
            account.balance.clear();
    if (walletMeFunded)
        snapshot.accounts[1].balance = QStringLiteral("88888888888");
    if (walletMeRich)
        snapshot.accounts[1].balance = QStringLiteral("999999999999");
    if (walletPayerUnread)
        snapshot.accounts[0].balance.clear();
    snapshot.sequencerAddress = walletSequencerAddress;
    // No block is newer, so the wallet's own poll reads nothing again.
    snapshot.lastSyncedBlock = 1;
    return snapshot;
}

} // namespace

LogosWalletProvider::LogosWalletProvider(LogosAPI*) {}
LogosWalletProvider::LogosWalletProvider(LogosModules*) {}
LogosWalletProvider::~LogosWalletProvider() = default;
WalletSession LogosWalletProvider::connect(const WalletPaths&) { return { WalletFailure::None, opened(), false }; }
void LogosWalletProvider::connectAsync(const WalletPaths& paths, SessionCallback callback, ProgressCallback)
{
    callback(connect(paths));
}
WalletCreation LogosWalletProvider::createWallet(const WalletPaths&, const QString&) { return {}; }
WalletFailure LogosWalletProvider::confirmPhrase(const WalletPaths&) { return WalletFailure::None; }
unsigned LogosWalletProvider::searchedDepth() const { return 0; }

void LogosWalletProvider::restoreWalletAsync(const WalletPaths&, const QString&, const QString&,
                                             RestoreCallback callback, ProgressCallback)
{
    callback(walletRestoreEnd);
}
WalletSnapshot LogosWalletProvider::snapshot(bool) { return opened(); }
void LogosWalletProvider::snapshotAsync(bool, SnapshotCallback callback, ProgressCallback) { callback(opened()); }
void LogosWalletProvider::currentBlockHeightAsync(HeightCallback callback) { callback(1); }
void LogosWalletProvider::clearSnapshot() {}
WalletAccountCreation LogosWalletProvider::createAccount(bool isPublic)
{
    WalletAccountCreation created;
    created.accountId = QStringLiteral("fresh%1").arg(++walletAccountsCreated);
    walletOthers[created.accountId] = isPublic;
    created.publicAccount = { created.accountId, QStringLiteral("ok"), QString() };
    created.snapshot = opened();
    return created;
}
WalletAccountRead LogosWalletProvider::readPublicAccount(const QString& id) const { return { id, QStringLiteral("ok"), QString() }; }
void LogosWalletProvider::disconnect() {}
