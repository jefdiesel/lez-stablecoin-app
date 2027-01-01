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
constexpr int SYNC_TIMEOUT_MILLISECONDS = 1260000;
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

// Held while the settings about private accounts change. On a new computer there is no folder yet.
std::unique_ptr<QLockFile> privateLock()
{
    const QDir folder = QFileInfo(settings().fileName()).absoluteDir();
    folder.mkpath(QStringLiteral("."));
    return std::make_unique<QLockFile>(folder.filePath(QStringLiteral("StablecoinUI.private-lock")));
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

// What private accounts give the position's own account for fees.
QString setAside(const PrivatePath::Plan& plan)
{
    QString much = QStringLiteral("0");
    for (const PrivatePath::Step& step : plan.steps)
        if (step.name == QStringLiteral("fund"))
            much = PrivatePath::sum(much, text(step.request, "amount"));
    return much;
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
            : number == QStringLiteral("26") ? QStringLiteral("would_revert")
            : number == QStringLiteral("12") || number == QStringLiteral("21")
            ? QStringLiteral("fee_payer_short") : QStringLiteral("wallet_submission_failed");
        if (number == QStringLiteral("26"))
            result.remove(QStringLiteral("reason"));
    }
    return result;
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

// Leaves the app usable meanwhile.
void pause(int milliseconds)
{
    QEventLoop loop;
    QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
    loop.exec();
}

const QString PRIVATE = QStringLiteral("fromPrivate");
const QString GOAL = QStringLiteral("goal");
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
// Of an ordinary public account that something was moved from: nothing keeps it apart.
const QString PLAIN = QStringLiteral("plain");
const char* const FORMER = "former";
const char* const OPEN_ONES = "public";
const char* const RESTORED = "restored";
// Set from the start of a restore until the wallet it made is open.
const QString RESTORING = QStringLiteral("restoring");

// A quarter more than was shown is the same price; beyond that the user hasn't seen it.
bool rose(const QString& now, const QString& before)
{
    return !PrivatePath::isZero(PrivatePath::difference(PrivatePath::times(now, 4), PrivatePath::times(before, 5)));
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
        setFlow(flow);
        if (text(flow, "state") == QStringLiteral("done")) {
            const QString owner = text(flow, "ownerId");
            const QString kind = text(flow, "kind");
            QVariantMap note = positionNotes().value(owner).toMap();
            const QVariantList listed = positions();
            const bool stands = std::any_of(listed.cbegin(), listed.cend(), [&](const QVariant& position) {
                return text(position.toMap(), "ownerId") == owner;
            });
            if (kind == QStringLiteral("close") || (kind == QStringLiteral("hide") && !stands))
                forgetNote(owner);
            else if (kind != CLAIM && note.remove(GOAL) > 0)
                saveNote(owner, note);
        }
        // An account whose opening was refused can still take the next one.
        static const QStringList maybeUsed { QStringLiteral("outcome_unreadable"), QStringLiteral("transaction_replaced") };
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
    const QString made = m_walletController->createAccount(true);
    if (!made.isEmpty())
        remember(OPEN_ONES, { m_logos->lez_core.account_id_to_base58(made) });
    return made;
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
    if (!mnemonic.isEmpty())
        settings().remove(RESTORING);
    syncWalletState();
    return mnemonic;
}

bool StablecoinUiBackend::restoreWallet(QString password, QString mnemonic)
{
    const bool started = m_walletController->restoreWallet(password, mnemonic);
    wipe(mnemonic);
    if (started)
        settings().setValue(RESTORING, true);
    return started;
}

QString StablecoinUiBackend::createNew(QString configPath, QString storagePath, QString password)
{
    const QPointer<StablecoinUiBackend> guard(this);
    const QString mnemonic = m_walletController->createWallet(
        configPath, storagePath, password);
    if (!guard)
        return {};
    if (!mnemonic.isEmpty())
        settings().remove(RESTORING);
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
    // A wallet from its phrase brings accounts of which no note here says what they were.
    if (settings().value(RESTORING).toBool() && remember(RESTORED, { QStringLiteral("yes") }))
        settings().remove(RESTORING);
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
    if (!protocolError().isEmpty())
        setHoldingsError(protocolError());
    else
        readHoldings();
    readPrivateFunds();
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
    QStringList apart = privateSide() + m_unknownOwners;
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
    // The wallet names a new account in hex. Positions are listed in base58, and the view
    // matches the two.
    for (const QVariant& position : positions())
        if (text(position.toMap(), "ownerId") == m_unusedOwner)
            m_unusedOwner.clear();
    if (m_unusedOwner.isEmpty())
        m_unusedOwner = savedOwner();
    if (m_unusedOwner.isEmpty()) {
        const QString created = m_walletController->createAccount(true);
        if (!created.isEmpty())
            saveOwner(m_unusedOwner = m_logos->lez_core.account_id_to_base58(created));
    }
    return m_unusedOwner;
}

// An account an earlier run of the app made and never used.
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
    if (owner.isEmpty() || positionNotes().contains(owner) || privateSide().contains(owner))
        return {};
    // Anything it signed is in public, also when nothing is left of it.
    const QVariantMap nonces = answered(m_logos->stablecoin_module.accountNonces(
        { { QStringLiteral("accountIds"), QVariantList { owner } } }));
    if (text(nonces, "status") != QStringLiteral("ok")
        || isPositive(text(nonces.value(QStringLiteral("nonces")).toMap(), owner.toLatin1().constData())))
        return {};
    for (const QVariant& position : positions())
        if (text(position.toMap(), "ownerId") == owner)
            return {};
    // Still in this wallet, and nothing was ever done with it, whoever did it.
    const QVariantMap read = answered(m_logos->stablecoin_module.accountFunds(
        { { QStringLiteral("accountIds"), QVariantList { owner } } }));
    const QVariantMap row = read.value(QStringLiteral("accounts")).toList().value(0).toMap();
    const QString id = m_logos->lez_core.account_id_from_base58(owner);
    const WalletAccountModel* accounts = accountModel();
    bool held = false;
    for (int at = 0; at < accounts->rowCount(); ++at) {
        const QString named = accounts->data(accounts->index(at), WalletAccountModel::AddressRole).toString();
        held = held || named == owner || named.compare(id, Qt::CaseInsensitive) == 0;
    }
    const bool untouched = text(read, "status") == QStringLiteral("ok")
        && read.value(QStringLiteral("unreadAccounts")).toList().isEmpty()
        && text(row, "accountId") == owner && !isPositive(text(row, "native"))
        && row.value(QStringLiteral("canHold")).toBool();
    return held && untouched ? owner : QString();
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
    if (step == QStringLiteral("fund"))
        return submitPrivately(step, request);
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
    // token_module has no dry run, so the holding's own fee can't be estimated.
    if (steps.first() == QStringLiteral("holding"))
        return errorResult(walletCannotSign(text(request, "ownerId")) ? QStringLiteral("wallet_cannot_sign")
                                                                      : QStringLiteral("estimate_unavailable"));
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
        QStringList unsure;
        if (const QString why = tiedToPrivate(request, payer, agreedAccounts, unsure); !why.isEmpty()) {
            // The page shows it as what it is from here on.
            refreshProtocol();
            QVariantMap result = errorResult(why);
            result[QStringLiteral("accounts")] = unsure;
            return result;
        }
    }
    const int waiting = int(known.size());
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
        PrivatePath::Chain chain;
        request[QStringLiteral("accounts")] = accountsOf(owner);
        QString problem = readChain(request, chain);
        if (problem.isEmpty())
            problem = prepareAccounts(request, chain);
        // The accounts made just now have to be read as well.
        if (problem.isEmpty())
            problem = readChain(request, chain);
        if (problem.isEmpty()) {
            const QVariantMap made = request.value(QStringLiteral("accounts")).toMap();
            for (const QString& which : PrivatePath::accountsFor(request, chain))
                if (!made.contains(which))
                    problem = QStringLiteral("position_changed");
        }
        if (problem.isEmpty())
            problem = feeForEach(chain, request);
        if (!problem.isEmpty())
            return errorResult(problem);
        // Somebody can send the owner a little collateral while the closing runs. That isn't worth
        // stopping for, or a proof.
        request[QStringLiteral("looseCollateral")] = !PrivatePath::isZero(text(chain.funds.value(owner), "collateral"));
        const PrivatePath::Plan plan = PrivatePath::plan(request, request.value(QStringLiteral("accounts")).toMap(), chain);
        if (!plan.error.isEmpty()) {
            QVariantMap result = errorResult(plan.error);
            result[QStringLiteral("shortBy")] = plan.shortBy;
            return result;
        }
        // Without a price on the page nobody has agreed to one.
        if (!plan.steps.isEmpty()
            && (rose(text(request, "estimatedFee"), text(agreedFee, "estimatedFee"))
                || rose(setAside(plan), text(agreedFee, "setAside"))
                || plan.steps.size() > text(agreedFee, "transactions").toInt())) {
            QVariantMap result = errorResult(QStringLiteral("fee_rose"));
            if (!besides)
                result[QStringLiteral("preview")] = preview;
            return result;
        }
        // Every step is compared with it again.
        request[QStringLiteral("agreedFeeEach")] = text(agreedFee, "estimatedFee");
        steps = plan.names();
        if (steps.isEmpty() && besides) {
            // Nothing is left there.
            forgetNote(owner);
            refreshProtocol();
            return okResult();
        }
    } else {
        steps = stepsFor(request);
        if (claims && request.contains(QStringLiteral("feeEach")))
            steps.prepend(QStringLiteral("fund"));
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
    if (hidden) {
        const bool plain = positionNotes().value(owner).toMap().contains(PLAIN);
        QVariantMap note = request.value(QStringLiteral("accounts")).toMap();
        if (plain && besides)
            note[PLAIN] = true;
        for (const char* key : { "collateralAmount", "stablecoinAmount" })
            note[QLatin1String(key)] = text(request, key);
        note[GOAL] = text(request, "operation");
        // Without it the accounts made for this couldn't be told from others later.
        if (!saveNote(owner, note))
            return errorResult(QStringLiteral("records_busy"));
        // For good: closing forgets the note, and the accounts stay in public for everybody to see.
        QStringList own { owner };
        if (const QString till = text(note, "till"); !till.isEmpty())
            own << till;
        if (!note.contains(PLAIN) && !remember(FORMER, own, {}))
            return errorResult(QStringLiteral("records_busy"));
    } else if (text(request, "operation") == QStringLiteral("open")) {
        // Left from trying the private way with the same account first.
        forgetNote(owner);
        remember(FORMER, {}, { owner });
    }
    if (!itself) {
        QStringList used { owner, m_logos->lez_core.account_id_to_base58(payer) };
        for (const char* key : { "userCollateralHoldingId", "userStablecoinHoldingId" })
            if (const QString id = text(request, key); !id.isEmpty())
                used << id;
        remember(OPEN_ONES, used);
    }
    m_flow->start(text(request, "operation"), owner, steps, request);
    return okResult();
}

void StablecoinUiBackend::dismissFlow()
{
    m_flow->clear();
}

QVariantMap StablecoinUiBackend::positionNotes() const
{
    if (m_recordKey.isEmpty())
        return {};
    const QByteArray saved = settings().value(QStringLiteral("private/") + m_recordKey).toByteArray();
    return QJsonDocument::fromJson(saved).object().toVariantMap();
}

bool StablecoinUiBackend::saveNote(const QString& ownerId, const QVariantMap& note)
{
    if (m_recordKey.isEmpty())
        return false;
    // Another copy of the app writes its own notes into the same entry.
    const auto lock = privateLock();
    if (!lock->tryLock(LOCK_MILLISECONDS))
        return false;
    QVariantMap notes = positionNotes();
    if (note.isEmpty())
        notes.remove(ownerId);
    else
        notes[ownerId] = note;
    QSettings saved = settings();
    saved.setValue(QStringLiteral("private/") + m_recordKey,
                   QJsonDocument(QJsonObject::fromVariantMap(notes)).toJson(QJsonDocument::Compact));
    saved.sync();
    lock->unlock();
    keepApart();
    return saved.status() == QSettings::NoError;
}

QStringList StablecoinUiBackend::remembered(const char* kind) const
{
    return m_recordKey.isEmpty() ? QStringList()
        : settings().value(QLatin1String(kind) + QLatin1Char('/') + m_recordKey).toStringList();
}

bool StablecoinUiBackend::remember(const char* kind, const QStringList& add, const QStringList& drop)
{
    if (m_recordKey.isEmpty())
        return false;
    const auto lock = privateLock();
    if (!lock->tryLock(LOCK_MILLISECONDS))
        return false;
    const QStringList before = remembered(kind);
    QStringList now = before;
    for (const QString& id : drop)
        now.removeAll(id);
    for (const QString& id : add)
        if (!now.contains(id))
            now << id;
    if (now == before)
        return true;
    QSettings saved = settings();
    saved.setValue(QLatin1String(kind) + QLatin1Char('/') + m_recordKey, now);
    saved.sync();
    lock->unlock();
    keepApart();
    return saved.status() == QSettings::NoError;
}

// The public accounts of positions opened from private ones: their own, and those their
// repayments go through. Also of those that are closed: everybody can still read who they were.
QStringList StablecoinUiBackend::privateSide() const
{
    QStringList found = remembered(FORMER);
    const QVariantMap notes = positionNotes();
    for (auto note = notes.cbegin(); note != notes.cend(); ++note) {
        if (note.value().toMap().contains(PLAIN))
            continue;
        found << note.key();
        if (const QString till = text(note.value().toMap(), "till"); !till.isEmpty())
            found << till;
    }
    return found;
}

// They never pay for, or take part in, what the user does in public. One that only may be such an
// account can still be chosen to pay: the person is asked about it first.
void StablecoinUiBackend::keepApart()
{
    QStringList ids;
    for (const QString& id : privateSide()) {
        if (!m_walletIds.contains(id))
            m_walletIds[id] = m_logos->lez_core.account_id_from_base58(id);
        ids << id << m_walletIds.value(id);
    }
    m_walletController->setReserved(ids);
}

QString StablecoinUiBackend::tiedToPrivate(const QVariantMap& request, const QString& feePayer,
                                           const QStringList& agreed, QStringList& unsure)
{
    const QString payer = m_logos->lez_core.account_id_to_base58(feePayer);
    QList<std::pair<QString, QString>> parts { { payer, QStringLiteral("fee_payer_private") } };
    for (const char* key : { "userCollateralHoldingId", "userStablecoinHoldingId" })
        if (const QString id = text(request, key); !id.isEmpty())
            parts << std::pair(id, QStringLiteral("holding_is_private"));
    if (text(request, "operation") != QStringLiteral("open"))
        parts << std::pair(text(request, "ownerId"), QStringLiteral("position_is_private"));
    const QStringList apart = privateSide();
    for (const auto& [id, why] : std::as_const(parts))
        if (apart.contains(id))
            return why;
    // An opening that has had something from private accounts isn't finished from public ones.
    const QString owner = text(request, "ownerId");
    if (text(request, "operation") == QStringLiteral("open") && apart.contains(owner)) {
        const QVariantMap read = answered(m_logos->stablecoin_module.accountFunds(
            { { QStringLiteral("accountIds"), QVariantList { owner } } }));
        const QVariantMap row = read.value(QStringLiteral("accounts")).toList().value(0).toMap();
        if (text(read, "status") != QStringLiteral("ok") || text(row, "accountId") != owner)
            return QStringLiteral("account_read_failed");
        if (isPositive(text(row, "native")) || !row.value(QStringLiteral("canHold")).toBool())
            return QStringLiteral("opening_is_private");
    }
    // That is all that is proven. Without notes, as after a restore, there are only signs: the
    // private way always gives the owner an account for collateral, and after a closing that one and
    // the till are empty. Other apps can have made the same. So the person is told and decides, once
    // for each account. Read now, and not taken from what the page knew.
    QVariantList owners;
    for (const QVariant& position : positions())
        owners << text(position.toMap(), "ownerId");
    if (text(request, "operation") != QStringLiteral("open"))
        owners << owner;
    const QStringList known = remembered(OPEN_ONES) + agreed;
    QVariantList asked;
    for (const auto& part : std::as_const(parts))
        if (!known.contains(part.first) && !asked.contains(part.first))
            asked << part.first;
    if (asked.isEmpty())
        return {};
    const QVariantMap read = answered(m_logos->stablecoin_module.accountFunds({ { QStringLiteral("accountIds"), asked } }));
    if (text(read, "status") != QStringLiteral("ok") || !read.value(QStringLiteral("unreadAccounts")).toList().isEmpty())
        return QStringLiteral("account_read_failed");
    const bool restored = !remembered(RESTORED).isEmpty();
    for (const QVariant& entry : read.value(QStringLiteral("accounts")).toList()) {
        const QVariantMap row = entry.toMap();
        const auto emptied = [&](const char* asset) {
            const QVariant held = row.value(QLatin1String(asset));
            return !held.isNull() && PrivatePath::isZero(held.toString());
        };
        if (restored || emptied("collateral") || emptied("stablecoin")
            || (owners.contains(text(row, "accountId")) && !row.value(QStringLiteral("collateral")).isNull()))
            unsure << text(row, "accountId");
    }
    return unsure.isEmpty() ? QString() : QStringLiteral("may_be_private");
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

void StablecoinUiBackend::forgetNote(const QString& ownerId) { saveNote(ownerId, {}); }

// Of a position that is open, but without the stablecoins that were asked for with it.
bool StablecoinUiBackend::dismissUnfinished(QString ownerId)
{
    QVariantMap note = positionNotes().value(ownerId).toMap();
    if (m_flow->isRunning() || m_flow->isUnknown() || note.remove(GOAL) == 0 || !saveNote(ownerId, note))
        return false;
    refreshProtocol();
    return true;
}

// The accounts the app made for a position.
QVariantMap StablecoinUiBackend::accountsOf(const QString& ownerId) const
{
    const QVariantMap note = positionNotes().value(ownerId).toMap();
    QVariantMap accounts;
    for (const QString& which : { PrivatePath::TILL, PrivatePath::COINS, PrivatePath::BACK, PrivatePath::CHANGE })
        if (!text(note, which.toLatin1().constData()).isEmpty())
            accounts[which] = note.value(which);
    return accounts;
}

QString StablecoinUiBackend::readChain(const QVariantMap& request, PrivatePath::Chain& chain)
{
    auto& module = m_logos->stablecoin_module;
    chain = {};
    // The wallet knows its private accounts only as far as it has read the chain.
    const QVariantMap synced = answered(module.syncPrivateAccounts(nullptr, Timeout(SYNC_TIMEOUT_MILLISECONDS)));
    if (text(synced, "status") != QStringLiteral("ok"))
        return QStringLiteral("check_unanswered");
    const QString owner = text(request, "ownerId");
    // The owner signs every step. A node that doesn't know of the last one yet would have it done again.
    if (const QVariantMap passed = request.value(OperationFlow::PASSED).toMap(); passed.contains(owner)) {
        const QVariantMap nonces = answered(module.accountNonces({ { QStringLiteral("accountIds"), QVariantList { owner } } }));
        if (text(nonces, "status") != QStringLiteral("ok")
            || PrivatePath::isZero(PrivatePath::difference(text(nonces.value(QStringLiteral("nonces")).toMap(), owner.toLatin1().constData()),
                                                           text(passed, owner.toLatin1().constData()))))
            return QStringLiteral("check_unanswered");
    }
    const QVariantMap read = answered(module.positionAccount({ { QStringLiteral("ownerId"), owner } }));
    chain.hasPosition = text(read, "status") == QStringLiteral("ok");
    if (!chain.hasPosition && text(read, "error") != QStringLiteral("not_found"))
        return QStringLiteral("check_unanswered");
    const QVariantMap position = read.value(QStringLiteral("position")).toMap();
    chain.collateral = text(position, "collateralAmount");
    chain.debt = text(position, "normalizedDebtAmount");

    QVariantList ids { owner };
    const QVariantMap accounts = request.value(QStringLiteral("accounts")).toMap();
    for (const QVariant& id : accounts)
        ids << id;
    const QVariantMap own = answered(module.accountFunds({ { QStringLiteral("accountIds"), ids } }));
    const QVariantMap saved = answered(module.accountFunds({}));
    if (text(own, "status") != QStringLiteral("ok") || text(saved, "status") != QStringLiteral("ok")
        || !own.value(QStringLiteral("unreadAccounts")).toList().isEmpty())
        return QStringLiteral("check_unanswered");
    for (const QVariant& row : own.value(QStringLiteral("accounts")).toList())
        chain.funds[text(row.toMap(), "accountId")] = row.toMap();
    for (const QVariant& row : saved.value(QStringLiteral("accounts")).toList())
        chain.savings << row.toMap();
    return {};
}

QString StablecoinUiBackend::prepareAccounts(QVariantMap& request, const PrivatePath::Chain& chain)
{
    const QString owner = text(request, "ownerId");
    QVariantMap note = positionNotes().value(owner).toMap();
    QVariantMap accounts = accountsOf(owner);
    // An ordinary public account that something is moved from stays one.
    if (text(request, "operation") != QStringLiteral("hide"))
        note.remove(PLAIN);
    else if (note.isEmpty() && !chain.hasPosition && !privateSide().contains(owner))
        note[PLAIN] = true;
    for (const QString& which : PrivatePath::accountsFor(request, chain)) {
        if (accounts.contains(which))
            continue;
        const QString made = m_walletController->createAccount(which == PrivatePath::TILL);
        if (made.isEmpty())
            return QStringLiteral("account_not_made");
        accounts[which] = note[which] = m_logos->lez_core.account_id_to_base58(made);
        // At once: an account that is forgotten costs a proof to replace.
        if (!saveNote(owner, note))
            return QStringLiteral("records_busy");
    }
    request[QStringLiteral("accounts")] = accounts;
    return {};
}

QString StablecoinUiBackend::feeForEach(const PrivatePath::Chain& chain, QVariantMap& request)
{
    const QString owner = text(request, "ownerId");
    QString saver, most = QStringLiteral("0");
    for (const QVariantMap& saved : chain.savings)
        if (!PrivatePath::isZero(PrivatePath::difference(text(saved, "native"), most))) {
            saver = text(saved, "accountId");
            most = text(saved, "native");
        }
    const bool hides = text(request, "operation") == QStringLiteral("hide");
    const QString own = text(chain.funds.value(owner), "native");
    // One unit from whoever can pay to an account that needn't be ready for it. Never from
    // another public account: that would show whose the first one is.
    QList<std::pair<QString, QString>> ways;
    if (!saver.isEmpty())
        ways << std::pair(saver, owner);
    const QString change = text(request.value(QStringLiteral("accounts")).toMap(), "change");
    const QString to = !change.isEmpty() ? change : text(chain.savings.value(0), "accountId");
    // Also when a private account has a little: the owner was given money for just this.
    // For everything but moving it goes first, so an action is measured the same way from its
    // second step to the last, also when the private account has run low in between.
    if (!to.isEmpty() && !PrivatePath::isZero(own))
        ways.insert(hides ? ways.size() : 0, std::pair(owner, to));
    request.remove(QStringLiteral("payer"));
    QString problem = QStringLiteral("private_native_none");
    for (const auto& [from, target] : std::as_const(ways)) {
        const QVariantMap tried = m_logos->stablecoin_module.transferFunds(
            { { QStringLiteral("asset"), QStringLiteral("native") }, { QStringLiteral("fromId"), from },
              { QStringLiteral("toId"), target }, { QStringLiteral("amount"), QStringLiteral("1") },
              { QStringLiteral("signerId"), owner }, { QStringLiteral("feePayerId"), from },
              { QStringLiteral("dryRun"), true } },
            nullptr, Timeout(SUBMIT_TIMEOUT_MILLISECONDS));
        if (cannotSign(tried))
            return QStringLiteral("wallet_cannot_sign");
        if (text(tried, "status") != QStringLiteral("ok")) {
            if (text(tried, "error") != QStringLiteral("fee_payer_short"))
                problem = QStringLiteral("private_estimate_failed");
            continue;
        }
        request[QStringLiteral("feeEach")] = text(tried, "setAside");
        request[QStringLiteral("estimatedFee")] = text(tried, "estimatedFee");
        // An account that can't pay for itself has it paid by a private one.
        if (hides && from == saver && !PrivatePath::isZero(PrivatePath::difference(text(tried, "setAside"), own)))
            request[QStringLiteral("payer")] = saver;
        return {};
    }
    return problem;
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
    // Accounts that don't exist yet count as empty.
    request[QStringLiteral("accounts")] = accountsOf(text(request, "ownerId"));
    PrivatePath::Chain chain;
    QString problem = readChain(request, chain);
    // Trying this out takes a private account to move it to. Any will do, and nothing is noted.
    if (problem.isEmpty() && text(request, "operation") == QStringLiteral("hide") && chain.savings.isEmpty()) {
        if (m_walletController->createAccount(false).isEmpty())
            return errorResult(QStringLiteral("account_not_made"));
        problem = readChain(request, chain);
    }
    if (problem.isEmpty())
        problem = feeForEach(chain, request);
    if (!problem.isEmpty())
        return errorResult(problem == QStringLiteral("check_unanswered") ? QStringLiteral("account_read_failed") : problem);
    const PrivatePath::Plan plan = PrivatePath::plan(request, request.value(QStringLiteral("accounts")).toMap(), chain);
    QVariantMap result = plan.error.isEmpty() ? okResult() : errorResult(plan.error);
    result[QStringLiteral("shortBy")] = plan.shortBy;
    result[QStringLiteral("estimatedFee")] = text(request, "estimatedFee");
    result[QStringLiteral("transactions")] = QString::number(plan.steps.size());
    result[QStringLiteral("proofs")] = QString::number(plan.proofs());
    QVariantList steps;
    for (const PrivatePath::Step& step : plan.steps)
        steps << QVariantMap { { QStringLiteral("name"), step.name }, { QStringLiteral("proof"), step.proof } };
    // What arrives on a private account: an amount can be named, and a fee may have to stay.
    if (text(request, "operation") == QStringLiteral("hide"))
        for (const PrivatePath::Step& step : plan.steps)
            if (step.method == QStringLiteral("transferFunds") && step.name != QStringLiteral("fund"))
                result[QStringLiteral("moves")] = text(step.request, "amount");
    if (const QString much = setAside(plan); !PrivatePath::isZero(much))
        result[QStringLiteral("setAside")] = much;
    result[QStringLiteral("fees")] = plan.fees;
    result[QStringLiteral("leaves")] = plan.leaves;
    result[QStringLiteral("stays")] = plan.stays;
    result[QStringLiteral("steps")] = steps;
    return result;
}

QVariantMap StablecoinUiBackend::checkPrivately(const QString& step, const QVariantMap& request)
{
    const QString wallet = m_flowWallet;
    PrivatePath::Chain chain;
    for (int tries = 0;; ++tries) {
        const QString problem = readChain(request, chain);
        if (wallet != m_flowWallet)
            return errorResult(QStringLiteral("wallet_unavailable"));
        const PrivatePath::Plan plan = problem.isEmpty()
            ? PrivatePath::plan(request, request.value(QStringLiteral("accounts")).toMap(), chain) : PrivatePath::Plan();
        if (problem.isEmpty() && plan.names().value(0) == step)
            break;
        // The repayment took all that was set ready for it, or moving what is left of the fees
        // would cost more than it brings.
        static const QStringList cleaning { QStringLiteral("purse"), QStringLiteral("sweep"), QStringLiteral("refund") };
        if (problem.isEmpty() && plan.error.isEmpty() && cleaning.contains(step) && !plan.names().contains(step)
            && (plan.steps.isEmpty() || cleaning.contains(plan.names().first()))) {
            QVariantMap result = okResult();
            result[QStringLiteral("skip")] = true;
            return result;
        }
        // The receipt is there, and the node that was asked can still be a block behind.
        if (tries == CHAIN_TRIES) {
            QVariantMap result = errorResult(!problem.isEmpty() ? problem
                : !plan.error.isEmpty() ? plan.error
                // More money for the rest: that takes the person's word, at the new numbers.
                : plan.names().value(0) == QStringLiteral("fund") ? QStringLiteral("fees_went_up") : QStringLiteral("position_changed"));
            result[QStringLiteral("shortBy")] = plan.shortBy;
            return result;
        }
        pause(CATCH_UP_MILLISECONDS);
        if (wallet != m_flowWallet)
            return errorResult(QStringLiteral("wallet_unavailable"));
    }
    // The price may have risen while the steps before ran, and was agreed to as it was. What can't
    // be measured now is still held to `most` when it is tried out.
    QVariantMap now = request;
    const QString unmeasured = feeForEach(chain, now);
    if (wallet != m_flowWallet)
        return errorResult(QStringLiteral("wallet_unavailable"));
    if (unmeasured.isEmpty() && !text(request, "agreedFeeEach").isEmpty()
        && rose(text(now, "estimatedFee"), text(request, "agreedFeeEach")))
        return errorResult(QStringLiteral("fees_went_up"));
    const QString operation = text(request, "operation");
    const bool mints = (operation == QStringLiteral("open") || operation == QStringLiteral("mint"))
        && (step == QStringLiteral("mint") || step == QStringLiteral("purse"));
    const bool withdraws = operation == QStringLiteral("withdraw");
    if (!mints && !withdraws)
        return okResult();
    // The limits can have moved while this device was proving, and a refused step costs a fee.
    const QString amount = withdraws ? QStringLiteral("collateralAmount") : QStringLiteral("stablecoinAmount");
    const QVariantMap answer = afterOpening(request, unsent(previewOperation({
        { QStringLiteral("operation"), withdraws ? operation : QStringLiteral("mint") },
        { QStringLiteral("ownerId"), text(request, "ownerId") }, { amount, request.value(amount) } })));
    if (text(answer, "status") != QStringLiteral("ok"))
        return answer;
    const QVariantMap preview = answer.value(QStringLiteral("preview")).toMap();
    if (!preview.value(QStringLiteral("allowed")).toBool())
        return errorResult(text(preview, "violation"));
    return text(preview, "violationLater").isEmpty() ? okResult()
        : errorResult(withdraws ? QStringLiteral("withdraw_too_late") : QStringLiteral("mint_too_late"));
}

QVariantMap StablecoinUiBackend::submitPrivately(const QString& step, const QVariantMap& request)
{
    PrivatePath::Chain chain;
    if (const QString problem = readChain(request, chain); !problem.isEmpty())
        return errorResult(problem);
    const PrivatePath::Plan plan = PrivatePath::plan(request, request.value(QStringLiteral("accounts")).toMap(), chain);
    if (!plan.error.isEmpty() || plan.names().value(0) != step)
        return errorResult(plan.error.isEmpty() ? QStringLiteral("position_changed") : plan.error);
    const PrivatePath::Step next = plan.steps.first();
    auto& module = m_logos->stablecoin_module;
    const Timeout timeout(next.proof ? PROOF_TIMEOUT_MILLISECONDS : SUBMIT_TIMEOUT_MILLISECONDS);
    logos::CallError error;
    // One proof at a time, and nobody asks the wallet anything meanwhile.
    const qint64 since = QDateTime::currentMSecsSinceEpoch();
    if (next.proof) {
        m_walletController->setPaused(true);
        setProvingSince(QString::number(since));
    }
    const QPointer<StablecoinUiBackend> guard(this);
    // The module goes on with it if this app is closed, and the record of it has the same name.
    QVariantMap r = next.request;
    r[QStringLiteral("submissionId")] = request.value(QStringLiteral("recordId"));
    if (next.proof)
        r[QStringLiteral("maximumFee")] = next.most;
    const QVariantMap result = next.method == QStringLiteral("transferFunds") ? module.transferFunds(r, &error, timeout)
        : next.method == QStringLiteral("prepareHolding") ? module.prepareHolding(r, &error, timeout)
        : next.method == QStringLiteral("openPosition") ? module.openPosition(r, &error, timeout)
        : next.method == QStringLiteral("depositCollateral") ? module.depositCollateral(r, &error, timeout)
        : next.method == QStringLiteral("generateDebt") ? module.generateDebt(r, &error, timeout)
        : next.method == QStringLiteral("repayDebt") ? module.repayDebt(r, &error, timeout)
        : next.method == QStringLiteral("withdrawCollateral") ? module.withdrawCollateral(r, &error, timeout)
        : module.repayAndCloseStep(r, &error, timeout);
    if (!guard)
        return {};
    if (next.proof) {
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
    auto& module = m_logos->stablecoin_module;
    keepApart();
    QVariantList ids;
    const WalletAccountModel* accounts = accountModel();
    for (int row = 0; row < accounts->rowCount(); ++row) {
        const QModelIndex account = accounts->index(row);
        if (accounts->data(account, WalletAccountModel::IsPublicRole).toBool())
            ids << accounts->data(account, WalletAccountModel::AddressRole);
    }
    const QVariantMap saved = answered(module.accountFunds({}));
    const QVariantMap open = answered(module.accountFunds({ { QStringLiteral("accountIds"), ids } }));
    if (session != m_shownSession)
        return;
    for (const QVariantMap& read : { saved, open })
        if (text(read, "status") != QStringLiteral("ok")) {
            setPrivateError(text(read, "error"));
            return;
        }
    setPrivateError(saved.value(QStringLiteral("unreadAccounts")).toList().isEmpty()
                            && open.value(QStringLiteral("unreadAccounts")).toList().isEmpty()
                        ? QString() : HOLDINGS_INCOMPLETE);
    QVariantMap shown;
    for (const char* asset : { "native", "collateral", "stablecoin" }) {
        QString total = QStringLiteral("0");
        for (const QVariant& row : saved.value(QStringLiteral("accounts")).toList())
            total = PrivatePath::sum(total, text(row.toMap(), asset));
        shown[QLatin1String(asset)] = total;
    }
    const QVariantMap notes = positionNotes();
    const auto isEmpty = [](const QVariantMap& row) {
        return PrivatePath::isZero(text(row, "native")) && PrivatePath::isZero(text(row, "collateral"))
            && PrivatePath::isZero(text(row, "stablecoin"));
    };
    QStringList withPosition;
    const QVariantList listed = positions();
    QStringList indebted;
    for (const QVariant& position : listed) {
        withPosition << text(position.toMap(), "ownerId");
        if (!PrivatePath::isZero(text(position.toMap().value(QStringLiteral("standing")).toMap(), "normalizedDebtAmount")))
            indebted << withPosition.last();
    }
    QMap<QString, QVariantMap> rows;
    for (const QVariant& entry : open.value(QStringLiteral("accounts")).toList())
        rows[text(entry.toMap(), "accountId")] = entry.toMap();
    // What was begun and still has something to it. The accounts of those aren't offered for
    // anything else.
    QStringList taken;
    QVariantList unfinished;
    QVariantMap waitingCoins;
    for (auto note = notes.cbegin(); note != notes.cend(); ++note) {
        const QVariantMap begun = note.value().toMap();
        const QString goal = text(begun, "goal");
        const bool stands = withPosition.contains(note.key());
        if (stands) {
            taken << text(begun, "till");
            // Brought there for a repayment that didn't happen.
            if (const QString coins = text(rows.value(text(begun, "till")), "stablecoin"); !PrivatePath::isZero(coins))
                waitingCoins[note.key()] = coins;
        }
        // Open, and nothing else was asked for or the debt is there.
        if (stands && goal == QStringLiteral("open")
            && (PrivatePath::isZero(text(begun, "stablecoinAmount")) || indebted.contains(note.key())))
            continue;
        if ((goal != QStringLiteral("open") && goal != QStringLiteral("close"))
            || (!stands && isEmpty(rows.value(note.key())) && isEmpty(rows.value(text(begun, "till")))))
            continue;
        taken << note.key() << text(begun, "till");
        unfinished << QVariantMap { { QStringLiteral("ownerId"), note.key() }, { QStringLiteral("operation"), goal },
                                    { QStringLiteral("hasPosition"), stands },
                                    { QStringLiteral("collateralAmount"), text(begun, "collateralAmount") },
                                    { QStringLiteral("stablecoinAmount"), text(begun, "stablecoinAmount") } };
    }
    // Private is what the app knows to be: from its notes, or because it has done it before. An
    // account for collateral on the owner is a sign, and other apps can have made one too.
    const QStringList side = privateSide(), known = remembered(OPEN_ONES);
    QStringList owners, unknown;
    QVariantMap waiting;
    QVariantList loose;
    for (auto entry = rows.cbegin(); entry != rows.cend(); ++entry) {
        const QVariantMap& row = entry.value();
        const bool holds = !row.value(QStringLiteral("collateral")).isNull();
        if (withPosition.contains(entry.key())) {
            if (side.contains(entry.key()))
                owners << entry.key();
            else if (holds && !known.contains(entry.key()))
                unknown << entry.key();
            if (holds && !known.contains(entry.key()) && !PrivatePath::isZero(text(row, "collateral")))
                waiting[entry.key()] = text(row, "collateral");
        } else if (!taken.contains(entry.key()) && !isEmpty(row)) {
            loose << QVariantMap { { QStringLiteral("id"), entry.key() }, { QStringLiteral("native"), text(row, "native") },
                                   { QStringLiteral("collateral"), text(row, "collateral") },
                                   { QStringLiteral("stablecoin"), text(row, "stablecoin") } };
        }
    }
    for (const QString& id : std::as_const(withPosition))
        if (side.contains(id) && !owners.contains(id))
            owners << id;
    QStringList unsure;
    for (const QString& id : std::as_const(withPosition))
        if (!rows.contains(id) && !owners.contains(id))
            unsure << id;
    shown[QStringLiteral("unsure")] = unsure;
    shown[QStringLiteral("waitingCoins")] = waitingCoins;
    shown[QStringLiteral("unknown")] = unknown;
    m_unknownOwners = unknown;
    keepApart();
    shown[QStringLiteral("exposed")] = loose;
    shown[QStringLiteral("owners")] = owners;
    shown[QStringLiteral("waiting")] = waiting;
    shown[QStringLiteral("unfinished")] = unfinished;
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
    itself = privateSide().contains(ownerId);
    const QVariantMap read = answered(m_logos->stablecoin_module.accountFunds(
        { { QStringLiteral("accountIds"), QVariantList { ownerId } } }));
    const QVariantMap row = read.value(QStringLiteral("accounts")).toList().value(0).toMap();
    if (text(read, "status") != QStringLiteral("ok") || text(row, "accountId") != ownerId)
        return QStringLiteral("account_read_failed");
    const bool takes = !row.value(QStringLiteral("collateral")).isNull();
    if (itself && !takes)
        return QStringLiteral("no_collateral_account");
    itself = takes && (itself || !remembered(OPEN_ONES).contains(ownerId));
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
    PrivatePath::Chain chain;
    if (const QString problem = readChain(request, chain); !problem.isEmpty())
        return errorResult(QStringLiteral("account_read_failed"));
    if (const QString problem = feeForEach(chain, request); !problem.isEmpty())
        return errorResult(problem);
    const PrivatePath::Plan plan = PrivatePath::plan(request, {}, chain);
    if (!plan.error.isEmpty()) {
        QVariantMap failure = errorResult(plan.error);
        failure[QStringLiteral("reason")] = failure[QStringLiteral("shortBy")] = plan.shortBy;
        return failure;
    }
    QVariantMap result = okResult();
    result[QStringLiteral("collateral")] = collateral;
    result[QStringLiteral("toId")] = owner;
    result[QStringLiteral("ownAccount")] = true;
    result[QStringLiteral("estimatedFee")] = text(request, "estimatedFee");
    result[QStringLiteral("feeEach")] = text(request, "feeEach");
    // The account holds no more, so no more can be taken for the claim.
    result[QStringLiteral("setAside")] = setAside(plan);
    result[QStringLiteral("leaves")] = plan.leaves;
    result[QStringLiteral("transactions")] = QStringLiteral("2");
    result[QStringLiteral("steps")] = QVariantList {
        QVariantMap { { QStringLiteral("name"), QStringLiteral("fund") }, { QStringLiteral("proof"), true } },
        QVariantMap { { QStringLiteral("name"), CLAIM }, { QStringLiteral("proof"), false } } };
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
    const QString to = itself ? owner : text(collateralHoldings().value(0).toMap(), "id");
    if (to.isEmpty())
        return errorResult(holdingsError().isEmpty() ? QStringLiteral("no_collateral_account") : QStringLiteral("holdings_unread"));
    logos::CallError error;
    QVariantMap found = answered(m_logos->liquidation_module.previewClaim(
        { { QStringLiteral("auctionId"), text(request, "auctionId") }, { QStringLiteral("toId"), to },
          { QStringLiteral("feePayerId"), itself ? owner : feePayer() } }, &error, Timeout(SUBMIT_TIMEOUT_MILLISECONDS)));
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
    return result;
}
