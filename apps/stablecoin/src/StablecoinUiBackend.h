#ifndef STABLECOIN_UI_BACKEND_H
#define STABLECOIN_UI_BACKEND_H

#include <functional>
#include <memory>
#include <optional>

#include <QLockFile>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVariantList>
#include <QTimer>

#include "rep_StablecoinUiBackend_source.h"

#include "WalletAccountModel.h"
#include "logos_module_context.h"

class LogosAPI;
struct LogosModules;
class LogosWalletProvider;
class OperationFlow;
class WalletController;

// Source-side implementation of the Stablecoin UI view contract. Wallet lifecycle
// stays in the reusable shared wallet classes; position reads, previews,
// submissions and token accounts go to stablecoin_module.
// Runs as the core module stablecoin_ui_backend ("backend": "module").
class StablecoinUiBackend : public StablecoinUiBackendSimpleSource,
                       public LogosModuleContext {
    Q_OBJECT
    Q_PROPERTY(WalletAccountModel* accountModel READ accountModel CONSTANT)

public:
    explicit StablecoinUiBackend(QObject* parent = nullptr);
    ~StablecoinUiBackend() override;

    // modules() is live from here: builds the wallet.
    void onContextReady() override;

    WalletAccountModel* accountModel() const;

public slots:
    QString createAccountPublic() override;
    QString createAccountPrivate() override;
    void refreshAccounts() override;
    void refreshBalances() override;
    QString getBalance(QString accountIdHex, bool isPublic) override;
    QString createNewDefault(QString password) override;
    bool confirmRecoveryPhrase() override;
    bool restoreWallet(QString password, QString mnemonic) override;
    QString createNew(QString configPath, QString storagePath, QString password) override;
    bool openExisting() override;
    bool openExistingWithPassword(QString password) override;
    void cancelSync() override;
    void disconnectWallet() override;
    bool setFeePayer(QString accountId) override;

    void refreshProtocol() override;
    bool setWarningMargin(QString percentagePoints) override;
    QString prepareOwner() override;
    QVariantMap previewOperation(QVariantMap request) override;
    QVariantMap estimateFee(QVariantMap request) override;
    QVariantMap projectPosition(QString ownerId, QString horizonMilliseconds) override;
    QVariantMap startOperation(QVariantMap request) override;
    QVariantMap previewClaim(QVariantMap request) override;
    void lookForLiquidations(bool on) override;
    void dismissFlow() override;
    void stopWaiting() override;
    void dismissEarlier(QString recordId) override;
    bool dismissUnfinished(QString ownerId) override;
    void setRecordsAside() override;

private:
    // Does it, or says why it can't: records_busy or aside_failed.
    QString asideFailure();
    void syncWalletState();
    void readHoldings();
    // Whether the positions were read after the last settled transaction; if not, reads
    // again soon, and after a while says it can't tell and stops standing in the way.
    void checkCaughtUp();
    void forgetAwaited();
    // Where records of sent transactions of this wallet, program and network are kept.
    // Empty while one of the three isn't known.
    QString recordKey() const;
    static QString walletKey(const QString& storage);
    // The note of a running restore, until it is known whether it made a wallet.
    QString m_restoreMark;
    void dropRestoreMark();
    // Fills in `records`, or says why it can't: records_unread, records_denied or
    // records_damaged. If any part of the file is damaged it may be this wallet's.
    static QString savedRecords(const QString& key, QVariantMap& records);
    // Changes them for all running copies of the app at once. Empty if they were written,
    // or an error code. Forgets marks that have served their time as well.
    static QString changeRecords(const QString& key, const std::function<void(QVariantMap&)>& change);
    static QString saveRecord(const QVariantMap& context, const QVariantMap& record);
    // Takes up a transaction that isn't settled. Until this has worked, nothing is sent:
    // not knowing of one is not the same as there being none. Tries again by itself.
    bool readRecords();
    void showEarlier(const QVariantMap& records);
    // Drops transactions the user stopped waiting for that can't go through any more.
    bool checkEarlier();
    QVariantMap signerNonces(const QVariantMap& context);
    // The request with the risk settings every read takes.
    QVariantMap withSettings(QVariantMap request) const;
    // Why nothing can be submitted, or empty.
    QString submitBlocker() const;
    // The account that pays the network fee: the one the user chose or was shown last, as
    // long as its balance is only unread, and otherwise the shared wallet's choice.
    QString feePayer() const;
    // Whether the balance of a public account couldn't be read: of any, or of this one.
    bool isBalanceUnread(const QString& accountId = {}) const;
    QStringList stepsFor(const QVariantMap& request) const;
    // Whether a step after the first still holds, just before it is sent.
    QVariantMap checkStep(const QString& step, const QVariantMap& request);
    // Sends one step, or tries it out if the request says dryRun.
    QVariantMap submitStep(const QString& step, QVariantMap& request);

    // The private way is stablecoin_module's: it plans, keeps the notes, makes the accounts and sends
    // one step after the other. The app asks the person, shows the steps and keeps its own record of
    // what it sent, as for everything public.
    QVariantMap privateRequest(const QVariantMap& request) const;
    QVariantMap beginPrivately(QVariantMap& request, const QVariantMap& agreedFee, bool giveUpLast);
    void learnAccounts(const QString& ownerId);
    void finishAction(const QString& ownerId);
    QVariantMap proven(const QString& submissionId, qint64 since);
    bool isInWallet(const QString& accountId);
    bool walletCannotSign(const QString& ownerId);
    void keepApart();
    // Whether accounts for something public have to do with a private position.
    QVariantMap publicUse(QVariantMap request);
    void agreePublicUse(const QStringList& accounts, const QString& opening = {});
    // Whether the position stands empty and nobody knows if it was liquidated.
    bool perhapsLiquidated(const QString& ownerId) const;
    QVariantMap estimatePrivately(QVariantMap request);
    QVariantMap resumeSubmission(const QVariantMap& request);
    QVariantMap submitPrivately(const QString& step, const QVariantMap& request);
    QVariantMap checkPrivately(const QString& step, const QVariantMap& request);
    // Reads what privateFunds shows.
    void readPrivateFunds();
    void readLiquidations();
    void lookOn();
    void showLiquidations(const QVariantMap& changes);
    QString paysForItself(const QString& ownerId, bool& itself);
    QVariantMap fundedClaim(const QVariantMap& asked, QString collateral);
    bool isProving() const { return !provingSince().isEmpty(); }

    // modules(), shared with the wallet provider. Set in onContextReady().
    LogosModules* m_logos = nullptr;
    std::unique_ptr<LogosWalletProvider> m_wallet;
    std::unique_ptr<WalletController> m_walletController;
    std::unique_ptr<OperationFlow> m_flow;
    QTimer m_refreshTimer;
    // The account and nonce of the last settled transaction, until a read is past it.
    QString m_awaitedOwner;
    QString m_awaitedNonce;
    // The nonce each account had when its position was last read, by hex id.
    QVariantMap m_accountNonces;
    QTimer m_catchUpTimer;
    int m_catchUpTries = 0;
    // recordKey() once the records under it were read.
    QString m_recordKey;
    QTimer m_recordsTimer;
    // The open wallet's storage, empty when none can be used.
    QString m_flowWallet;
    // Created for a new position but not used yet.
    QString m_unusedOwner;
    // It is also kept on disk, so that an app that is opened again and again doesn't leave a row of
    // unused accounts that a restore stops at. Only the copy of the app that holds this does so.
    std::unique_ptr<QLockFile> m_unusedLock;
    QString savedOwner();
    std::optional<bool> wasUsed(const QString& owner);
    bool saveOwner(const QString& ownerId);
    // The transaction the module knows and this app doesn't, that the person was told of last.
    QString m_toldOf;
    // By position: the transaction that was given up for the one that is out.
    QMap<QString, QString> m_gaveUp;
    // Public accounts that belong to private positions, also closed ones.
    QStringList m_reserved;
    // The module's action that has nothing left to do: the flow's last steps are left out.
    QString m_actionDone;
    // Of positions that may be from private accounts, without a note that says so; and what the
    // wallet calls accounts.
    QStringList m_unknownOwners;
    QMap<QString, QString> m_walletIds;
    // The last answer of feePayer().
    QString m_feePayer;
    // Refreshes are numbered as they start. What one brings is dropped if a later one has
    // already shown its own. The token accounts are also read without the rest.
    quint64 m_refreshes = 0;
    quint64 m_refreshShown = 0;
    quint64 m_holdingReads = 0;
    quint64 m_holdingsShown = 0;
    quint64 m_shownSession = 0;
    bool m_wasReady = false;
    QTimer m_lookTimer;
    bool m_lookBusy = false;
    // How often liquidation_module was asked for and wasn't there, since the wallet was opened.
    int m_liquidationTries = 0;
};

#endif // STABLECOIN_UI_BACKEND_H
