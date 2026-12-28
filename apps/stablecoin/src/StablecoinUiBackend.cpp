#include "StablecoinUiBackend.h"

#include <QPointer>
#include <QRegularExpression>
#include <QSettings>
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

// Decimal strings without leading zeros: the longer one is larger.
bool isLarger(const QString& a, const QString& b)
{
    return a.size() != b.size() ? a.size() > b.size() : a > b;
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
        [this](const QString& step) { return submitStep(step); },
        [this](const QString& id) {
            return m_logos->stablecoin_module.transactionStatus({ { QStringLiteral("transactionId"), id } });
        } });
    connect(m_flow.get(), &OperationFlow::changed, this, [this] { setFlow(m_flow->value()); });
    connect(m_flow.get(), &OperationFlow::settled, this, [this](const QString& applied) {
        // Every step but the token account's changes the position.
        if (!applied.isEmpty() && applied != QStringLiteral("holding")) {
            m_markBefore = currentMark();
            m_awaitedOwner = text(m_request, "ownerId");
            m_catchUpTries = 0;
        }
        m_walletController->refresh();
        refreshProtocol();
    });
    setWarningMarginPercent(savedWarningMargin());
    m_refreshTimer.setInterval(REFRESH_MILLISECONDS);
    connect(&m_refreshTimer, &QTimer::timeout, this, [this] {
        if (!m_flow->isRunning()) refreshProtocol();
    });
    m_refreshTimer.start();
    m_catchUpTimer.setInterval(CATCH_UP_MILLISECONDS);
    m_catchUpTimer.setSingleShot(true);
    connect(&m_catchUpTimer, &QTimer::timeout, this, &StablecoinUiBackend::refreshProtocol);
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
    m_awaitedOwner.clear();
    m_catchUpTimer.stop();
    setBehindOwnerId({});
    setCollateralHoldings({});
    setStablecoinHoldings({});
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
    if (text(listed, "status") == QStringLiteral("ok")) {
        setPositions(listed.value(QStringLiteral("positions")).toList());
        // The module names them in hex; everything else here is base58.
        QVariantList unread;
        for (const QVariant& account : listed.value(QStringLiteral("unreadAccounts")).toList())
            unread << m_logos->lez_core.account_id_to_base58(account.toString());
        setUnreadAccounts(unread);
        setPositionsLoaded(true);
    }
    checkCaughtUp();
    readHoldings();
}

QString StablecoinUiBackend::currentMark() const
{
    return positionMark(positions(), unreadAccounts(), text(m_request, "ownerId"));
}

void StablecoinUiBackend::checkCaughtUp()
{
    if (!m_awaitedOwner.isEmpty() && positionsError().isEmpty()
        && !isBehind(m_markBefore, positionMark(positions(), unreadAccounts(), m_awaitedOwner)))
        m_awaitedOwner.clear();
    setBehindOwnerId(m_awaitedOwner);
    if (!m_awaitedOwner.isEmpty() && ++m_catchUpTries <= CATCH_UP_TRIES)
        m_catchUpTimer.start();
}

void StablecoinUiBackend::readHoldings()
{
    const QVariantMap listed = m_logos->token_module.walletTokenAccounts();
    if (text(listed, "status") != QStringLiteral("ok"))
        return;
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

QVariantMap StablecoinUiBackend::submitStep(const QString& step)
{
    auto& module = m_logos->stablecoin_module;
    QVariantMap request = m_request;
    if (m_request.value(QStringLiteral("operation")) == QStringLiteral("close")) {
        const QVariantMap result = module.repayAndCloseStep(request);
        // The chain decides what is next. If somebody else changed the position in the
        // meantime, stop rather than report a step that did not happen.
        const QString actual = text(result, "step");
        if (!actual.isEmpty() && actual != step)
            return errorResult(QStringLiteral("position_changed"));
        return result;
    }
    if (step == QStringLiteral("holding")) {
        const QString owner = text(request, "ownerId");
        const QVariantMap result = m_logos->token_module.initializeHolding(
            text(protocol(), "stablecoinDefinitionId"), owner, text(request, "feePayerId"));
        m_request[QStringLiteral("userStablecoinHoldingId")] = owner;
        return result;
    }
    const bool collateral = step != QStringLiteral("mint") && step != QStringLiteral("repay");
    request[QStringLiteral("amount")]
        = text(request, collateral ? "collateralAmount" : "stablecoinAmount");
    if (step == QStringLiteral("open")) {
        request[QStringLiteral("initialCollateralAmount")] = request[QStringLiteral("amount")];
        return module.openPosition(request);
    }
    if (step == QStringLiteral("deposit"))
        return module.depositCollateral(request);
    if (step == QStringLiteral("withdraw"))
        return module.withdrawCollateral(request);
    if (step == QStringLiteral("mint"))
        return module.generateDebt(request);
    if (step == QStringLiteral("repay"))
        return module.repayDebt(request);
    return errorResult(QStringLiteral("bad_request"));
}

QVariantMap StablecoinUiBackend::estimateFee(QVariantMap request)
{
    if (const QString blocker = submitBlocker(); !blocker.isEmpty())
        return errorResult(blocker);
    if (m_flow->isRunning())
        return errorResult(QStringLiteral("operation_running"));
    const QStringList steps = stepsFor(request);
    if (steps.isEmpty())
        return errorResult(QStringLiteral("bad_request"));
    // token_module has no dry run, so the holding's own fee can't be estimated.
    if (steps.first() == QStringLiteral("holding"))
        return errorResult(QStringLiteral("estimate_unavailable"));
    m_request = withSettings(request);
    m_request[QStringLiteral("feePayerId")] = m_walletController->state().feePayerId;
    m_request[QStringLiteral("dryRun")] = true;
    QVariantMap result = submitStep(steps.first());
    m_request.clear();
    result[QStringLiteral("transactions")] = QString::number(steps.size());
    return result;
}

QVariantMap StablecoinUiBackend::startOperation(QVariantMap request)
{
    if (const QString blocker = submitBlocker(); !blocker.isEmpty())
        return errorResult(blocker);
    if (m_flow->isRunning())
        return errorResult(QStringLiteral("operation_running"));
    const bool closing = text(request, "operation") == QStringLiteral("close");
    // Closing continues from what is left on the chain now, not at the last read.
    if (closing)
        refreshProtocol();
    const QStringList steps = stepsFor(request);
    if (steps.isEmpty() || text(request, "ownerId").isEmpty())
        return errorResult(closing ? QStringLiteral("position_not_found") : QStringLiteral("bad_request"));
    m_request = withSettings(request);
    m_request.remove(QStringLiteral("dryRun"));
    m_request[QStringLiteral("feePayerId")] = m_walletController->state().feePayerId;
    if (text(request, "ownerId") == m_unusedOwner)
        m_unusedOwner.clear();
    m_flow->start(text(request, "operation"), text(request, "ownerId"), steps);
    return { { QStringLiteral("status"), QStringLiteral("ok") }, { QStringLiteral("error"), QString() } };
}

void StablecoinUiBackend::dismissFlow()
{
    m_flow->clear();
}
