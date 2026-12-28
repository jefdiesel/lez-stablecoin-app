#include "StablecoinUiBackend.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QPointer>
#include <QRegularExpression>
#include <QSettings>
#include <QUrl>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include "LogosWalletProvider.h"
#include "OperationFlow.h"
#include "PositionMark.h"
#include "WalletController.h"
#include "logos_sdk.h"

namespace {

constexpr int REFRESH_MILLISECONDS = 30000;
constexpr int CATCH_UP_MILLISECONDS = 2000;
// After this many quick reads, wait for the regular one.
constexpr int CATCH_UP_TRIES = 10;
// Longer than the module can take for one submission: a minute of reads at most, two
// minutes for the wallet to simulate and send, and as long again to name a refusal.
constexpr int SUBMIT_TIMEOUT_MILLISECONDS = 320000;
constexpr int LOCK_MILLISECONDS = 5000;
const QString DEFAULT_MARGIN = QStringLiteral("20");

QString text(const QVariantMap& map, const char* key)
{
    return map.value(QLatin1String(key)).toString();
}

QVariantMap errorResult(const QString& error)
{
    return { { QStringLiteral("status"), QStringLiteral("error") },
             { QStringLiteral("error"), error } };
}

bool isPositive(const QString& amount)
{
    static const QRegularExpression positive(QStringLiteral("^0*[1-9][0-9]*$"));
    return positive.match(amount).hasMatch();
}

// Whole percentage points from 0 to 100.
bool isMargin(const QString& points)
{
    static const QRegularExpression margin(QStringLiteral("^(0|[1-9][0-9]?|100)$"));
    return margin.match(points).hasMatch();
}

QSettings settings()
{
    return QSettings(QStringLiteral("Logos"), QStringLiteral("StablecoinUI"));
}

QString savedWarningMargin()
{
    const QString saved = settings().value(QStringLiteral("warningMarginPercent")).toString();
    return isMargin(saved) ? saved : DEFAULT_MARGIN;
}

// One spelling for a sequencer's address, so that a record is found again.
QString networkName(const QString& address)
{
    const QUrl url = QUrl::fromUserInput(address.trimmed());
    QString host = url.host().toLower();
    if (host.isEmpty())
        return {};
    if (host == QStringLiteral("localhost") || host == QStringLiteral("::1"))
        host = QStringLiteral("127.0.0.1");
    const QString scheme = url.scheme().toLower();
    QString path = url.path();
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    return QStringLiteral("%1://%2:%3%4").arg(scheme, host)
        .arg(url.port(scheme == QStringLiteral("https") ? 443 : 80)).arg(path);
}

QString recordId(const QVariantMap& record)
{
    return text(record.value(QStringLiteral("context")).toMap(), "recordId");
}

// What a submission came to. The wallet, or the call to it, can fail after the
// transaction was accepted: only a refusal known to come before it was sent may be
// reported as one.
QVariantMap submissionResult(const QVariantMap& result, const logos::CallError& error)
{
    if (!error.ok()) {
        QVariantMap failure = errorResult(error.code == "object_unavailable"
                ? QStringLiteral("wallet_submission_failed") : QStringLiteral("submission_unknown"));
        failure[QStringLiteral("reason")] = QString::fromStdString(error.message);
        return failure;
    }
    return result;
}

// token_module reports what its wallet call came to more coarsely than stablecoin_module.
QVariantMap tokenResult(QVariantMap result)
{
    const QString error = text(result, "error");
    if (error == QStringLiteral("wallet_submission_failed")) {
        // It uses this only when the wallet's answer didn't arrive or made no sense.
        result[QStringLiteral("error")] = QStringLiteral("submission_unknown");
    } else if (error == QStringLiteral("transaction_refused")) {
        static const QRegularExpression code(QStringLiteral("wallet FFI error ([0-9]+)"));
        // LEZ's FfiOperationError: storage, network, query, runtime, sync, serialization,
        // response size and internal errors can come after the transaction was accepted.
        static const QStringList late { QStringLiteral("7"), QStringLiteral("8"), QStringLiteral("9"),
                                        QStringLiteral("14"), QStringLiteral("16"), QStringLiteral("17"),
                                        QStringLiteral("23"), QStringLiteral("24"), QStringLiteral("99") };
        const QString number = code.match(text(result, "reason")).captured(1);
        const bool unknown = late.contains(number) || number.toInt() > 26;
        result[QStringLiteral("error")] = unknown ? QStringLiteral("submission_unknown")
            : number == QStringLiteral("26")      ? QStringLiteral("would_revert")
                                                  : QStringLiteral("wallet_submission_failed");
        if (number == QStringLiteral("26"))
            result.remove(QStringLiteral("reason"));
    }
    return result;
}

} // namespace

StablecoinUiBackend::StablecoinUiBackend(QObject* parent)
    : StablecoinUiBackendSimpleSource(parent)
{
}

void StablecoinUiBackend::onContextReady()
{
    m_logos = &modules();
    m_wallet = std::make_unique<LogosWalletProvider>(m_logos);
    m_walletController = std::make_unique<WalletController>(*m_wallet, QStringLiteral("StablecoinUI"));
    connect(m_walletController.get(), &WalletController::stateChanged,
            this, &StablecoinUiBackend::syncWalletState);
    m_flow = std::make_unique<OperationFlow>(OperationFlow::Calls {
        [this](const QVariantMap& context) { return signerNonces(context); },
        &StablecoinUiBackend::saveRecord,
        [this](const QString& step, QVariantMap& request) { return submitStep(step, request); },
        [this](const QString& id) {
            return m_logos->stablecoin_module.transactionStatus({ { QStringLiteral("transactionId"), id } });
        } });
    m_flow->setParent(this);
    connect(m_flow.get(), &OperationFlow::changed, this, [this] {
        const QVariantMap flow = m_flow->value();
        setFlow(flow);
        // An account whose opening was refused can still take the next one.
        static const QStringList maybeUsed { QStringLiteral("outcome_unreadable"), QStringLiteral("transaction_replaced") };
        if (text(flow, "kind") == QStringLiteral("open") && text(flow, "state") == QStringLiteral("failed")
            && flow.value(QStringLiteral("current")).toInt() == 0 && !maybeUsed.contains(text(flow, "error"))
            && text(flow.value(QStringLiteral("steps")).toList().value(0).toMap(), "status") == QStringLiteral("failed"))
            m_unusedOwner = text(flow, "ownerId");
    });
    connect(m_flow.get(), &OperationFlow::settled, this,
            [this](const QString& ownerId, const QVariantMap& nonces) {
        // Included or replaced, the transaction moved the owner's nonce past this one.
        if (const QString nonce = text(nonces, ownerId.toLatin1().constData()); !nonce.isEmpty()) {
            m_awaitedOwner = ownerId;
            m_awaitedNonce = nonce;
            m_catchUpTries = 0;
            setBehindExpired(false);
        }
        m_walletController->refresh();
        refreshProtocol();
    });
    setWarningMarginPercent(savedWarningMargin());
    m_refreshTimer.setInterval(REFRESH_MILLISECONDS);
    connect(&m_refreshTimer, &QTimer::timeout, this, [this] {
        if (!m_flow->isRunning()) refreshProtocol();
        // Whether the user may stop waiting depends on the time alone.
        if (m_flow->isUnknown()) setFlow(m_flow->value());
    });
    m_refreshTimer.start();
    m_catchUpTimer.setParent(this);
    m_catchUpTimer.setObjectName(QStringLiteral("catchUp"));
    m_catchUpTimer.setInterval(CATCH_UP_MILLISECONDS);
    m_catchUpTimer.setSingleShot(true);
    connect(&m_catchUpTimer, &QTimer::timeout, this, &StablecoinUiBackend::refreshProtocol);
    m_recordsTimer.setParent(this);
    m_recordsTimer.setObjectName(QStringLiteral("records"));
    m_recordsTimer.setInterval(CATCH_UP_MILLISECONDS);
    m_recordsTimer.setSingleShot(true);
    connect(&m_recordsTimer, &QTimer::timeout, this, &StablecoinUiBackend::readRecords);
    syncWalletState();
    m_walletController->start();
}

StablecoinUiBackend::~StablecoinUiBackend() = default;

WalletAccountModel* StablecoinUiBackend::accountModel() const
{
    return m_walletController->accountModel();
}

QString StablecoinUiBackend::createAccountPublic()
{
    return m_walletController->createAccount(true);
}

QString StablecoinUiBackend::createAccountPrivate()
{
    return m_walletController->createAccount(false);
}

void StablecoinUiBackend::refreshAccounts()
{
    m_walletController->refresh();
}

void StablecoinUiBackend::refreshBalances()
{
    m_walletController->refresh();
}

QString StablecoinUiBackend::getBalance(QString accountIdHex, bool isPublic)
{
    return m_walletController->balance(accountIdHex, isPublic);
}

QString StablecoinUiBackend::createNewDefault(QString password)
{
    const QPointer<StablecoinUiBackend> guard(this);
    const QString mnemonic = m_walletController->createDefaultWallet(password);
    if (!guard)
        return {};
    syncWalletState();
    return mnemonic;
}

QString StablecoinUiBackend::createNew(QString configPath, QString storagePath, QString password)
{
    const QPointer<StablecoinUiBackend> guard(this);
    const QString mnemonic = m_walletController->createWallet(
        configPath, storagePath, password);
    if (!guard)
        return {};
    syncWalletState();
    return mnemonic;
}

bool StablecoinUiBackend::openExisting()
{
    const bool opened = m_walletController->open();
    syncWalletState();
    return opened;
}

bool StablecoinUiBackend::openExistingWithPassword(QString password)
{
    const bool opened = m_walletController->open(password, true);
    syncWalletState();
    return opened;
}

void StablecoinUiBackend::cancelSync()
{
    m_walletController->cancelSync();
    syncWalletState();
}

void StablecoinUiBackend::disconnectWallet()
{
    m_walletController->disconnect();
    syncWalletState();
}

void StablecoinUiBackend::syncWalletState()
{
    const WalletUiState& state = m_walletController->state();
    setIsWalletOpen(state.isWalletOpen);
    setWalletExists(state.walletExists);
    setConfigPath(state.configPath);
    setStoragePath(state.storagePath);
    setWalletHome(state.walletHome);
    setLastSyncedBlock(state.lastSyncedBlock);
    setCurrentBlockHeight(state.currentBlockHeight);
    setSequencerAddr(state.sequencerAddress);
    setSequencerReachable(state.sequencerReachable);
    setFeePayerId(state.feePayerId);
    setSyncError(state.syncError);
    setSyncStatus(state.syncStatus);
    setInitialSync(state.initialSync);
    setSyncProgressKnown(state.syncProgressKnown);
    setSyncCurrentBlock(state.syncCurrentBlock);
    setSyncTargetBlock(state.syncTargetBlock);
    setSyncRemainingBlocks(state.syncRemainingBlocks);

    // Read positions once the wallet can be used, and drop them when it is locked or
    // another one opens: they belong to that wallet.
    const bool ready = state.canSubmit();
    // A transaction on its way belongs to the wallet that sent it.
    const QString wallet = ready ? state.storagePath : QString();
    if (wallet != m_flowWallet) {
        m_flowWallet = wallet;
        m_flow->suspend();
        forgetAwaited();
        m_recordKey.clear();
        m_recordsTimer.stop();
        setRecordsError({});
        setEarlierTransactions({});
        if (ready)
            QTimer::singleShot(0, this, &StablecoinUiBackend::readRecords);
    }
    if (ready == m_wasReady && state.sessionRevision == m_shownSession)
        return;
    if (state.sessionRevision != m_shownSession)
        m_unusedOwner.clear();
    m_wasReady = ready;
    m_shownSession = state.sessionRevision;
    if (ready) {
        QTimer::singleShot(0, this, &StablecoinUiBackend::refreshProtocol);
        return;
    }
    setProtocol({});
    setProtocolError({});
    setPositions({});
    setPositionsError({});
    setUnreadAccounts({});
    setPositionsLoaded(false);
    m_accountNonces.clear();
    setCollateralHoldings({});
    setStablecoinHoldings({});
    setHoldingsError({});
}

void StablecoinUiBackend::forgetAwaited()
{
    m_awaitedOwner.clear();
    m_awaitedNonce.clear();
    m_catchUpTimer.stop();
    setBehindOwnerId({});
    setBehindExpired(false);
}

QString StablecoinUiBackend::recordKey() const
{
    const QString address = networkName(m_walletController->state().sequencerAddress);
    if (m_flowWallet.isEmpty() || address.isEmpty())
        return {};
    const QString file = QFileInfo(m_flowWallet).canonicalFilePath();
    const QString wallet = file.isEmpty() ? QDir::cleanPath(m_flowWallet) : file;
    const QString program = text(m_logos->stablecoin_module.programInfo(), "programIdHex");
    if (program.isEmpty())
        return {};
    const QString chain = QStringList { wallet, program, address }.join(QLatin1Char('\n'));
    return QStringLiteral("transactions/")
        + QString::fromLatin1(QCryptographicHash::hash(chain.toUtf8(), QCryptographicHash::Sha256).toHex());
}

QString StablecoinUiBackend::savedRecords(const QString& key, QVariantMap& records)
{
    QSettings store = settings();
    store.sync();
    if (store.status() != QSettings::NoError)
        return QStringLiteral("records_unread");
    records.clear();
    if (!store.contains(key))
        return {};
    const QString damaged = QStringLiteral("records_damaged");
    QJsonParseError error;
    const QJsonDocument saved = QJsonDocument::fromJson(store.value(key).toString().toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !saved.isObject())
        return damaged;
    records = saved.object().toVariantMap();
    if (records.contains(QStringLiteral("open"))
        && !OperationFlow::isRecord(records.value(QStringLiteral("open")).toMap()))
        return damaged;
    for (const QVariant& entry : records.value(QStringLiteral("givenUp")).toList())
        if (!OperationFlow::isRecord(entry.toMap()))
            return damaged;
    return {};
}

bool StablecoinUiBackend::changeRecords(const QString& key, const std::function<bool(QVariantMap&)>& change)
{
    if (key.isEmpty())
        return false;
    // Another copy of the app may be doing the same.
    const QDir folder = QFileInfo(settings().fileName()).absoluteDir();
    folder.mkpath(QStringLiteral("."));
    QLockFile lock(folder.filePath(QStringLiteral("StablecoinUI.transactions.lock")));
    QVariantMap records;
    if (!lock.tryLock(LOCK_MILLISECONDS) || !savedRecords(key, records).isEmpty() || !change(records))
        return false;
    QSettings store = settings();
    if (records.isEmpty())
        store.remove(key);
    else
        store.setValue(key, QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap(records))
                                                  .toJson(QJsonDocument::Compact)));
    store.sync();
    return store.status() == QSettings::NoError;
}

bool StablecoinUiBackend::saveRecord(const QVariantMap& context, const QVariantMap& record)
{
    const QString open = QStringLiteral("open");
    return changeRecords(text(context, "recordKey"), [&](QVariantMap& records) {
        const bool own = !records.contains(open)
            || recordId(records.value(open).toMap()) == text(context, "recordId");
        if (record.isEmpty()) {
            if (own)
                records.remove(open);
            return true;
        }
        // One that isn't settled is never overwritten.
        if (own)
            records[open] = record;
        return own;
    });
}

bool StablecoinUiBackend::readRecords()
{
    const QString wallet = m_flowWallet;
    if (wallet.isEmpty())
        return false;
    const QString key = recordKey();
    // The module's answer lets other calls in.
    if (wallet != m_flowWallet)
        return false;
    QVariantMap records;
    const QString problem = key.isEmpty() ? QStringLiteral("records_unread") : savedRecords(key, records);
    m_recordKey = problem.isEmpty() ? key : QString();
    setRecordsError(problem);
    if (!problem.isEmpty()) {
        m_recordsTimer.start();
        return false;
    }
    const QVariantMap open = records.value(QStringLiteral("open")).toMap();
    if (!open.isEmpty() && !m_flow->isRunning() && !m_flow->isUnknown())
        m_flow->restore(open);
    showEarlier(records);
    return true;
}

void StablecoinUiBackend::setRecordsAside()
{
    if (recordsError() != QStringLiteral("records_damaged"))
        return;
    const QString key = recordKey();
    if (key.isEmpty())
        return;
    QSettings store = settings();
    store.setValue(QStringLiteral("damaged-%1-%2").arg(key).arg(QDateTime::currentMSecsSinceEpoch()),
                   store.value(key));
    store.sync();
    if (store.status() != QSettings::NoError)
        return;
    store.remove(key);
    store.sync();
    readRecords();
}

QVariantMap StablecoinUiBackend::signerNonces(const QVariantMap& context)
{
    // The owner signs every operation and the payer pays for it, so both nonces move
    // when it is included. Token accounts may sign too, but not always.
    QVariantList ids { text(context, "ownerId") };
    if (const QString payer = text(context, "feePayerId"); !ids.contains(payer))
        ids << payer;
    QVariantMap result = m_logos->stablecoin_module.accountNonces({ { QStringLiteral("accountIds"), ids } });
    result[QStringLiteral("block")] = m_logos->lez_core.get_current_block_height();
    return result;
}

void StablecoinUiBackend::showEarlier(const QVariantMap& records)
{
    QVariantList shown;
    for (const QVariant& entry : records.value(QStringLiteral("givenUp")).toList()) {
        const QVariantMap record = entry.toMap();
        shown << QVariantMap { { QStringLiteral("kind"), text(record, "kind") },
                               { QStringLiteral("ownerId"), text(record, "ownerId") },
                               { QStringLiteral("transactionId"), text(record, "transactionId") } };
    }
    setEarlierTransactions(shown);
}

bool StablecoinUiBackend::checkEarlier()
{
    const QString key = m_recordKey;
    QVariantMap records;
    if (key.isEmpty() || !savedRecords(key, records).isEmpty())
        return false;
    const QString givenUp = QStringLiteral("givenUp");
    const QVariantList entries = records.value(givenUp).toList();
    if (entries.isEmpty()) {
        showEarlier(records);
        return true;
    }
    // By record: true if it can't be waiting any more, or the record completed.
    QVariantMap checked;
    for (const QVariant& entry : entries) {
        QVariantMap record = entry.toMap();
        const QVariantMap now = signerNonces(record.value(QStringLiteral("context")).toMap());
        if (text(now, "status") != QStringLiteral("ok"))
            return false;
        const bool past = OperationFlow::isPast(record, now.value(QStringLiteral("nonces")).toMap());
        checked[recordId(record)] = past ? QVariant(true) : QVariant(record);
    }
    const bool saved = changeRecords(key, [&](QVariantMap& current) {
        QVariantList kept;
        for (const QVariant& entry : current.value(givenUp).toList()) {
            const QVariant found = checked.value(recordId(entry.toMap()), entry);
            if (found.typeId() != QMetaType::Bool)
                kept << found;
        }
        if (kept.isEmpty())
            current.remove(givenUp);
        else
            current[givenUp] = kept;
        records = current;
        return true;
    });
    if (saved && key == m_recordKey)
        showEarlier(records);
    return saved;
}

void StablecoinUiBackend::stopWaiting()
{
    const QVariantMap record = m_flow->stopWaiting();
    if (record.isEmpty())
        return;
    const QString open = QStringLiteral("open");
    const QString givenUp = QStringLiteral("givenUp");
    const QString key = text(record.value(QStringLiteral("context")).toMap(), "recordKey");
    QVariantMap now;
    const bool saved = changeRecords(key, [&](QVariantMap& records) {
        if (recordId(records.value(open).toMap()) == recordId(record))
            records.remove(open);
        records[givenUp] = records.value(givenUp).toList() << QVariant(record);
        now = records;
        return true;
    });
    if (saved && key == m_recordKey)
        showEarlier(now);
    else
        // Takes it up again if it couldn't be written down.
        readRecords();
    refreshProtocol();
}

bool StablecoinUiBackend::setFeePayer(QString accountId)
{
    return m_walletController->setFeePayer(accountId);
}

QVariantMap StablecoinUiBackend::withSettings(QVariantMap request) const
{
    // One percentage point is 10^25 in the module's fixed point, so this is exact.
    const QString points = warningMarginPercent();
    request[QStringLiteral("warningMargin")] = points == QStringLiteral("0")
        ? points
        : points + QString(25, QLatin1Char('0'));
    return request;
}

void StablecoinUiBackend::refreshProtocol()
{
    // The module reads the chain through the open wallet's connection.
    if (!m_walletController->state().canSubmit())
        return;
    const QVariantMap state = m_logos->stablecoin_module.protocolState();
    // Keep the last good state on a failed read; the error says it may be old.
    setProtocolError(text(state, "error"));
    if (text(state, "status") == QStringLiteral("ok"))
        setProtocol(state.value(QStringLiteral("protocol")).toMap());
    const QVariantMap listed = m_logos->stablecoin_module.positions(withSettings({}));
    setPositionsError(text(listed, "error"));
    const bool read = text(listed, "status") == QStringLiteral("ok");
    if (read) {
        setPositions(listed.value(QStringLiteral("positions")).toList());
        // The module names them in hex; everything else here is base58.
        QVariantList unread;
        for (const QVariant& account : listed.value(QStringLiteral("unreadAccounts")).toList())
            unread << m_logos->lez_core.account_id_to_base58(account.toString());
        setUnreadAccounts(unread);
        m_accountNonces = listed.value(QStringLiteral("accountNonces")).toMap();
    }
    checkCaughtUp();
    checkEarlier();
    readHoldings();
    // Last: until the token accounts are read, an empty list isn't "no tokens".
    if (read && m_walletController->state().canSubmit())
        setPositionsLoaded(true);
}

void StablecoinUiBackend::checkCaughtUp()
{
    if (m_awaitedOwner.isEmpty())
        return;
    const QString hex = m_logos->lez_core.account_id_from_base58(m_awaitedOwner);
    if (positionsError().isEmpty() && !isBehind(m_awaitedNonce, m_accountNonces.value(hex).toString())) {
        forgetAwaited();
        return;
    }
    setBehindOwnerId(m_awaitedOwner);
    if (++m_catchUpTries <= CATCH_UP_TRIES)
        m_catchUpTimer.start();
    else
        setBehindExpired(true);
}

void StablecoinUiBackend::readHoldings()
{
    const QVariantMap listed = m_logos->token_module.walletTokenAccounts();
    // token_module gives no list at all when one account can't be read. Keep the last one
    // and say so: an account that didn't answer is not an account without tokens.
    if (text(listed, "status") != QStringLiteral("ok")) {
        setHoldingsError(text(listed, "error").isEmpty() ? QStringLiteral("backend_error")
                                                         : text(listed, "error"));
        return;
    }
    setHoldingsError({});
    const auto of = [&](const QString& definition) {
        QVariantList found;
        for (const QVariant& entry : listed.value(QStringLiteral("accounts")).toList()) {
            const QVariantMap holding = entry.toMap();
            if (definition.isEmpty() || text(holding, "definitionId") != definition)
                continue;
            const QVariantMap row { { QStringLiteral("id"), text(holding, "accountId") },
                                    { QStringLiteral("balance"), text(holding, "balanceRaw") } };
            auto at = found.begin();
            while (at != found.end()
                   && !isLarger(text(row, "balance"), text(at->toMap(), "balance")))
                ++at;
            found.insert(at, row);
        }
        return found;
    };
    setCollateralHoldings(of(text(protocol(), "collateralDefinitionId")));
    setStablecoinHoldings(of(text(protocol(), "stablecoinDefinitionId")));
}

bool StablecoinUiBackend::setWarningMargin(QString percentagePoints)
{
    if (!isMargin(percentagePoints))
        return false;
    settings().setValue(QStringLiteral("warningMarginPercent"), percentagePoints);
    setWarningMarginPercent(percentagePoints);
    refreshProtocol();
    return true;
}

QString StablecoinUiBackend::prepareOwner()
{
    if (!m_walletController->state().canSubmit())
        return {};
    // Always public: nobody else could reach a position on a private account, so the
    // protocol could never clear its debt.
    // The wallet names a new account in hex. Positions are listed in base58, and the view
    // matches the two.
    for (const QVariant& position : positions())
        if (text(position.toMap(), "ownerId") == m_unusedOwner)
            m_unusedOwner.clear();
    if (m_unusedOwner.isEmpty()) {
        const QString created = m_walletController->createAccount(true);
        if (!created.isEmpty())
            m_unusedOwner = m_logos->lez_core.account_id_to_base58(created);
    }
    return m_unusedOwner;
}

QVariantMap StablecoinUiBackend::previewOperation(QVariantMap request)
{
    return m_logos->stablecoin_module.previewOperation(withSettings(request));
}

QVariantMap StablecoinUiBackend::projectPosition(QString ownerId, QString horizonMilliseconds)
{
    return m_logos->stablecoin_module.projectPosition(
        withSettings({ { QStringLiteral("ownerId"), ownerId },
                       { QStringLiteral("horizonMilliseconds"), horizonMilliseconds } }));
}

QString StablecoinUiBackend::submitBlocker() const
{
    const WalletUiState& state = m_walletController->state();
    if (!state.canSubmit())
        return QStringLiteral("wallet_unavailable");
    return state.feePayerId.isEmpty() ? QStringLiteral("fee_payer_required") : QString();
}

QStringList StablecoinUiBackend::stepsFor(const QVariantMap& request) const
{
    const QString operation = text(request, "operation");
    const bool mints = isPositive(text(request, "stablecoinAmount"));
    const bool needsHolding = text(request, "userStablecoinHoldingId").isEmpty();
    // Minting needs an account that can hold the stablecoin already.
    const QStringList holding = needsHolding ? QStringList { QStringLiteral("holding") } : QStringList();
    if (operation == QStringLiteral("open"))
        return mints ? QStringList { QStringLiteral("open") } + holding << QStringLiteral("mint")
                     : QStringList { QStringLiteral("open") };
    if (operation == QStringLiteral("mint"))
        return QStringList(holding) << operation;
    if (operation == QStringLiteral("deposit") || operation == QStringLiteral("withdraw")
        || operation == QStringLiteral("repay"))
        return { operation };
    if (operation != QStringLiteral("close"))
        return {};
    for (const QVariant& entry : positions()) {
        const QVariantMap position = entry.toMap();
        if (text(position, "ownerId") != text(request, "ownerId"))
            continue;
        const QVariantMap standing = position.value(QStringLiteral("standing")).toMap();
        QStringList steps;
        if (isPositive(text(standing, "normalizedDebtAmount")))
            steps << QStringLiteral("repay");
        if (isPositive(text(standing, "collateralAmount")))
            steps << QStringLiteral("withdraw");
        return steps << QStringLiteral("close");
    }
    return {};
}

QVariantMap StablecoinUiBackend::submitStep(const QString& step, QVariantMap& request)
{
    auto& module = m_logos->stablecoin_module;
    const Timeout timeout(SUBMIT_TIMEOUT_MILLISECONDS);
    logos::CallError error;
    if (text(request, "operation") == QStringLiteral("close")) {
        // The chain decides what is next. If somebody else changed the position in the
        // meantime, the module stops before it sends anything.
        request[QStringLiteral("expectedStep")] = step;
        QVariantMap result = submissionResult(module.repayAndCloseStep(request, &error, timeout), error);
        if (text(result, "step") == QStringLiteral("done"))
            return errorResult(QStringLiteral("position_changed"));
        return result;
    }
    if (step == QStringLiteral("holding")) {
        const QString owner = text(request, "ownerId");
        const QVariantMap result = m_logos->token_module.initializeHolding(
            text(protocol(), "stablecoinDefinitionId"), owner, text(request, "feePayerId"), &error, timeout);
        request[QStringLiteral("userStablecoinHoldingId")] = owner;
        return tokenResult(submissionResult(result, error));
    }
    QVariantMap submission = request;
    const bool collateral = step != QStringLiteral("mint") && step != QStringLiteral("repay");
    submission[QStringLiteral("amount")]
        = text(request, collateral ? "collateralAmount" : "stablecoinAmount");
    QVariantMap result;
    if (step == QStringLiteral("open")) {
        submission[QStringLiteral("initialCollateralAmount")] = submission[QStringLiteral("amount")];
        result = module.openPosition(submission, &error, timeout);
    } else if (step == QStringLiteral("deposit")) {
        result = module.depositCollateral(submission, &error, timeout);
    } else if (step == QStringLiteral("withdraw")) {
        result = module.withdrawCollateral(submission, &error, timeout);
    } else if (step == QStringLiteral("mint")) {
        result = module.generateDebt(submission, &error, timeout);
    } else if (step == QStringLiteral("repay")) {
        result = module.repayDebt(submission, &error, timeout);
    } else {
        return errorResult(QStringLiteral("bad_request"));
    }
    return submissionResult(result, error);
}

QVariantMap StablecoinUiBackend::estimateFee(QVariantMap request)
{
    if (const QString blocker = submitBlocker(); !blocker.isEmpty())
        return errorResult(blocker);
    if (m_flow->isRunning() || m_flow->isUnknown())
        return errorResult(QStringLiteral("operation_running"));
    const QStringList steps = stepsFor(request);
    if (steps.isEmpty())
        return errorResult(QStringLiteral("bad_request"));
    // token_module has no dry run, so the holding's own fee can't be estimated.
    if (steps.first() == QStringLiteral("holding"))
        return errorResult(QStringLiteral("estimate_unavailable"));
    QVariantMap trial = withSettings(request);
    trial[QStringLiteral("feePayerId")] = m_walletController->state().feePayerId;
    trial[QStringLiteral("dryRun")] = true;
    QVariantMap result = submitStep(steps.first(), trial);
    result[QStringLiteral("transactions")] = QString::number(steps.size());
    return result;
}

QVariantMap StablecoinUiBackend::startOperation(QVariantMap request)
{
    if (const QString blocker = submitBlocker(); !blocker.isEmpty())
        return errorResult(blocker);
    if (m_flow->isRunning())
        return errorResult(QStringLiteral("operation_running"));
    if (m_flow->isUnknown())
        return errorResult(QStringLiteral("operation_unresolved"));
    const QString owner = text(request, "ownerId");
    if (owner.isEmpty())
        return errorResult(QStringLiteral("bad_request"));
    // Again now: another copy of the app may have sent something since.
    if (!readRecords())
        return errorResult(recordsError().isEmpty() ? QStringLiteral("wallet_unavailable") : recordsError());
    if (m_flow->isRunning() || m_flow->isUnknown())
        return errorResult(QStringLiteral("operation_unresolved"));

    // The user agreed to what the preview showed. Ask again now: somebody else may have
    // changed the position, or the administrator the rules.
    const QVariantMap shown = request.take(QStringLiteral("shown")).toMap();
    const int told = request.take(QStringLiteral("earlier")).toInt();
    QVariantMap question = request.take(QStringLiteral("preview")).toMap();
    if (question.isEmpty())
        question = request;
    // Neither may it be started without knowing of one that can still go through.
    if (!checkEarlier())
        return errorResult(QStringLiteral("account_read_failed"));
    const int waiting = int(earlierTransactions().size());
    const QString earlier = waiting > told ? QStringLiteral("earlier_waiting")
        : waiting < told ? QStringLiteral("earlier_transaction") : QString();
    question[QStringLiteral("shown")] = shown;
    const QVariantMap answer = previewOperation(question);
    if (text(answer, "status") != QStringLiteral("ok"))
        return answer;
    const QVariantMap preview = answer.value(QStringLiteral("preview")).toMap();
    if (!earlier.isEmpty() || shown.isEmpty() || preview.value(QStringLiteral("changed")).toBool()
        || !preview.value(QStringLiteral("allowed")).toBool()
        || !text(preview, "violationLater").isEmpty()) {
        QVariantMap result = errorResult(earlier.isEmpty() ? QStringLiteral("preview_changed") : earlier);
        result[QStringLiteral("preview")] = preview;
        refreshProtocol();
        return result;
    }

    const bool closing = text(request, "operation") == QStringLiteral("close");
    // Closing continues from what is left on the chain now, not at the last read.
    if (closing) {
        refreshProtocol();
        request[QStringLiteral("maximumBurn")]
            = text(question, "operation") == QStringLiteral("repay") ? text(question, "stablecoinAmount")
                                                                     : QStringLiteral("0");
    }
    const QStringList steps = stepsFor(request);
    if (steps.isEmpty())
        return errorResult(closing ? QStringLiteral("position_not_found") : QStringLiteral("bad_request"));
    request = withSettings(request);
    request.remove(QStringLiteral("dryRun"));
    request[QStringLiteral("feePayerId")] = m_walletController->state().feePayerId;
    request[QStringLiteral("recordKey")] = m_recordKey;
    // The reads above let other calls in.
    if (m_flow->isRunning() || m_flow->isUnknown() || m_recordKey.isEmpty())
        return errorResult(QStringLiteral("operation_running"));
    if (owner == m_unusedOwner)
        m_unusedOwner.clear();
    m_flow->start(text(request, "operation"), owner, steps, request);
    return { { QStringLiteral("status"), QStringLiteral("ok") }, { QStringLiteral("error"), QString() } };
}

void StablecoinUiBackend::dismissFlow()
{
    m_flow->clear();
}
