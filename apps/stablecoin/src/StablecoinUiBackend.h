#ifndef STABLECOIN_UI_BACKEND_H
#define STABLECOIN_UI_BACKEND_H

#include <memory>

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
// stays in the reusable shared wallet classes; position reads, previews and
// submissions go to stablecoin_module, token holdings to token_module.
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
    void dismissFlow() override;
    void stopWaiting() override;

private:
    void syncWalletState();
    void readHoldings();
    // Whether the positions were read after the last settled transaction; if not, reads
    // again soon, and after a while says it can't tell and stops standing in the way.
    void checkCaughtUp();
    void forgetAwaited();
    // Where records of sent transactions of this wallet, program and network are kept.
    QString recordKey() const;
    static QVariantMap savedRecords(const QString& key);
    static bool saveRecords(const QString& key, const QVariantMap& records);
    void restoreFlow();
    // Whether a transaction the user stopped waiting for has been settled since.
    // Empty when not, otherwise why the action must not start yet.
    QString checkGivenUp(const QString& ownerId);
    QVariantMap signerNonces(const QVariantMap& context);
    // The request with the risk settings every read takes.
    QVariantMap withSettings(QVariantMap request) const;
    // Why nothing can be submitted, or empty.
    QString submitBlocker() const;
    QStringList stepsFor(const QVariantMap& request) const;
    // Sends one step, or tries it out if the request says dryRun.
    QVariantMap submitStep(const QString& step, QVariantMap& request);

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
    // The open wallet's storage, empty when none can be used.
    QString m_flowWallet;
    // Created for a new position but not used yet.
    QString m_unusedOwner;
    quint64 m_shownSession = 0;
    bool m_wasReady = false;
};

#endif // STABLECOIN_UI_BACKEND_H
