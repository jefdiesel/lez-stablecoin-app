#include "StablecoinUiBackend.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QMap>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QUrl>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>

#include "LogosWalletProvider.h"
#include "NonceOrder.h"
#include "OperationFlow.h"
#include "OperationRecords.h"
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
// Longer than the module waits for a proof.
constexpr int PROOF_TIMEOUT_MILLISECONDS = 3900000;
// The module reads the chain, makes accounts and measures the fee in one call.
constexpr int PRIVATE_TIMEOUT_MILLISECONDS = 1900000;
// How often the module is asked whether a proof is done, and how often in a row it may stay silent.
constexpr int PROOF_POLL_MILLISECONDS = 500;
constexpr int SILENCES = 5;
// How often a node is asked again when it still shows the chain from before the last step.
constexpr int CHAIN_TRIES = 8;
constexpr int LOCK_MILLISECONDS = 5000;
const QString DEFAULT_MARGIN = QStringLiteral("20");
// Some token accounts were read and some weren't: the list can be used, and proves nothing
// about what isn't in it.
const QString HOLDINGS_INCOMPLETE = QStringLiteral("holdings_incomplete");

QString text(const QVariantMap& map, const char* key)
{
    return map.value(QLatin1String(key)).toString();
}

QVariantMap errorResult(const QString& error)
{
    return { { QStringLiteral("status"), QStringLiteral("error") },
             { QStringLiteral("error"), error } };
}

QVariantMap okResult()
{
    return { { QStringLiteral("status"), QStringLiteral("ok") }, { QStringLiteral("error"), QString() } };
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

// The notes about sent transactions are in a file of their own. The settings are no place
// for them: the wallet writes there too, and QSettings quietly drops what it can't read and
// reports that only to the object that happened to read the file first.
//
// The first line says how many follow, so that a file that was cut off is noticed. Each of
// the others has the notes of one wallet, program and network, and can be read without them.
using Notes = QMap<QString, QVariantMap>;
const QString NOTES_KEY = QStringLiteral("key");
const QString NOTES_COUNT = QStringLiteral("notes");

QDir notesFolder() { return QFileInfo(settings().fileName()).absoluteDir(); }
QString notesFile() { return notesFolder().filePath(QStringLiteral("StablecoinUI.transactions")); }

// Held while the notes change: several copies of the app may run.
std::unique_ptr<QLockFile> notesLock()
{
    notesFolder().mkpath(QStringLiteral("."));
    return std::make_unique<QLockFile>(notesFile() + QStringLiteral(".lock"));
}

// Fills in all that can be read. If that isn't everything, says why.
QString readNotes(Notes& notes)
{
    notes.clear();
    QFile file(notesFile());
    const QFileInfo folder(notesFolder().path());
    if (folder.exists() && !(folder.isReadable() && folder.isExecutable()))
        return QStringLiteral("records_denied");
    if (!file.exists())
        return {};
    if (!file.open(QIODevice::ReadOnly))
        return QStringLiteral("records_denied");
    const QList<QByteArray> lines = file.readAll().split('\n');
    if (file.error() != QFileDevice::NoError)
        return QStringLiteral("records_unread");
    const QVariant count = QJsonDocument::fromJson(lines.first()).object().toVariantMap().value(NOTES_COUNT);
    bool complete = count.isValid();
    for (const QByteArray& line : lines.mid(1)) {
        if (line.isEmpty())
            continue;
        QVariantMap records = QJsonDocument::fromJson(line).object().toVariantMap();
        const QString key = records.take(NOTES_KEY).toString();
        if (key.isEmpty() || !OperationRecords::keepValid(records))
            complete = false;
        if (!key.isEmpty() && !records.isEmpty())
            notes[key] = records;
    }
    return complete && count.toInt() == notes.size() ? QString() : QStringLiteral("records_damaged");
}

// Written beside the old file and then put in its place: never half a file. If it fails,
// the old one is as it was.
bool replaceFile(const QString& path, const QByteArray& text)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(text) == text.size() && file.commit();
}

bool writeNotes(const Notes& notes)
{
    const auto line = [](const QVariantMap& map) {
        return QJsonDocument(QJsonObject::fromVariantMap(map)).toJson(QJsonDocument::Compact) + '\n';
    };
    QByteArray text = line({ { NOTES_COUNT, int(notes.size()) } });
    for (auto entry = notes.cbegin(); entry != notes.cend(); ++entry) {
        QVariantMap records = entry.value();
        records[NOTES_KEY] = entry.key();
        text += line(records);
    }
    return replaceFile(notesFile(), text);
}

QString savedWarningMargin()
{
    const QString saved = settings().value(QStringLiteral("warningMarginPercent")).toString();
    return isMargin(saved) ? saved : DEFAULT_MARGIN;
}

// An address can carry the name and password for the node. They are nothing to show or copy.
QString withoutLogin(const QString& address)
{
    QUrl url(address.trimmed());
    if (url.userInfo().isEmpty())
        return address;
    url.setUserInfo({});
    return url.toString();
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

// A call that timed out or didn't arrive gives an empty answer. For a read that is a
// failure like any other; for a submission it isn't, see submissionResult().
QVariantMap answered(const QVariantMap& result)
{
    return text(result, "status").isEmpty() ? errorResult(QStringLiteral("account_read_failed")) : result;
}

// Right after an opening, a node can still answer from before it: the receipt says that the
// position was opened, and its account is empty.
QVariantMap afterOpening(const QVariantMap& request, QVariantMap answer)
{
    if (text(request, "operation") == QStringLiteral("open") && text(answer, "error") == QStringLiteral("position_not_found"))
        answer[QStringLiteral("error")] = QStringLiteral("position_unseen");
    return answer;
}

// The answer to a question asked just before sending, for someone who wants to know what
// happened to their transaction: nothing was sent.
QVariantMap unsent(const QVariantMap& answer)
{
    static const QStringList unread { QStringLiteral("account_read_failed"), QStringLiteral("backend_error") };
    return unread.contains(text(answer, "error")) ? errorResult(QStringLiteral("check_unanswered")) : answer;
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
    return text(result, "error") == QStringLiteral("nonce_moved") ? errorResult(QStringLiteral("earlier_went_first")) : result;
}

// lez_core 0.8.1 as it was first published signs nothing, and gives no version or reason to tell
// it by. In a trial that shows as a refusal by the program, or as the wallet's error 99. Only for
// the plainest transaction does either mean that and nothing else.
bool cannotSign(const QVariantMap& trial)
{
    static const QRegularExpression internal(QStringLiteral("wallet FFI error 99\\b"));
    return trial.value(QStringLiteral("wouldRevert")).toBool() || text(trial, "error") == QStringLiteral("would_revert")
        || text(trial, "reason").contains(internal);
}

// What a claim through liquidation_module came to. Only the errors it documents as coming before
// anything is sent may be reported as that.
QVariantMap claimResult(QVariantMap result)
{
    const QString error = text(result, "error");
    if (error.isEmpty())
        return result;
    static const QStringList before { QStringLiteral("fee_rose"), QStringLiteral("wallet_submission_failed"),
        QStringLiteral("fee_payer_unread"), QStringLiteral("account_not_in_wallet"), QStringLiteral("wallet_busy"),
        QStringLiteral("config_missing"), QStringLiteral("dry_run_failed"), QStringLiteral("auction_not_found"),
        QStringLiteral("invalid_fee_payer"), QStringLiteral("bad_request") };
    if (error == QStringLiteral("refused")) {
        static const QStringList known { QStringLiteral("nothing_to_claim"), QStringLiteral("auction_running"),
                                         QStringLiteral("fee_payer_short") };
        const QVariantMap first = result.value(QStringLiteral("refusals")).toList().value(0).toMap();
        const bool named = known.contains(text(first, "code"));
        result[QStringLiteral("error")] = named ? text(first, "code") : QStringLiteral("claim_refused");
        result[QStringLiteral("reason")] = named ? QString() : text(first, "message");
    } else if (error == QStringLiteral("preview_changed")) {
        result[QStringLiteral("error")] = QStringLiteral("claim_changed");
    } else if (!before.contains(error)) {
        result[QStringLiteral("error")] = QStringLiteral("submission_unknown");
        if (text(result, "reason").isEmpty())
            result[QStringLiteral("reason")] = error;
    }
    return result;
}

// Leaves the app usable meanwhile. False when the process is ending.
bool pause(int milliseconds)
{
    QEventLoop loop;
    QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
    return loop.exec() == 0;
}

const QString PRIVATE = QStringLiteral("fromPrivate");
// The module's name for what was begun, in the flow's context, and which of its steps are proven.
const QString ACTION = QStringLiteral("privateAction");
const QString PROOFS = QStringLiteral("proofs");
const QString NAMES = QStringLiteral("stepNames");
// The gas one step of an operation with several took on the public testnet on 29 December 2026: the
// fees of TESTNET.md by the price of that time, 8. Withdrawing is the one without a debt, when closing.
const QMap<QString, quint64> GAS {
    { QStringLiteral("holding"), 42465 }, { QStringLiteral("open"), 164035 }, { QStringLiteral("mint"), 247660 },
    { QStringLiteral("repay"), 274161 }, { QStringLiteral("withdraw"), 103757 }, { QStringLiteral("close"), 18632 },
};
// Far above any fee, and low enough to multiply by those.
constexpr quint64 MOST_FEE = 1'000'000'000'000;
// What each step may cost at most. The network takes no more than the limit in the transaction.
const QString LIMITS = QStringLiteral("limits");
// The transaction that was given up for this one, empty if its ID isn't known.
const QString GAVE_UP = QStringLiteral("gaveUp");
// The owner's nonce that the first transaction has to have: that of one the person gave up on. If it
// has moved on, that one went through, and another would come on top of it.
const QString EXPECTED = QStringLiteral("expected");
const QString CLAIM = QStringLiteral("claim");
// A module that isn't loaded is waited for that long, on every call.
constexpr int PROBE_MILLISECONDS = 1500;
constexpr int PROBES = 3;
// Blocks are read for that long at a time. In between the app answers.
constexpr int LOOK_SECONDS = 2;
// That many are caught up with unasked. More is the user's to start.
constexpr int FEW_BLOCKS = 300;
// liquidation_module takes no more in one call.
constexpr qsizetype OWN_AUCTIONS_AT_ONCE = 200;
// By wallet: it came from its phrase, so there are accounts of which nothing says what they were.
const QString RESTORED = QStringLiteral("restored/");

// The most that rose() still lets through, for what is shown.
QString aQuarterMore(const QString& amount)
{
    const quint64 value = amount.toULongLong();
    return QString::number(value + value / 4);
}

// A quarter more than was shown is the same price; beyond that the user hasn't seen it.
bool rose(const QString& now, const QString& before)
{
    const auto times = [](const QString& amount, int factor) {
        QString product;
        int carry = 0;
        for (qsizetype at = amount.size() - 1; at >= 0; --at) {
            carry += amount.at(at).digitValue() * factor;
            product.prepend(QChar(u'0' + carry % 10));
            carry /= 10;
        }
        product.prepend(QString::number(carry));
        while (product.size() > 1 && product.startsWith(u'0'))
            product.remove(0, 1);
        return product;
    };
    return isLarger(times(now, 4), times(before, 5));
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
        },
        [this](const QString& step, const QVariantMap& request) { return checkStep(step, request); },
        [this](const QVariantMap& request) { return resumeSubmission(request); } });
    m_flow->setParent(this);
    connect(m_flow.get(), &OperationFlow::changed, this, [this] {
        QVariantMap flow = m_flow->value();
        if (text(flow, "error") == QStringLiteral("not_recorded"))
            flow[QStringLiteral("reason")] = recordsFile();
        // Another transaction had its nonce. Here the person knows of one.
        if (text(flow, "error") == QStringLiteral("transaction_replaced") && m_gaveUp.contains(text(flow, "ownerId"))) {
            flow[QStringLiteral("error")] = QStringLiteral("earlier_went_first");
            flow[QStringLiteral("reason")] = m_gaveUp.value(text(flow, "ownerId"));
        }
        setFlow(flow);
        if (text(flow, "state") == QStringLiteral("done")) {
            // The module learns that the last step went through, and puts its note away.
            QTimer::singleShot(0, this, [this, owner = text(flow, "ownerId")] { finishAction(owner); });
        }
        // An account whose opening was refused can still take the next one.
        static const QStringList maybeUsed { QStringLiteral("outcome_unreadable"), QStringLiteral("transaction_replaced"),
                                            QStringLiteral("transaction_reverted"),
                                            QStringLiteral("earlier_went_first") };
        if (text(flow, "kind") == QStringLiteral("open") && text(flow, "state") == QStringLiteral("failed")
            && flow.value(QStringLiteral("current")).toInt() == 0 && !maybeUsed.contains(text(flow, "error"))
            && text(flow.value(QStringLiteral("steps")).toList().value(0).toMap(), "status") == QStringLiteral("failed"))
            saveOwner(m_unusedOwner = text(flow, "ownerId"));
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
    setProofSeconds(settings().value(QStringLiteral("proofSeconds")).toInt());
    setRecordsFile(QDir::toNativeSeparators(notesFile()));
    m_refreshTimer.setParent(this);
    m_refreshTimer.setObjectName(QStringLiteral("refresh"));
    m_refreshTimer.setInterval(REFRESH_MILLISECONDS);
    connect(&m_refreshTimer, &QTimer::timeout, this, [this] {
        // The wallet reads balances again only after a new block, which can take minutes.
        if (isProving()) return;
        if (isBalanceUnread()) m_walletController->refresh();
        // Not between two steps, but a slow block mustn't leave old numbers on the page.
        if (!m_flow->isRunning() || m_flow->value().value(QStringLiteral("canStopWaiting")).toBool())
            refreshProtocol();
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
    m_lookTimer.setParent(this);
    m_lookTimer.setObjectName(QStringLiteral("look"));
    m_lookTimer.setSingleShot(true);
    connect(&m_lookTimer, &QTimer::timeout, this, &StablecoinUiBackend::lookOn);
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
    // A wallet restored from its phrase can make an account again that it had before. That may have
    // been the one of a private position, so only one that was never used counts as agreed to.
    for (int tries = 0; tries < 64; ++tries) {
        const QString made = m_walletController->createAccount(true);
        if (made.isEmpty())
            return {};
        const QString id = m_logos->lez_core.account_id_to_base58(made);
        const std::optional<bool> used = wasUsed(id);
        if (used && *used)
            continue;
        if (used)
            agreePublicUse({ id });
        return made;
    }
    return {};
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

bool StablecoinUiBackend::confirmRecoveryPhrase()
{
    const bool confirmed = m_walletController->confirmPhrase();
    syncWalletState();
    return confirmed;
}

QString StablecoinUiBackend::createNewDefault(QString password)
{
    const QPointer<StablecoinUiBackend> guard(this);
    const QString mnemonic = m_walletController->createDefaultWallet(password);
    if (!guard)
        return {};
    syncWalletState();
    if (!mnemonic.isEmpty())
        settings().remove(RESTORED + walletKey(m_walletController->state().storagePath));
    return mnemonic;
}

bool StablecoinUiBackend::restoreWallet(QString password, QString mnemonic)
{
    const QString storage = m_walletController->defaultStoragePath();
    // A folder that isn't there yet has no one spelling.
    QDir().mkpath(QFileInfo(storage).absolutePath());
    const QString mark = RESTORED + walletKey(storage);
    // Noted before it starts and for this wallet only, so that no end of the app can lose it. The
    // note goes again if there was a whole wallet here already, which a restore never touches.
    const bool before = settings().value(mark).toBool();
    settings().setValue(mark, true);
    m_restoreMark = before ? QString() : mark;
    const bool started = m_walletController->restoreWallet(password, mnemonic);
    wipe(mnemonic);
    if (!started)
        dropRestoreMark();
    return started;
}

QString StablecoinUiBackend::createNew(QString configPath, QString storagePath, QString password)
{
    const QPointer<StablecoinUiBackend> guard(this);
    const QString mnemonic = m_walletController->createWallet(
        configPath, storagePath, password);
    if (!guard)
        return {};
    syncWalletState();
    if (!mnemonic.isEmpty())
        settings().remove(RESTORED + walletKey(m_walletController->state().storagePath));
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

void StablecoinUiBackend::dropRestoreMark()
{
    if (!m_restoreMark.isEmpty())
        settings().remove(m_restoreMark);
    m_restoreMark.clear();
}

void StablecoinUiBackend::syncWalletState()
{
    const WalletUiState& state = m_walletController->state();
    // It ended. What it found, or half of it, keeps the note.
    if (!m_restoreMark.isEmpty() && state.syncStatus != QStringLiteral("restoring")) {
        if (state.syncError.startsWith(QStringLiteral("reopen_needed"))
            || QFileInfo::exists(unfinishedRestorePath(m_walletController->defaultStoragePath())))
            m_restoreMark.clear();
        else
            dropRestoreMark();
    }
    setIsWalletOpen(state.isWalletOpen);
    setWalletExists(state.walletExists);
    setConfigPath(state.configPath);
    setStoragePath(state.storagePath);
    setWalletHome(state.walletHome);
    setLastSyncedBlock(state.lastSyncedBlock);
    setCurrentBlockHeight(state.currentBlockHeight);
    setSequencerAddr(withoutLogin(state.sequencerAddress));
    setSequencerReachable(state.sequencerReachable);
    m_feePayer = state.isWalletOpen ? feePayer() : QString();
    setFeePayerId(m_feePayer);
    setFeePayerRead(!m_feePayer.isEmpty() && !isBalanceUnread(m_feePayer));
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
    m_liquidationTries = 0;
    // What is still being read was asked for the wallet as it was.
    m_refreshShown = ++m_refreshes;
    m_holdingsShown = ++m_holdingReads;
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
    setPrivateFunds({});
    setPrivateError({});
    m_lookTimer.stop();
    setLiquidations({});
}

void StablecoinUiBackend::forgetAwaited()
{
    m_awaitedOwner.clear();
    m_awaitedNonce.clear();
    m_catchUpTimer.stop();
    setBehindOwnerId({});
    setBehindExpired(false);
}

// The file, whatever network or program it is used with.
QString StablecoinUiBackend::walletKey(const QString& storage)
{
    const QString file = QFileInfo(storage).canonicalFilePath();
    // The same before the wallet is made as after it.
    const QString folder = QFileInfo(QFileInfo(storage).absolutePath()).canonicalFilePath();
    const QString wallet = !file.isEmpty() ? file : folder.isEmpty() ? QDir::cleanPath(storage)
        : folder + QLatin1Char('/') + QFileInfo(storage).fileName();
    return QString::fromLatin1(QCryptographicHash::hash(wallet.toUtf8(), QCryptographicHash::Sha256).toHex());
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
    return QString::fromLatin1(QCryptographicHash::hash(chain.toUtf8(), QCryptographicHash::Sha256).toHex());
}

QString StablecoinUiBackend::savedRecords(const QString& key, QVariantMap& records)
{
    Notes notes;
    const QString problem = readNotes(notes);
    records = notes.value(key);
    return problem;
}

QString StablecoinUiBackend::changeRecords(const QString& key, const std::function<void(QVariantMap&)>& change)
{
    if (key.isEmpty())
        return QStringLiteral("records_unread");
    const auto lock = notesLock();
    if (!lock->tryLock(LOCK_MILLISECONDS))
        return lock->error() == QLockFile::LockFailedError ? QStringLiteral("records_busy")
                                                           : QStringLiteral("not_recorded");
    Notes notes;
    if (const QString problem = readNotes(notes); !problem.isEmpty())
        return problem;
    const QVariantMap before = notes.value(key);
    QVariantMap records = before;
    change(records);
    OperationRecords::forgetStopped(records);
    if (records == before)
        return {};
    if (records.isEmpty())
        notes.remove(key);
    else
        notes[key] = records;
    return writeNotes(notes) ? QString() : QStringLiteral("not_recorded");
}

QString StablecoinUiBackend::saveRecord(const QVariantMap& context, const QVariantMap& record)
{
    QString refusal;
    const QString problem = changeRecords(text(context, "recordKey"), [&](QVariantMap& records) {
        refusal = OperationRecords::save(records, context, record);
    });
    return problem.isEmpty() ? refusal : problem;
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
    const QVariantMap open = records.value(OperationRecords::OPEN).toMap();
    if (!open.isEmpty() && !m_flow->isRunning() && !m_flow->isUnknown())
        m_flow->restore(open);
    showEarlier(records);
    return true;
}

void StablecoinUiBackend::setRecordsAside()
{
    if (recordsError() != QStringLiteral("records_damaged"))
        return;
    setAsideError(asideFailure());
    readRecords();
}

QString StablecoinUiBackend::asideFailure()
{
    const auto lock = notesLock();
    if (!lock->tryLock(LOCK_MILLISECONDS))
        return lock->error() == QLockFile::LockFailedError ? QStringLiteral("records_busy")
                                                           : QStringLiteral("aside_failed");
    // Again now: another copy of the app may have done this, and sent something since.
    Notes readable;
    if (readNotes(readable) != QStringLiteral("records_damaged"))
        return {};
    // The damaged file stays in place, and keeps blocking, until there is a copy of it and
    // a new one with all that can still be read: a transaction that is known stays known.
    QFile damaged(notesFile());
    if (!damaged.open(QIODevice::ReadOnly))
        return QStringLiteral("aside_failed");
    const QByteArray text = damaged.readAll();
    if (damaged.error() != QFileDevice::NoError)
        return QStringLiteral("aside_failed");
    damaged.close();
    const QString copy = QStringLiteral("%1.damaged-%2").arg(notesFile()).arg(QDateTime::currentMSecsSinceEpoch());
    if (!replaceFile(copy, text))
        return QStringLiteral("aside_failed");
    if (!writeNotes(readable)) {
        QFile::remove(copy);
        return QStringLiteral("aside_failed");
    }
    return {};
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
    for (const QVariant& entry : records.value(OperationRecords::GIVEN_UP).toList()) {
        const QVariantMap record = entry.toMap();
        shown << QVariantMap { { QStringLiteral("kind"), text(record, "kind") },
                               { QStringLiteral("ownerId"), text(record, "ownerId") },
                               { QStringLiteral("transactionId"), text(record, "transactionId") },
                               { QStringLiteral("recordId"), OperationRecords::id(record) },
                               { QStringLiteral("settled"), text(record, "settled") },
                               { QStringLiteral("followed"), record.value(QStringLiteral("followed")).toBool() },
                               { QStringLiteral("mayBeIncluded"), OperationFlow::mayBeIncluded(record) } };
    }
    setEarlierTransactions(shown);
}

bool StablecoinUiBackend::checkEarlier()
{
    const QString key = m_recordKey;
    QVariantMap records;
    if (key.isEmpty() || !savedRecords(key, records).isEmpty())
        return false;
    const QString givenUp = OperationRecords::GIVEN_UP;
    const QVariantList entries = records.value(givenUp).toList();
    if (entries.isEmpty()) {
        if (records.contains(OperationRecords::STOPPED))
            changeRecords(key, [](QVariantMap&) {});
        showEarlier(records);
        return true;
    }
    // By record, completed. One that can't be waiting any more stays, with what is known of it,
    // until the user has seen that: forgotten, the next click would do the same thing twice.
    QVariantMap checked;
    for (const QVariant& entry : entries) {
        QVariantMap record = entry.toMap();
        if (!text(record, "settled").isEmpty())
            continue;
        // A receipt says it at once. The nonces were read after it was sent, perhaps after
        // it was included, and then don't move for it any more.
        if (const QString id = text(record, "transactionId"); !id.isEmpty()) {
            const QString outcome = text(m_logos->stablecoin_module.transactionStatus(
                { { QStringLiteral("transactionId"), id } }), "transactionStatus");
            if (outcome == QStringLiteral("applied") || outcome == QStringLiteral("reverted")) {
                record[QStringLiteral("settled")] = outcome;
                checked[OperationRecords::id(record)] = record;
                continue;
            }
        }
        const QVariantMap now = signerNonces(record.value(QStringLiteral("context")).toMap());
        if (text(now, "status") != QStringLiteral("ok"))
            return false;
        if (OperationFlow::isPast(record, now.value(QStringLiteral("nonces")).toMap()))
            record[QStringLiteral("settled")] = QStringLiteral("moved");
        checked[OperationRecords::id(record)] = record;
    }
    const bool saved = changeRecords(key, [&](QVariantMap& current) {
        QVariantList kept;
        for (const QVariant& entry : current.value(givenUp).toList())
            kept << checked.value(OperationRecords::id(entry.toMap()), entry);
        if (kept.isEmpty())
            current.remove(givenUp);
        else
            current[givenUp] = kept;
        records = current;
    }).isEmpty();
    if (saved && key == m_recordKey)
        showEarlier(records);
    return saved;
}

void StablecoinUiBackend::stopWaiting()
{
    const QVariantMap record = m_flow->stopWaiting();
    if (record.isEmpty())
        return;
    const QString key = text(record.value(QStringLiteral("context")).toMap(), "recordKey");
    QVariantMap now;
    const bool saved = changeRecords(key, [&](QVariantMap& records) {
        OperationRecords::giveUp(records, record);
        now = records;
    }).isEmpty();
    if (saved && key == m_recordKey)
        showEarlier(now);
    // Takes it up again if it couldn't be written down, or the next step if another copy
    // of the app has sent that already.
    if (!saved || key != m_recordKey || now.contains(OperationRecords::OPEN))
        readRecords();
    refreshProtocol();
}

void StablecoinUiBackend::dismissEarlier(QString recordId)
{
    changeRecords(m_recordKey, [&](QVariantMap& records) {
        QVariantList kept;
        for (const QVariant& entry : records.value(OperationRecords::GIVEN_UP).toList())
            if (OperationRecords::id(entry.toMap()) != recordId || text(entry.toMap(), "settled").isEmpty())
                kept << entry;
        if (kept.isEmpty())
            records.remove(OperationRecords::GIVEN_UP);
        else
            records[OperationRecords::GIVEN_UP] = kept;
    });
    readRecords();
}

bool StablecoinUiBackend::setFeePayer(QString accountId)
{
    const bool set = m_walletController->setFeePayer(accountId);
    // It reports no change when it had already moved to that account by itself.
    syncWalletState();
    return set;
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
    if (!m_walletController->state().canSubmit() || isProving())
        return;
    // While a call is on its way another refresh can start and finish: the timer's, or the one
    // after a transaction. What this one brings then is older than what is shown.
    const quint64 number = ++m_refreshes;
    const auto isOld = [&] { return number < m_refreshShown; };
    const QVariantMap state = answered(m_logos->stablecoin_module.protocolState());
    if (isOld())
        return;
    m_refreshShown = number;
    // Keep the last good state on a failed read; the error says it may be old.
    setProtocolError(text(state, "error"));
    if (text(state, "status") == QStringLiteral("ok"))
        setProtocol(state.value(QStringLiteral("protocol")).toMap());
    const QVariantMap listed = answered(m_logos->stablecoin_module.positions(withSettings({})));
    const bool read = text(listed, "status") == QStringLiteral("ok");
    // The module names them in hex; everything else here is base58.
    QVariantList unread;
    for (const QVariant& account : listed.value(QStringLiteral("unreadAccounts")).toList())
        unread << m_logos->lez_core.account_id_to_base58(account.toString());
    if (isOld())
        return;
    setPositionsError(text(listed, "error"));
    if (read) {
        setPositions(listed.value(QStringLiteral("positions")).toList());
        setUnreadAccounts(unread);
        m_accountNonces = listed.value(QStringLiteral("accountNonces")).toMap();
    }
    checkCaughtUp();
    checkEarlier();
    // A module that hangs takes 20 seconds for each call, and the app's notes wait behind it.
    // Which accounts are private comes first: the lists of public ones leave them out.
    readPrivateFunds();
    if (!protocolError().isEmpty())
        setHoldingsError(protocolError());
    else
        readHoldings();
    readLiquidations();
    // Last: until the token accounts are read, an empty list isn't "no tokens".
    if (read && !isOld() && m_walletController->state().canSubmit())
        setPositionsLoaded(true);
}

void StablecoinUiBackend::checkCaughtUp()
{
    if (m_awaitedOwner.isEmpty())
        return;
    const QString owner = m_awaitedOwner;
    const QString hex = m_logos->lez_core.account_id_from_base58(owner);
    // Another refresh may have caught up meanwhile.
    if (owner != m_awaitedOwner)
        return;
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
    const quint64 number = ++m_holdingReads;
    const QVariantMap held = answered(m_logos->stablecoin_module.tokenHoldings());
    if (number < m_holdingsShown)
        return;
    m_holdingsShown = number;
    // After an error the last lists stay. Otherwise an account that is neither listed nor
    // named as unread holds nothing.
    if (text(held, "status") != QStringLiteral("ok")) {
        setHoldingsError(text(held, "error"));
        return;
    }
    const QVariantList unread = held.value(QStringLiteral("unreadAccounts")).toList();
    setHoldingsError(unread.isEmpty() ? QString() : HOLDINGS_INCOMPLETE);
    // The accounts of positions from private accounts aren't for anything public.
    QStringList apart = m_reserved + m_unknownOwners;
    // The program keeps an empty one at its own address, and the wallet that deployed it has that
    // address among its accounts. It isn't the person's to receive anything with.
    apart << text(protocol(), "programId");
    const auto largestFirst = [&](const char* token) {
        QVariantList found;
        for (const QVariant& entry : held.value(QLatin1String(token)).toList()) {
            const QVariantMap holding = entry.toMap();
            if (apart.contains(text(holding, "accountId")))
                continue;
            const QVariantMap row { { QStringLiteral("id"), text(holding, "accountId") },
                                    { QStringLiteral("balance"), text(holding, "balance") } };
            auto at = found.begin();
            while (at != found.end()
                   && !isLarger(text(row, "balance"), text(at->toMap(), "balance")))
                ++at;
            found.insert(at, row);
        }
        return found;
    };
    // One that was listed before and can't be read now still exists. It goes last: the app
    // uses the first, and that one should be an account it can read.
    const auto withUnread = [&](QVariantList found, const QVariantList& before) {
        for (const QVariant& row : before)
            if (unread.contains(row.toMap().value(QStringLiteral("id"))))
                found << row;
        return found;
    };
    setCollateralHoldings(withUnread(largestFirst("collateral"), collateralHoldings()));
    setStablecoinHoldings(withUnread(largestFirst("stablecoin"), stablecoinHoldings()));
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
    QString owner = m_unusedOwner.isEmpty() ? savedOwner() : m_unusedOwner;
    // A wallet restored from its phrase can make accounts again that it had before.
    for (int tries = 0; tries < 64; ++tries) {
        if (owner.isEmpty()) {
            const QString created = m_walletController->createAccount(true);
            if (created.isEmpty())
                return {};
            // The wallet names a new account in hex. Positions are listed in base58, and the view
            // matches the two.
            owner = m_logos->lez_core.account_id_to_base58(created);
            saveOwner(owner);
        }
        m_unusedOwner = owner;
        // Each time, not only after a start: what was sent since then is in public too.
        const std::optional<bool> used = wasUsed(owner);
        if (!used)
            return {};
        if (!*used)
            return owner;
        saveOwner({});
        m_unusedOwner.clear();
        owner.clear();
    }
    return {};
}

// Whether anybody ever did anything with an account, as far as the chain and the notes show.
// Nothing if they can't be read.
std::optional<bool> StablecoinUiBackend::wasUsed(const QString& owner)
{
    for (const QVariant& position : positions())
        if (text(position.toMap(), "ownerId") == owner)
            return true;
    const QVariantMap known = publicUse({ { QStringLiteral("operation"), QStringLiteral("open") }, { QStringLiteral("feePayerId"), owner } });
    if (text(known, "status") != QStringLiteral("ok") || text(known, "use") == QStringLiteral("unknown"))
        return std::nullopt;
    if (text(known, "use") == QStringLiteral("private"))
        return true;
    // Anything it signed is in public, also when nothing is left of it.
    const QVariantMap nonces = answered(m_logos->stablecoin_module.accountNonces(
        { { QStringLiteral("accountIds"), QVariantList { owner } } }));
    const QVariantMap read = answered(m_logos->stablecoin_module.accountFunds(
        { { QStringLiteral("accountIds"), QVariantList { owner } } }));
    const QVariantMap row = read.value(QStringLiteral("accounts")).toList().value(0).toMap();
    if (text(nonces, "status") != QStringLiteral("ok") || text(read, "status") != QStringLiteral("ok")
        || text(row, "accountId") != owner)
        return std::nullopt;
    return isPositive(text(nonces.value(QStringLiteral("nonces")).toMap(), owner.toLatin1().constData()))
        || isPositive(text(row, "native")) || !row.value(QStringLiteral("canHold")).toBool();
}

// The account an earlier run of the app made and didn't use.
QString StablecoinUiBackend::savedOwner()
{
    if (m_recordKey.isEmpty())
        return {};
    if (!m_unusedLock) {
        const QDir folder = QFileInfo(settings().fileName()).absoluteDir();
        folder.mkpath(QStringLiteral("."));
        auto lock = std::make_unique<QLockFile>(folder.filePath(QStringLiteral("StablecoinUI.unused-lock")));
        // Only the end of the process that holds it frees it, not its age.
        lock->setStaleLockTime(0);
        if (!lock->tryLock(0))
            return {};
        m_unusedLock = std::move(lock);
    }
    const QString owner = settings().value(QStringLiteral("unused/") + m_recordKey).toString();
    return !owner.isEmpty() && isInWallet(owner) ? owner : QString();
}

bool StablecoinUiBackend::isInWallet(const QString& accountId)
{
    const QString id = m_logos->lez_core.account_id_from_base58(accountId);
    const WalletAccountModel* accounts = accountModel();
    for (int at = 0; at < accounts->rowCount(); ++at) {
        const QString named = accounts->data(accounts->index(at), WalletAccountModel::AddressRole).toString();
        if (named == accountId || named.compare(id, Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

bool StablecoinUiBackend::saveOwner(const QString& ownerId)
{
    if (m_recordKey.isEmpty() || !m_unusedLock)
        return true;
    QSettings saved = settings();
    saved.setValue(QStringLiteral("unused/") + m_recordKey, ownerId);
    saved.sync();
    return saved.status() == QSettings::NoError;
}

QVariantMap StablecoinUiBackend::previewOperation(QVariantMap request)
{
    return answered(m_logos->stablecoin_module.previewOperation(withSettings(request)));
}

QVariantMap StablecoinUiBackend::projectPosition(QString ownerId, QString horizonMilliseconds)
{
    return answered(m_logos->stablecoin_module.projectPosition(
        withSettings({ { QStringLiteral("ownerId"), ownerId },
                       { QStringLiteral("horizonMilliseconds"), horizonMilliseconds } })));
}

QString StablecoinUiBackend::submitBlocker() const
{
    const WalletUiState& state = m_walletController->state();
    if (!state.canSubmit())
        return QStringLiteral("wallet_unavailable");
    const QString payer = feePayer();
    if (payer.isEmpty())
        return isBalanceUnread() ? QStringLiteral("fee_payer_unread") : QStringLiteral("fee_payer_required");
    return isBalanceUnread(payer) ? QStringLiteral("fee_payer_unread") : QString();
}

QString StablecoinUiBackend::feePayer() const
{
    // The shared wallet takes the next best account when it couldn't read the balance of the
    // one that pays. That would spend from an account the user didn't choose, or wasn't shown.
    const QString now = m_walletController->state().feePayerId;
    const QString chosen = settings().value(QStringLiteral("feePayer")).toString();
    if (!chosen.isEmpty() && now == chosen)
        return now;
    for (const QString& before : { chosen, m_feePayer })
        if (!before.isEmpty() && isBalanceUnread(before))
            return before;
    return now;
}

bool StablecoinUiBackend::isBalanceUnread(const QString& accountId) const
{
    // The wallet keeps a failed read as an empty balance; an account without any has "0".
    const WalletAccountModel* accounts = accountModel();
    for (int row = 0; row < accounts->rowCount(); ++row) {
        const QModelIndex account = accounts->index(row);
        if ((accountId.isEmpty()
             || accounts->data(account, WalletAccountModel::AddressRole).toString().toLower() == accountId)
            && accounts->data(account, WalletAccountModel::IsPublicRole).toBool()
            && accounts->data(account, WalletAccountModel::BalanceRole).toString().isEmpty())
            return true;
    }
    return false;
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
    if (operation == CLAIM)
        return { operation };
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

QVariantMap StablecoinUiBackend::checkStep(const QString& step, const QVariantMap& request)
{
    if (request.value(PRIVATE).toBool())
        return checkPrivately(step, request);
    // Closing works out each step from the chain when it sends it.
    if (step != QStringLiteral("holding") && step != QStringLiteral("mint"))
        return okResult();
    // The preview at the click can be some blocks ago. Ask again whether the amount still
    // holds, and until its own block. Also before the account for it is made: without the
    // mint it would cost its fee for nothing.
    const QVariantMap answer = afterOpening(request, unsent(previewOperation({ { QStringLiteral("operation"), QStringLiteral("mint") },
        { QStringLiteral("ownerId"), text(request, "ownerId") },
        { QStringLiteral("stablecoinAmount"), text(request, "stablecoinAmount") } })));
    if (text(answer, "status") != QStringLiteral("ok"))
        return answer;
    const QVariantMap preview = answer.value(QStringLiteral("preview")).toMap();
    if (!preview.value(QStringLiteral("allowed")).toBool())
        return errorResult(text(preview, "violation"));
    if (!text(preview, "violationLater").isEmpty())
        return errorResult(QStringLiteral("mint_too_late"));
    return okResult();
}

QVariantMap StablecoinUiBackend::submitStep(const QString& step, QVariantMap& request)
{
    if (request.value(PRIVATE).toBool())
        return submitPrivately(step, request);
    auto& module = m_logos->stablecoin_module;
    const Timeout timeout(SUBMIT_TIMEOUT_MILLISECONDS);
    logos::CallError error;
    // Only for the first one. Each of those after it has the next nonce.
    if (request.contains(OperationFlow::PASSED))
        request.remove(EXPECTED);
    if (step == QStringLiteral("fund"))
        return submitPrivately(step, request);
    // The page said that it costs no more.
    if (const QString limit = text(request.value(LIMITS).toMap(), step.toLatin1().constData()); !limit.isEmpty())
        request[QStringLiteral("maximumFee")] = limit;
    if (step == CLAIM) {
        // The module runs it on the programs first, and refuses what differs from this.
        const QVariantMap agreed { { QStringLiteral("auctionId"), text(request, "auctionId") },
                                   { QStringLiteral("collateral"), text(request, "collateralAmount") },
                                   { QStringLiteral("maximumFee"), text(request, "maximumFee") } };
        const QVariantMap sent = m_logos->liquidation_module.claimCollateral(
            { { QStringLiteral("auctionId"), text(request, "auctionId") }, { QStringLiteral("toId"), text(request, "toId") },
              { QStringLiteral("feePayerId"), text(request, "feePayerId") }, { QStringLiteral("agreed"), agreed } },
            &error, timeout);
        return error.ok() ? claimResult(sent) : submissionResult(sent, error);
    }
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
        QVariantMap asked { { QStringLiteral("accountId"), owner }, { QStringLiteral("asset"), QStringLiteral("stablecoin") },
                            { QStringLiteral("feePayerId"), m_logos->lez_core.account_id_to_base58(text(request, "feePayerId")) } };
        for (const QString& key : { QStringLiteral("maximumFee"), QStringLiteral("dryRun"), EXPECTED })
            if (request.contains(key))
                asked[key] = request.value(key);
        const QVariantMap result = m_logos->stablecoin_module.prepareHolding(asked, &error, timeout);
        request[QStringLiteral("userStablecoinHoldingId")] = owner;
        return submissionResult(result, error);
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
        result = afterOpening(request, module.generateDebt(submission, &error, timeout));
    } else if (step == QStringLiteral("repay")) {
        result = module.repayDebt(submission, &error, timeout);
    } else {
        return errorResult(QStringLiteral("bad_request"));
    }
    return submissionResult(result, error);
}

// The simplest transaction there is, tried out: one unit from the fee payer. If even that is
// refused for more than money or the network, the wallet module doesn't sign.
bool StablecoinUiBackend::walletCannotSign(const QString& ownerId)
{
    const QString payer = m_logos->lez_core.account_id_to_base58(feePayer());
    QString to = ownerId;
    const WalletAccountModel* accounts = accountModel();
    for (int row = 0; to == payer && row < accounts->rowCount(); ++row) {
        const QModelIndex account = accounts->index(row);
        if (accounts->data(account, WalletAccountModel::IsPublicRole).toBool())
            to = m_logos->lez_core.account_id_to_base58(accounts->data(account, WalletAccountModel::AddressRole).toString());
    }
    if (payer.isEmpty() || to.isEmpty() || to == payer)
        return false;
    return cannotSign(m_logos->stablecoin_module.transferFunds(
        { { QStringLiteral("asset"), QStringLiteral("native") }, { QStringLiteral("fromId"), payer },
          { QStringLiteral("toId"), to }, { QStringLiteral("amount"), QStringLiteral("1") },
          { QStringLiteral("signerId"), payer }, { QStringLiteral("feePayerId"), payer },
          { QStringLiteral("dryRun"), true } },
        nullptr, Timeout(SUBMIT_TIMEOUT_MILLISECONDS)));
}

QVariantMap StablecoinUiBackend::estimateFee(QVariantMap request)
{
    if (request.value(PRIVATE).toBool())
        return estimatePrivately(request);
    if (const QString blocker = submitBlocker(); !blocker.isEmpty())
        return errorResult(blocker);
    if (m_flow->isRunning() || m_flow->isUnknown())
        return errorResult(QStringLiteral("operation_running"));
    const QStringList steps = stepsFor(request);
    if (steps.isEmpty())
        return errorResult(QStringLiteral("bad_request"));
    QVariantMap trial = withSettings(request);
    trial[QStringLiteral("feePayerId")] = feePayer();
    trial[QStringLiteral("dryRun")] = true;
    QVariantMap result = submitStep(steps.first(), trial);
    // A trial sends nothing, so without an answer there is nothing to be unsure about.
    if (text(result, "status").isEmpty() || text(result, "error") == QStringLiteral("submission_unknown"))
        return errorResult(QStringLiteral("account_read_failed"));
    // Without a signature the program refuses it, as it would for a reason of its own.
    if (cannotSign(result) && walletCannotSign(text(request, "ownerId")))
        return errorResult(QStringLiteral("wallet_cannot_sign"));
    result[QStringLiteral("transactions")] = QString::number(steps.size());
    if (text(result, "status") != QStringLiteral("ok") || result.value(QStringLiteral("wouldRevert")).toBool())
        return result;
    // The later steps can't be tried out before the first is on the chain. They are worked out from
    // the price of gas now and what each of them took. Half as much again covers a price that rises
    // for a few blocks, a step that takes more, and the quarter that the wallet sets aside on top.
    bool known = false, priced = false, limited = false;
    const quint64 fee = text(result, "estimatedFee").toULongLong(&known);
    const quint64 price = text(result, "gasPrice").toULongLong(&priced);
    const quint64 least = text(result, "leastLimit").toULongLong(&limited);
    quint64 all = 0, most = 0;
    QVariantMap limits;
    for (const QString& step : steps) {
        const bool first = step == steps.first();
        // Nobody can agree to a price that isn't there.
        if (!known || !limited || fee >= MOST_FEE || least >= MOST_FEE
            || (!first && (!priced || price >= MOST_FEE / 1'000'000 || !GAS.contains(step))))
            return errorResult(QStringLiteral("account_read_failed"));
        const quint64 about = first ? fee : price * GAS.value(step);
        const quint64 limit = (first ? std::max(about, least) : about) * 3 / 2;
        all += about;
        most += limit;
        limits[step] = QString::number(limit);
    }
    if (steps.size() > 1)
        result[QStringLiteral("fees")] = QString::number(all);
    result[QStringLiteral("most")] = QString::number(most);
    result[LIMITS] = limits;
    return result;
}

QVariantMap StablecoinUiBackend::startOperation(QVariantMap request)
{
    // The position's own account pays for the private way, from what private accounts gave it.
    const bool hidden = request.value(PRIVATE).toBool();
    const bool claims = text(request, "operation") == CLAIM;
    // So does a claim for one that was opened from private accounts.
    bool itself = hidden;
    if (claims) {
        if (hidden || isProving())
            return errorResult(hidden ? QStringLiteral("bad_request") : QStringLiteral("operation_running"));
        if (const QString why = paysForItself(text(request, "ownerId"), itself); !why.isEmpty())
            return errorResult(why);
    }
    const auto blocker = [&] {
        return !itself ? submitBlocker()
            : m_walletController->state().canSubmit() ? QString() : QStringLiteral("wallet_unavailable");
    };
    if (const QString why = blocker(); !why.isEmpty())
        return errorResult(why);
    const QString payer = itself ? text(request, "ownerId") : feePayer();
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
    const QVariantMap agreedFee = request.take(QStringLiteral("agreedFee")).toMap();
    request.remove(LIMITS);
    request.remove(QStringLiteral("maximumFee"));
    const QStringList agreedAccounts = request.take(QStringLiteral("knownPublic")).toStringList();
    const bool agreedUnread = request.take(QStringLiteral("withoutLiquidations")).toBool();
    QVariantMap question = request.take(QStringLiteral("preview")).toMap();
    if (question.isEmpty())
        question = request;
    // Neither may it be started without knowing of one that can still go through.
    if (!checkEarlier())
        return errorResult(QStringLiteral("account_read_failed"));
    const QVariantList known = earlierTransactions();
    for (const QVariant& entry : known) {
        if (!text(entry.toMap(), "settled").isEmpty()) {
            // The numbers beside the notice are to be the ones after it.
            refreshProtocol();
            return errorResult(QStringLiteral("earlier_settled"));
        }
    }
    if (!itself) {
        QVariantMap asked { { QStringLiteral("feePayerId"), m_logos->lez_core.account_id_to_base58(payer) },
                            { QStringLiteral("agreed"), QVariant(agreedAccounts).toList() } };
        for (const char* key : { "operation", "ownerId", "userCollateralHoldingId", "userStablecoinHoldingId" })
            asked[QLatin1String(key)] = text(request, key);
        const QVariantMap tied = publicUse(asked);
        if (text(tied, "status") != QStringLiteral("ok"))
            return tied;
        if (const QString use = text(tied, "use"); use != QStringLiteral("fine")) {
            // The page shows it as what it is from here on.
            refreshProtocol();
            QVariantMap result = errorResult(text(tied, "reason"));
            if (use == QStringLiteral("may_be_private"))
                result[QStringLiteral("accounts")] = tied.value(QStringLiteral("accounts")).toStringList();
            return result;
        }
    }
    const int waiting = int(known.size());
    // Going on gives up what is out for this position, and for no other one.
    const bool givesUp = std::any_of(known.begin(), known.end(), [&](const QVariant& entry) {
        return text(entry.toMap(), "ownerId") == owner;
    });
    const QString earlier = waiting > told ? QStringLiteral("earlier_waiting")
        : waiting < told ? QStringLiteral("earlier_transaction") : QString();
    const bool closing = text(request, "operation") == QStringLiteral("close");
    question[QStringLiteral("shown")] = shown;
    // Nothing about a position changes when what is left beside it is moved.
    const bool besides = claims || hidden && (text(request, "operation") == QStringLiteral("hide")
        || (closing && request.take(QStringLiteral("isClosed")).toBool()));
    if (besides && !earlier.isEmpty())
        return errorResult(earlier);
    const QVariantMap answer = besides ? okResult() : unsent(previewOperation(question));
    if (text(answer, "status") != QStringLiteral("ok"))
        return answer;
    const QVariantMap preview = answer.value(QStringLiteral("preview")).toMap();
    if (besides) {
        // Goes on below.
    } else if (!earlier.isEmpty() || shown.isEmpty() || preview.value(QStringLiteral("changed")).toBool()
        || !preview.value(QStringLiteral("allowed")).toBool()
        || !text(preview, "violationLater").isEmpty()) {
        QVariantMap result = errorResult(earlier.isEmpty() ? QStringLiteral("preview_changed") : earlier);
        result[QStringLiteral("preview")] = preview;
        refreshProtocol();
        return result;
    }

    if (claims) {
        const QVariantMap now = previewClaim(request);
        if (text(now, "status") != QStringLiteral("ok"))
            return now;
        if (text(now, "collateral") != text(request, "collateralAmount") || text(now, "toId") != text(request, "toId"))
            return errorResult(QStringLiteral("claim_changed"));
        // Everybody sees who pays, so it is the one that was shown or nobody.
        if (request.take(QStringLiteral("payerId")).toString() != text(now, "payerId"))
            return errorResult(QStringLiteral("claim_payer_changed"));
        // As for the private way: a quarter more is the same price.
        if (rose(text(now, "setAside"), text(agreedFee, "setAside"))
            || (now.contains(QStringLiteral("feeEach")) && text(agreedFee, "transactions") != QStringLiteral("2")))
            return errorResult(QStringLiteral("fee_rose"));
        request[QStringLiteral("maximumFee")] = text(now, "setAside");
        // Without this its own account can't pay, and gets the fee first.
        request.remove(QStringLiteral("feeEach"));
        if (now.contains(QStringLiteral("feeEach")))
            for (const char* key : { "feeEach", "estimatedFee" })
                request[QLatin1String(key)] = now.value(QLatin1String(key));
    }
    // While its collateral is unclaimed the fees on the position's own account are needed. Closing
    // and moving them away would leave the claim without.
    const QStringList moved = request.value(QStringLiteral("assets")).toStringList();
    const bool empties = closing || (text(request, "operation") == QStringLiteral("hide")
        && (moved.isEmpty() || moved.contains(QStringLiteral("native"))));
    if (closing && hidden && !agreedUnread && perhapsLiquidated(owner))
        return errorResult(QStringLiteral("liquidations_unread"));
    if (empties && hidden) {
        for (const QVariant& row : liquidations().value(QStringLiteral("rows")).toList())
            if (const QString status = text(row.toMap(), "status"); text(row.toMap(), "positionId") == owner
                && (status == QStringLiteral("open") || status == QStringLiteral("claimable")))
                return errorResult(QStringLiteral("claim_first"));
    }
    // Closing continues from what is left on the chain now, not at the last read.
    if (closing) {
        refreshProtocol();
        request[QStringLiteral("maximumBurn")]
            = text(question, "operation") == QStringLiteral("repay") ? text(question, "stablecoinAmount")
                                                                     : QStringLiteral("0");
    }
    QStringList steps;
    if (hidden) {
        // The module plans it, makes the accounts it needs and writes it down. Nothing is sent yet.
        const QVariantMap begun = beginPrivately(request, agreedFee, givesUp);
        if (text(begun, "status") != QStringLiteral("ok")) {
            QVariantMap result = begun;
            if (!besides && text(begun, "error") == QStringLiteral("fee_rose"))
                result[QStringLiteral("preview")] = preview;
            return result;
        }
        steps = request.take(NAMES).toStringList();
        if (steps.isEmpty() && besides) {
            // Nothing is left there.
            refreshProtocol();
            return okResult();
        }
    } else {
        steps = stepsFor(request);
        if (claims && request.contains(QStringLiteral("feeEach"))) {
            const QVariantMap begun = beginPrivately(request, agreedFee, givesUp);
            if (text(begun, "status") != QStringLiteral("ok"))
                return begun;
            steps = request.take(NAMES).toStringList() + steps;
        }
    }
    if (steps.contains(QStringLiteral("holding"))) {
        // Not having seen an account for the stablecoin is not the same as having none, and
        // a second one would cost a fee and split what the user has.
        const QString wallet = m_flowWallet;
        readHoldings();
        if (wallet != m_flowWallet)
            return errorResult(QStringLiteral("wallet_unavailable"));
        const bool found = holdingsError() == HOLDINGS_INCOMPLETE && !stablecoinHoldings().isEmpty();
        if ((!holdingsError().isEmpty() && !found) || text(protocol(), "stablecoinDefinitionId").isEmpty())
            return errorResult(QStringLiteral("holdings_unread"));
        if (!stablecoinHoldings().isEmpty()) {
            QVariantMap result = errorResult(QStringLiteral("holding_found"));
            result[QStringLiteral("preview")] = preview;
            return result;
        }
    }
    if (steps.isEmpty())
        return errorResult(closing ? QStringLiteral("position_not_found") : QStringLiteral("bad_request"));
    request = withSettings(request);
    request.remove(QStringLiteral("dryRun"));
    // Its nonce is watched beside the owner's. The owner signs every step of the private way,
    // whoever pays, and the wallet's payer may be busy with something else.
    request[QStringLiteral("feePayerId")] = payer;
    request[QStringLiteral("recordKey")] = m_recordKey;
    if (!itself && !claims) {
        const QVariantMap limits = agreedFee.value(LIMITS).toMap();
        for (const QString& step : steps)
            if (!isPositive(limits.value(step).toString()))
                return errorResult(QStringLiteral("fee_rose"));
        request[LIMITS] = limits;
    }
    // The reads above let other calls in, and the wallet's own reads of its balances.
    if (const QString why = blocker(); !why.isEmpty())
        return errorResult(why);
    if (!itself && feePayer() != payer)
        return errorResult(QStringLiteral("fee_payer_changed"));
    if (m_flow->isRunning() || m_flow->isUnknown() || m_recordKey.isEmpty())
        return errorResult(QStringLiteral("operation_running"));
    // From here on, nonces that move can be this one's as well as an earlier one's.
    if (waiting > 0) {
        const QString problem = changeRecords(m_recordKey, [](QVariantMap& records) {
            QVariantList given = records.value(OperationRecords::GIVEN_UP).toList();
            for (QVariant& entry : given) {
                QVariantMap record = entry.toMap();
                record[QStringLiteral("followed")] = true;
                entry = record;
            }
            if (!given.isEmpty())
                records[OperationRecords::GIVEN_UP] = given;
        });
        if (!problem.isEmpty())
            return errorResult(problem);
    }
    // Making an account starts the wallet's session anew, and that forgets m_unusedOwner.
    if (owner == m_unusedOwner
        || (!m_recordKey.isEmpty() && settings().value(QStringLiteral("unused/") + m_recordKey).toString() == owner)) {
        // Before anything is sent: no later run may take it for unused.
        if (!saveOwner({}))
            return errorResult(QStringLiteral("records_busy"));
        m_unusedOwner.clear();
    }
    if (!itself) {
        QStringList used { owner, m_logos->lez_core.account_id_to_base58(payer) };
        for (const char* key : { "userCollateralHoldingId", "userStablecoinHoldingId" })
            if (const QString id = text(request, key); !id.isEmpty())
                used << id;
        // An opening in public also takes back what was left from trying the private way first.
        agreePublicUse(used, text(request, "operation") == QStringLiteral("open") ? owner : QString());
    }
    request.remove(EXPECTED);
    if (givesUp) {
        QVariantMap records;
        savedRecords(m_recordKey, records);
        for (const QVariant& entry : records.value(OperationRecords::GIVEN_UP).toList()) {
            const QVariantMap record = entry.toMap();
            const QString nonce = text(record.value(QStringLiteral("before")).toMap(), owner.toLatin1().constData());
            if (text(record, "ownerId") == owner && text(record, "settled").isEmpty() && !nonce.isEmpty())
                request[EXPECTED] = QVariantMap { { QStringLiteral("accountId"), owner }, { QStringLiteral("nonce"), nonce } };
        }
    }
    m_gaveUp.clear();
    if (request.contains(GAVE_UP))
        m_gaveUp[owner] = text(request, "gaveUp");
    m_flow->start(text(request, "operation"), owner, steps, request);
    return okResult();
}

void StablecoinUiBackend::dismissFlow()
{
    m_flow->clear();
}

// They never pay for, or take part in, what the user does in public. One that only may be such an
// account can still be chosen to pay: the person is asked about it first.
void StablecoinUiBackend::keepApart()
{
    QStringList ids;
    for (const QString& id : std::as_const(m_reserved)) {
        if (!m_walletIds.contains(id))
            m_walletIds[id] = m_logos->lez_core.account_id_from_base58(id);
        ids << id << m_walletIds.value(id);
    }
    m_walletController->setReserved(ids);
}

// Whether accounts for something public have to do with a private position, as the module knows it.
QVariantMap StablecoinUiBackend::publicUse(QVariantMap request)
{
    request[QStringLiteral("positions")] = positions();
    request[QStringLiteral("restored")] = settings().value(RESTORED + walletKey(m_flowWallet)).toBool();
    return answered(m_logos->stablecoin_module.checkPublicUse(request));
}

// The person uses these in public from here on and isn't asked about them again.
void StablecoinUiBackend::agreePublicUse(const QStringList& accounts, const QString& opening)
{
    QVariantMap request { { QStringLiteral("accountIds"), QVariant(accounts).toList() } };
    if (!opening.isEmpty()) {
        request[QStringLiteral("operation")] = QStringLiteral("open");
        request[QStringLiteral("ownerId")] = opening;
    }
    m_logos->stablecoin_module.agreePublicUse(request);
}

bool StablecoinUiBackend::perhapsLiquidated(const QString& ownerId) const
{
    const QVariantMap state = protocol();
    if (state.contains(QStringLiteral("liquidation")) && state.value(QStringLiteral("liquidation")).toMap().isEmpty())
        return false;
    const QVariantMap known = liquidations();
    if (text(known, "state") == QStringLiteral("ready") && text(known, "coverage") == QStringLiteral("complete"))
        return false;
    for (const QVariant& position : positions()) {
        const QVariantMap standing = position.toMap().value(QStringLiteral("standing")).toMap();
        if (text(position.toMap(), "ownerId") == ownerId)
            return !isPositive(text(standing, "collateralAmount")) && !isPositive(text(standing, "normalizedDebtAmount"));
    }
    return false;
}

// Of a position that is open, but without the stablecoins that were asked for with it.
bool StablecoinUiBackend::dismissUnfinished(QString ownerId)
{
    if (m_flow->isRunning() || m_flow->isUnknown()
        || text(m_logos->stablecoin_module.dismissPrivate({ { QStringLiteral("ownerId"), ownerId } }), "status") != QStringLiteral("ok"))
        return false;
    refreshProtocol();
    return true;
}

// What the module has to know of it, and no more.
QVariantMap StablecoinUiBackend::privateRequest(const QVariantMap& request) const
{
    QVariantMap asked;
    for (const char* key : { "operation", "ownerId", "collateralAmount", "stablecoinAmount", "nativeAmount", "maximumBurn" })
        if (const QString value = text(request, key); !value.isEmpty())
            asked[QLatin1String(key)] = value;
    if (request.contains(QStringLiteral("assets")))
        asked[QStringLiteral("assets")] = QVariant(request.value(QStringLiteral("assets")).toStringList()).toList();
    return withSettings(asked);
}

// Has the module begin it, and puts what the steps need into the request.
QVariantMap StablecoinUiBackend::beginPrivately(QVariantMap& request, const QVariantMap& agreedFee, bool giveUpLast)
{
    auto& module = m_logos->stablecoin_module;
    const Timeout timeout(PRIVATE_TIMEOUT_MILLISECONDS);
    QVariantMap asked = privateRequest(request), fee;
    for (const char* key : { "estimatedFee", "feeEach", "gasPrice", "setAside", "transactions" })
        fee[QLatin1String(key)] = text(agreedFee, key);
    asked[QStringLiteral("agreedFee")] = fee;
    if (giveUpLast)
        asked[QStringLiteral("giveUpLast")] = true;
    QVariantMap begun = answered(module.startPrivate(asked, nullptr, timeout));
    request.remove(GAVE_UP);
    // The module knows of a transaction that this app has no record of: another app sent it, or the
    // record is gone. Giving up on it is the person's choice: they are told once it is as old as any
    // other may get, and press again. The module sends the next one only with the same nonce.
    if (const QString sent = text(begun, "sentAt"); !giveUpLast && !sent.isEmpty()
        && text(begun, "status") != QStringLiteral("ok") && text(begun, "state") != QStringLiteral("working")) {
        const QString which = text(begun, "actionId") + sent;
        if (QDateTime::currentMSecsSinceEpoch() - sent.toLongLong() <= m_flow->limitMilliseconds)
            return errorResult(QStringLiteral("earlier_elsewhere"));
        if (m_toldOf != which) {
            m_toldOf = which;
            return errorResult(QStringLiteral("earlier_give_up"));
        }
        const QString transaction = text(begun, "transactionId");
        asked[QStringLiteral("giveUpLast")] = true;
        begun = answered(module.startPrivate(asked, nullptr, timeout));
        // For saying which of the two it was.
        if (text(begun, "status") == QStringLiteral("ok"))
            request[GAVE_UP] = transaction;
    }
    if (text(begun, "error") == QStringLiteral("earlier_went_first"))
        begun[QStringLiteral("reason")] = text(begun, "transactionId");
    if (text(begun, "status") != QStringLiteral("ok"))
        return begun;
    QStringList names, proofs;
    for (const QVariant& entry : begun.value(QStringLiteral("steps")).toList()) {
        names << text(entry.toMap(), "name");
        if (entry.toMap().value(QStringLiteral("proof")).toBool())
            proofs << names.last();
    }
    request[ACTION] = text(begun, "actionId");
    request[PROOFS] = proofs;
    request[NAMES] = names;
    learnAccounts(text(request, "ownerId"));
    return begun;
}

// The module may have made accounts: the wallet's list shows them, and public things leave them out.
void StablecoinUiBackend::learnAccounts(const QString& ownerId)
{
    const QVariantMap known = m_logos->stablecoin_module.privateAccounts({ { QStringLiteral("ownerIds"), QVariantList { ownerId } } });
    const QVariantMap row = known.value(QStringLiteral("positions")).toMap().value(ownerId).toMap();
    if (row.value(QStringLiteral("isPrivate")).toBool())
        for (const QString& id : { ownerId, text(row, "till") })
            if (!id.isEmpty() && !m_reserved.contains(id))
                m_reserved << id;
    bool isNew = false;
    for (const char* which : { "till", "coins", "back", "change" })
        if (const QString id = text(row, which); !id.isEmpty())
            isNew = isNew || !isInWallet(id);
    if (isNew)
        m_walletController->refresh();
    keepApart();
}

// Sends nothing: it only has the module look at what became of the last step.
void StablecoinUiBackend::finishAction(const QString& ownerId)
{
    const QPointer<StablecoinUiBackend> guard(this);
    const QString wallet = m_flowWallet;
    auto& module = m_logos->stablecoin_module;
    for (int tries = 0; tries <= CHAIN_TRIES; ++tries) {
        const QVariantMap known = module.privateAccounts({ { QStringLiteral("ownerIds"), QVariantList { ownerId } } });
        const QString id = text(known.value(QStringLiteral("positions")).toMap().value(ownerId).toMap(), "actionId");
        if (!guard || id.isEmpty() || wallet != m_flowWallet || m_flow->isRunning())
            return;
        const QVariantMap answer = module.nextPrivateStep({ { QStringLiteral("actionId"), id }, { QStringLiteral("onlyCheck"), true } },
                                                          nullptr, Timeout(PRIVATE_TIMEOUT_MILLISECONDS));
        static const QStringList open { QStringLiteral("waiting"), QStringLiteral("unknown") };
        if (!guard || !(open.contains(text(answer, "state")) || answer.value(QStringLiteral("askAgain")).toBool())
            || !pause(CATCH_UP_MILLISECONDS) || !guard || wallet != m_flowWallet || m_flow->isRunning())
            return;
    }
}

QVariantMap StablecoinUiBackend::estimatePrivately(QVariantMap request)
{
    if (!m_walletController->state().canSubmit())
        return errorResult(QStringLiteral("wallet_unavailable"));
    if (m_flow->isRunning() || m_flow->isUnknown() || isProving())
        return errorResult(QStringLiteral("operation_running"));
    // The most a closing may burn, as when it starts.
    const QVariantMap question = request.value(QStringLiteral("preview")).toMap();
    if (text(question, "operation") == QStringLiteral("repay"))
        request[QStringLiteral("maximumBurn")] = text(question, "stablecoinAmount");
    const QVariantMap result = answered(m_logos->stablecoin_module.previewPrivate(
        privateRequest(request), nullptr, Timeout(PRIVATE_TIMEOUT_MILLISECONDS)));
    // Trying out a move can have made the wallet's first private account.
    if (result.value(QStringLiteral("madeAccount")).toBool())
        m_walletController->refresh();
    return result;
}

QVariantMap StablecoinUiBackend::checkPrivately(const QString& step, const QVariantMap& request)
{
    const QString wallet = m_flowWallet, action = request.value(ACTION).toString();
    QVariantMap skip = okResult();
    skip[QStringLiteral("skip")] = true;
    if (action == m_actionDone)
        return skip;
    for (int tries = 0;; ++tries) {
        QVariantMap answer = answered(m_logos->stablecoin_module.nextPrivateStep(
            { { QStringLiteral("actionId"), action }, { QStringLiteral("onlyCheck"), true } },
            nullptr, Timeout(PRIVATE_TIMEOUT_MILLISECONDS)));
        if (wallet != m_flowWallet)
            return errorResult(QStringLiteral("wallet_unavailable"));
        const bool ok = text(answer, "status") == QStringLiteral("ok");
        const QString state = text(answer, "state");
        // The last one sent is no longer waiting, and nobody can say what became of it.
        if (ok && state == QStringLiteral("unsure"))
            return errorResult(QStringLiteral("outcome_unreadable"));
        // The module counts along, and leaves out what there is nothing left to do for.
        if (ok && state == QStringLiteral("done")) {
            m_actionDone = action;
            return skip;
        }
        if (ok && state == QStringLiteral("ready"))
            return text(answer, "step") == step ? okResult() : skip;
        answer = ok ? errorResult(QStringLiteral("check_unanswered")) : unsent(answer);
        // The receipt is there, and the node that was asked can still be a block behind.
        const bool again = ok || answer.value(QStringLiteral("askAgain")).toBool()
            || text(answer, "error") == QStringLiteral("check_unanswered");
        if (!again || tries == CHAIN_TRIES || !pause(CATCH_UP_MILLISECONDS))
            return answer;
        if (wallet != m_flowWallet)
            return errorResult(QStringLiteral("wallet_unavailable"));
    }
}

QVariantMap StablecoinUiBackend::submitPrivately(const QString& step, const QVariantMap& request)
{
    const bool proof = request.value(PROOFS).toStringList().contains(step);
    // One proof at a time, and nobody asks the wallet anything meanwhile.
    const qint64 since = QDateTime::currentMSecsSinceEpoch();
    if (proof) {
        m_walletController->setPaused(true);
        setProvingSince(QString::number(since));
    }
    const QPointer<StablecoinUiBackend> guard(this);
    logos::CallError error;
    // The module goes on with it if this app is closed, and the record of it has the same name.
    QVariantMap result = m_logos->stablecoin_module.nextPrivateStep(
        { { QStringLiteral("actionId"), request.value(ACTION) }, { QStringLiteral("step"), step },
          { QStringLiteral("submissionId"), request.value(QStringLiteral("recordId")) } },
        &error, Timeout(PRIVATE_TIMEOUT_MILLISECONDS));
    if (!guard)
        return {};
    if (error.ok() && text(result, "state") == QStringLiteral("working")) {
        result = proven(text(result, "submissionId"), since);
        if (!guard)
            return {};
    } else if (error.ok() && text(result, "status") == QStringLiteral("ok") && text(result, "transactionId").isEmpty()) {
        const QString reason = text(result, "reason");
        result = errorResult(QStringLiteral("submission_unknown"));
        result[QStringLiteral("reason")] = reason;
    }
    if (proof) {
        setProvingSince({});
        m_walletController->setPaused(false);
        if (!text(result, "transactionId").isEmpty()) {
            setProofSeconds(int((QDateTime::currentMSecsSinceEpoch() - since) / 1000));
            settings().setValue(QStringLiteral("proofSeconds"), proofSeconds());
        }
    }
    if (error.ok() && text(result, "error") == QStringLiteral("fee_rose"))
        return errorResult(QStringLiteral("fees_went_up"));
    return submissionResult(result, error);
}

// What a proof came to, once it is done. Without an answer it may have been sent.
QVariantMap StablecoinUiBackend::proven(const QString& submissionId, qint64 since)
{
    const QPointer<StablecoinUiBackend> guard(this);
    int silent = 0;
    while (silent < SILENCES && QDateTime::currentMSecsSinceEpoch() - since < PROOF_TIMEOUT_MILLISECONDS) {
        logos::CallError lost;
        const QVariantMap known = m_logos->stablecoin_module.submissionState(
            { { QStringLiteral("submissionId"), submissionId } }, &lost);
        if (!guard)
            return {};
        // Ended, and started again since: it knows nothing any more.
        if (lost.code == "object_unavailable" || (lost.ok() && text(known, "status") != QStringLiteral("ok")))
            break;
        if (lost.ok() && text(known, "state") != QStringLiteral("working"))
            return known.value(QStringLiteral("result")).toMap();
        silent = lost.ok() ? 0 : silent + 1;
        if (!pause(PROOF_POLL_MILLISECONDS) || !guard)
            return {};
    }
    return errorResult(QStringLiteral("submission_unknown"));
}

QVariantMap StablecoinUiBackend::resumeSubmission(const QVariantMap& request)
{
    // A claim can have a step with a proof as well.
    if (!request.value(PRIVATE).toBool() && !request.contains(QStringLiteral("feeEach")))
        return {};
    logos::CallError error;
    const QVariantMap known = m_logos->stablecoin_module.submissionState(
        { { QStringLiteral("submissionId"), request.value(QStringLiteral("recordId")) } }, &error);
    // No answer, or a module that was started since, says nothing: then the nonce tells.
    if (!error.ok() || text(known, "status") != QStringLiteral("ok"))
        return {};
    if (text(known, "state") == QStringLiteral("working"))
        return { { QStringLiteral("state"), QStringLiteral("working") } };
    const QVariantMap result = known.value(QStringLiteral("result")).toMap();
    if (const QString id = text(result, "transactionId"); !id.isEmpty())
        return { { QStringLiteral("transactionId"), id } };
    if (text(result, "error").isEmpty() || text(result, "error") == QStringLiteral("submission_unknown"))
        return {};
    return result;
}

void StablecoinUiBackend::readPrivateFunds()
{
    if (isProving() || !m_walletController->state().canSubmit() || m_recordKey.isEmpty())
        return;
    const quint64 session = m_shownSession;
    QVariantMap shown = answered(m_logos->stablecoin_module.unfinishedPrivate({ { QStringLiteral("positions"), positions() } }));
    if (session != m_shownSession)
        return;
    if (text(shown, "status") != QStringLiteral("ok")) {
        setPrivateError(text(shown, "error"));
        return;
    }
    setPrivateError(shown.value(QStringLiteral("complete")).toBool() ? QString() : HOLDINGS_INCOMPLETE);
    m_reserved = shown.value(QStringLiteral("reserved")).toStringList();
    m_unknownOwners = shown.value(QStringLiteral("unknown")).toStringList();
    keepApart();
    for (const char* inside : { "status", "error", "complete", "reserved", "notesLost" })
        shown.remove(QLatin1String(inside));
    setPrivateFunds(shown);
}

void StablecoinUiBackend::showLiquidations(const QVariantMap& changes)
{
    QVariantMap shown = liquidations();
    for (auto change = changes.cbegin(); change != changes.cend(); ++change)
        shown[change.key()] = change.value();
    setLiquidations(shown);
}

void StablecoinUiBackend::readLiquidations()
{
    if (m_lookBusy || m_liquidationTries >= PROBES || protocol().isEmpty() || !m_walletController->state().canSubmit())
        return;
    const quint64 session = m_shownSession;
    auto& module = m_logos->liquidation_module;
    const auto show = [&](const char* state, const QString& error = {}) {
        if (session == m_shownSession)
            showLiquidations({ { QStringLiteral("state"), QLatin1String(state) }, { QStringLiteral("error"), error } });
    };
    // The engine itself says whether it takes liquidations. That is set once and stays.
    if (const QVariantMap state = protocol(); state.contains(QStringLiteral("liquidation"))
        && state.value(QStringLiteral("liquidation")).toMap().isEmpty()) {
        show("never");
        return;
    }
    logos::CallError error;
    const QVariantMap program = answered(module.programInfo(&error, Timeout(PROBE_MILLISECONDS)));
    if (session != m_shownSession)
        return;
    if (!error.ok()) {
        // Starting up, or not installed. Asking goes on a few times only: each waits.
        if (error.code == "object_unavailable") {
            ++m_liquidationTries;
            show("missing");
        } else {
            show("failed", QStringLiteral("account_read_failed"));
        }
        return;
    }
    m_liquidationTries = 0;
    if (text(program, "error") == QStringLiteral("config_missing")) {
        show("none");
        return;
    }
    const QVariantMap about = answered(module.deployment(&error));
    if (text(about, "status") != QStringLiteral("ok")) {
        show("failed", text(about, "error"));
        return;
    }
    // It may be there for another stablecoin. What it then finds isn't about these positions.
    const QString theirs = text(about.value(QStringLiteral("deployment")).toMap(), "stablecoinProgramId");
    const QString ours = text(answered(m_logos->stablecoin_module.programInfo()), "programId");
    if (theirs.isEmpty() || ours.isEmpty() || theirs != ours) {
        if (theirs.isEmpty() || ours.isEmpty())
            show("failed", QStringLiteral("account_read_failed"));
        else
            show("none");
        return;
    }
    // A position is its owner's account, and only a public one of this wallet can be one. One that
    // is gone was perhaps liquidated, so all are asked about and not only the listed positions.
    QVariantList ids;
    const WalletAccountModel* accounts = accountModel();
    for (int row = 0; row < accounts->rowCount(); ++row) {
        const QModelIndex account = accounts->index(row);
        if (accounts->data(account, WalletAccountModel::IsPublicRole).toBool())
            ids << m_logos->lez_core.account_id_to_base58(accounts->data(account, WalletAccountModel::AddressRole).toString());
    }
    // All of them are looked at, or it isn't said to be complete.
    QString coverage = QStringLiteral("complete");
    QVariantList rows;
    int last = 0, scanned = 0;
    for (qsizetype from = 0; from < ids.size(); from += OWN_AUCTIONS_AT_ONCE) {
        const QVariantList some = ids.mid(from, OWN_AUCTIONS_AT_ONCE);
        const QVariantMap found = answered(module.ownAuctions({ { QStringLiteral("positionIds"), some } }, &error));
        if (session != m_shownSession)
            return;
        if (!error.ok() || text(found, "status") != QStringLiteral("ok")) {
            show("failed", error.ok() ? text(found, "error") : QStringLiteral("account_read_failed"));
            return;
        }
        for (const QVariant& row : found.value(QStringLiteral("auctions")).toList())
            if (some.contains(text(row.toMap(), "positionId")))
                rows << row;
        if (coverage == QStringLiteral("complete"))
            coverage = text(found, "coverage");
        last = found.value(QStringLiteral("block")).toInt();
        scanned = found.value(QStringLiteral("scannedTo")).toInt();
    }
    showLiquidations({ { QStringLiteral("state"), QStringLiteral("ready") }, { QStringLiteral("error"), QString() },
                       { QStringLiteral("coverage"), coverage }, { QStringLiteral("rows"), rows },
                       { QStringLiteral("scannedTo"), scanned }, { QStringLiteral("lastBlock"), last } });
    if (coverage == QStringLiteral("scanning") && scanned > 0 && last - scanned <= FEW_BLOCKS
        && !m_lookTimer.isActive())
        m_lookTimer.start(0);
}

void StablecoinUiBackend::lookForLiquidations(bool on)
{
    showLiquidations({ { QStringLiteral("looking"), on }, { QStringLiteral("error"), QString() } });
    if (on)
        m_lookTimer.start(0);
    else
        m_lookTimer.stop();
}

// One stretch of blocks. The module remembers how far it got, also after the app is closed.
void StablecoinUiBackend::lookOn()
{
    if (m_lookBusy || text(liquidations(), "state").isEmpty())
        return;
    const quint64 session = m_shownSession;
    m_lookBusy = true;
    logos::CallError error;
    const QVariantMap read = answered(m_logos->liquidation_module.sync(
        { { QStringLiteral("seconds"), LOOK_SECONDS } }, &error, Timeout(SUBMIT_TIMEOUT_MILLISECONDS)));
    m_lookBusy = false;
    if (session != m_shownSession)
        return;
    const bool fine = error.ok() && text(read, "status") == QStringLiteral("ok") && text(read, "scanError").isEmpty();
    const bool done = fine && read.value(QStringLiteral("upToDate")).toBool()
        && read.value(QStringLiteral("unchecked")).toInt() == 0;
    const bool looking = liquidations().value(QStringLiteral("looking")).toBool();
    if (fine)
        showLiquidations({ { QStringLiteral("scannedTo"), read.value(QStringLiteral("scannedTo")) },
                           { QStringLiteral("lastBlock"), read.value(QStringLiteral("lastBlock")) } });
    if (looking && fine && !done) {
        m_lookTimer.start(50);
        return;
    }
    if (looking)
        showLiquidations({ { QStringLiteral("looking"), false },
                           { QStringLiteral("error"), fine ? QString() : QStringLiteral("look_stopped") } });
    if (done)
        readLiquidations();
}

// Whether the position's own account pays and takes the collateral, as for everything about a
// position opened from private accounts. Read from the chain when the app's notes don't say so:
// only such an account has one for the collateral.
QString StablecoinUiBackend::paysForItself(const QString& ownerId, bool& itself)
{
    const QVariantMap known = publicUse({ { QStringLiteral("operation"), CLAIM }, { QStringLiteral("ownerId"), ownerId } });
    const QString use = text(known, "use");
    if (text(known, "status") != QStringLiteral("ok") || use == QStringLiteral("unknown"))
        return text(known, text(known, "status") == QStringLiteral("ok") ? "reason" : "error");
    itself = use == QStringLiteral("private");
    const QVariantMap read = answered(m_logos->stablecoin_module.accountFunds(
        { { QStringLiteral("accountIds"), QVariantList { ownerId } } }));
    const QVariantMap row = read.value(QStringLiteral("accounts")).toList().value(0).toMap();
    if (text(read, "status") != QStringLiteral("ok") || text(row, "accountId") != ownerId)
        return QStringLiteral("account_read_failed");
    const bool takes = !row.value(QStringLiteral("collateral")).isNull();
    if (itself && !takes)
        return QStringLiteral("no_collateral_account");
    itself = takes && use != QStringLiteral("fine");
    return {};
}

// The claim of an account that can't pay for it: what it gets first, and what both take.
QVariantMap StablecoinUiBackend::fundedClaim(const QVariantMap& asked, QString collateral)
{
    const QString owner = text(asked, "ownerId");
    // The trial stopped at the fee. Then it is what the auction has left.
    for (const QVariant& entry : liquidations().value(QStringLiteral("rows")).toList())
        if (const QVariantMap row = entry.toMap(); collateral.isEmpty() && text(row, "positionId") == owner
            && text(row, "auctionId") == text(asked, "auctionId") && text(row, "status") == QStringLiteral("claimable"))
            collateral = text(row, "collateralLeft");
    if (!isPositive(collateral))
        return errorResult(QStringLiteral("account_read_failed"));
    QVariantMap request { { QStringLiteral("operation"), CLAIM }, { QStringLiteral("ownerId"), owner } };
    const QVariantMap plan = answered(m_logos->stablecoin_module.previewPrivate(
        withSettings(request), nullptr, Timeout(PRIVATE_TIMEOUT_MILLISECONDS)));
    if (text(plan, "status") != QStringLiteral("ok")) {
        QVariantMap failure = errorResult(text(plan, "error"));
        failure[QStringLiteral("reason")] = failure[QStringLiteral("shortBy")] = text(plan, "shortBy");
        return failure;
    }
    QVariantMap result = okResult();
    result[QStringLiteral("collateral")] = collateral;
    result[QStringLiteral("toId")] = owner;
    result[QStringLiteral("ownAccount")] = true;
    // The account holds no more than is set aside, so no more can be taken for the claim.
    for (const char* key : { "estimatedFee", "feeEach", "setAside", "leaves" })
        result[QLatin1String(key)] = text(plan, key);
    result[QStringLiteral("most")] = QString::number(text(plan, "most").toULongLong()
                                                     + aQuarterMore(text(plan, "setAside")).toULongLong());
    result[QStringLiteral("transactions")] = QStringLiteral("2");
    QVariantList steps = plan.value(QStringLiteral("steps")).toList();
    steps << QVariantMap { { QStringLiteral("name"), CLAIM }, { QStringLiteral("proof"), false } };
    result[QStringLiteral("steps")] = steps;
    return result;
}

QVariantMap StablecoinUiBackend::previewClaim(QVariantMap request)
{
    if (!m_walletController->state().canSubmit())
        return errorResult(QStringLiteral("wallet_unavailable"));
    if (m_flow->isRunning() || m_flow->isUnknown() || isProving())
        return errorResult(QStringLiteral("operation_running"));
    const QString owner = text(request, "ownerId");
    bool itself = false;
    if (const QString why = paysForItself(owner, itself); !why.isEmpty())
        return errorResult(why);
    if (const QString why = itself ? QString() : submitBlocker(); !why.isEmpty())
        return errorResult(why);
    const QString payer = itself ? owner : feePayer();
    const QString to = itself ? owner : text(collateralHoldings().value(0).toMap(), "id");
    if (to.isEmpty())
        return errorResult(holdingsError().isEmpty() ? QStringLiteral("no_collateral_account") : QStringLiteral("holdings_unread"));
    logos::CallError error;
    QVariantMap found = answered(m_logos->liquidation_module.previewClaim(
        { { QStringLiteral("auctionId"), text(request, "auctionId") }, { QStringLiteral("toId"), to },
          { QStringLiteral("feePayerId"), payer } }, &error, Timeout(SUBMIT_TIMEOUT_MILLISECONDS)));
    if (!error.ok())
        return errorResult(error.code == "object_unavailable" ? QStringLiteral("liquidations_missing")
                                                              : QStringLiteral("account_read_failed"));
    if (text(found, "status") == QStringLiteral("ok") && !found.value(QStringLiteral("accepted")).toBool())
        found[QStringLiteral("status")] = found[QStringLiteral("error")] = QStringLiteral("refused");
    if (text(found, "status") != QStringLiteral("ok")) {
        const QString collateral = text(found, "collateral");
        found = claimResult(found);
        // Closed, or emptied before its auction ended. A private account pays, and not in public:
        // it gives the account the fee first.
        if (itself && text(found, "error") == QStringLiteral("fee_payer_short"))
            return fundedClaim(request, collateral);
        QVariantMap failure = errorResult(text(found, "error") == QStringLiteral("submission_unknown")
                                              ? QStringLiteral("account_read_failed") : text(found, "error"));
        failure[QStringLiteral("reason")] = text(found, "reason");
        return failure;
    }
    // It signs for this position and no other, and says what it costs.
    const QVariantMap fee = found.value(QStringLiteral("fee")).toMap();
    if (text(found, "ownerId") != owner)
        return errorResult(QStringLiteral("claim_changed"));
    if (!isPositive(text(found, "collateral")))
        return errorResult(QStringLiteral("nothing_to_claim"));
    if (!isPositive(text(fee, "expected")) || !isPositive(text(fee, "maximum")))
        return errorResult(QStringLiteral("estimate_unavailable"));
    QVariantMap result = okResult();
    result[QStringLiteral("collateral")] = text(found, "collateral");
    result[QStringLiteral("toId")] = to;
    result[QStringLiteral("estimatedFee")] = text(fee, "expected");
    result[QStringLiteral("setAside")] = text(fee, "maximum");
    result[QStringLiteral("ownAccount")] = itself;
    result[QStringLiteral("payerId")] = payer;
    result[QStringLiteral("most")] = aQuarterMore(text(fee, "maximum"));
    return result;
}
