#include "LogosWalletProvider.h"

#include <utility>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLockFile>
#include <QMessageAuthenticationCode>
#include <QObject>
#include <QPointer>
#include <QSaveFile>
#include <QScopeGuard>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QVariantList>
#include <QVariantMap>
#include <QtEndian>

#include "RestoreRelay.h"
#include "logos_sdk.h"

namespace {
constexpr int WALLET_FFI_SUCCESS = 0;
const QString NATIVE_TOKEN_PROGRAM_ID(64, QLatin1Char('0'));
const QString ZERO_BALANCE_HEX(32, QLatin1Char('0'));
// The app uses the sequencer configured in wallet_config.json.
constexpr bool USE_RPC_SEQUENCER = true;
// An encrypted storage opened without its password, or with a wrong one.
constexpr int WALLET_FFI_PASSWORD_REQUIRED = 15;
constexpr int WALLET_FFI_WRONG_PASSWORD = 25;
constexpr int CAPABILITY_WARMUP_RETRY_MS = 50;
constexpr int CAPABILITY_WARMUP_MAX_ATTEMPTS = 100;
// Wallet creation calibrates the configured sequencers before returning. The
// SDK's default remote-call timeout is 20 seconds, which is too short for a
// fresh wallet on a live network.
constexpr int WALLET_CREATE_TIMEOUT_MS = 120000;
constexpr quint64 SNAPSHOT_SYNC_CHUNK_BLOCKS = 512;
// A restore reads the whole chain in one call.
constexpr int WALLET_RESTORE_PROGRESS_MS = 2000;
constexpr int WALLET_RESTORE_TIMEOUT_MS = 6 * 60 * 60 * 1000;
constexpr int WALLET_FFI_INVALID_PHRASE = 17;
// How many layers of the wallet's account tree are searched: 255 accounts of each kind, then
// twice as many for as long as the last layer turns out to be used.
// Every account searched for slows the search down, so the first one is small. Whoever has
// more is searched for again, at once much deeper.
constexpr unsigned RESTORE_DEPTH = 7;
constexpr unsigned RESTORE_SECOND_DEPTH = 9;
constexpr unsigned RESTORE_MAX_DEPTH = 13;
// Only when nobody knows how high the chain was at the start: blocks that come during the search.
constexpr int RESTORE_BLOCKS_BEHIND = 200;
// The wallet asks for 100 blocks at once. The sequencer refuses an answer above 10 MiB, which
// a stretch of private transactions reaches (LEZ#1059), and the wallet then never catches up.
// It can't ask for fewer after a refusal, and one refusal ends a restore. A block is 1 MiB at
// most and travels as base64, so 7 always fit.
constexpr int BLOCKS_PER_REQUEST = 7;
const QString BLOCKS_PER_REQUEST_KEY = QStringLiteral("seq_block_poll_max_amount");

// Lowers the wallet's own setting, or writes the settings it would write itself with that one
// lowered. Anything unexpected in the file is left for the wallet to judge.
// Other apps and the command line wallet use the same file, so this is only for a wallet that
// is being made or restored here; the settings of one that exists are left alone.
void limitBlocksPerRequest(const QString& path)
{
    QJsonObject config {
        { QStringLiteral("sequencer"), QJsonObject { { QStringLiteral("sequencer_addr"),
                                                       QStringLiteral("https://testnet.lez.logos.co/") } } },
        { QStringLiteral("seq_poll_timeout"), QStringLiteral("12s") },
        { QStringLiteral("seq_tx_poll_max_blocks"), 5 },
        { QStringLiteral("seq_poll_max_retries"), 5 },
    };
    QFile file(path);
    if (file.exists()) {
        if (!file.open(QIODevice::ReadOnly))
            return;
        config = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        // Without the setting the wallet takes its own, which is 100.
        if (config.isEmpty() || (config.contains(BLOCKS_PER_REQUEST_KEY)
                && config.value(BLOCKS_PER_REQUEST_KEY).toInt() <= BLOCKS_PER_REQUEST))
            return;
    }
    config[BLOCKS_PER_REQUEST_KEY] = BLOCKS_PER_REQUEST;
    QSaveFile changed(path);
    if (changed.open(QIODevice::WriteOnly)) {
        changed.write(QJsonDocument(config).toJson());
        changed.commit();
    }
}

// The settings for a restore: the user's, but with the relay as the node. They are in a file of
// their own, only until the wallet has read them; the user's file never names a relay.
bool writeRestoreSettings(const QString& path, const QString& config, const QString& address)
{
    QFile own(config);
    if (!own.open(QIODevice::ReadOnly))
        return false;
    QJsonObject settings = QJsonDocument::fromJson(own.readAll()).object();
    QJsonObject sequencer = settings.value(QStringLiteral("sequencer")).toObject();
    sequencer[QStringLiteral("sequencer_addr")] = address;
    settings[QStringLiteral("sequencer")] = sequencer;
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.setPermissions(QFile::ReadOwner | QFile::WriteOwner)
        && file.write(QJsonDocument(settings).toJson()) > 0 && file.commit();
}

QUrl nodeAddress(const QString& config)
{
    QFile file(config);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QUrl url(QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("sequencer")).toObject()
                       .value(QStringLiteral("sequencer_addr")).toString());
    const bool web = url.scheme() == QStringLiteral("http") || url.scheme() == QStringLiteral("https");
    return web && !url.host().isEmpty() && !RestoreRelay::isAddress(url.toString()) ? url : QUrl();
}

QString nullifierPath(const QString& storage)
{
    const QFileInfo info(storage);
    return info.path() + QLatin1Char('/') + info.completeBaseName() + QStringLiteral(".nullifiers");
}

// How many blocks the wallet has read, from the file it adds each block's spent notes to: how
// many, in 4 bytes, and 32 bytes for each. Only to show how far a restore is, in which the
// wallet answers nothing.
quint64 blocksRead(const QString& storage)
{
    QFile file(nullifierPath(storage));
    if (!file.open(QIODevice::ReadOnly))
        return 0;
    quint64 blocks = 0;
    for (;;) {
        const QByteArray count = file.read(4);
        if (count.size() != 4)
            return blocks;
        const qint64 next = file.pos() + qint64(qFromLittleEndian<quint32>(count.constData())) * 32;
        if (next > file.size() || !file.seek(next))
            return blocks;
        ++blocks;
    }
}

// What an unfinished restore left is kept under another name rather than deleted.
bool setAsideUnfinishedRestore(const QString& storage)
{
    const QString ending = QStringLiteral(".unfinished-%1").arg(QDateTime::currentMSecsSinceEpoch());
    for (const QString& path : { storage, nullifierPath(storage) })
        if (QFileInfo::exists(path) && !QFile::rename(path, path + ending))
            return false;
    return true;
}

WalletFailure walletOpenFailure(int result)
{
    if (result == WALLET_FFI_SUCCESS)
        return WalletFailure::None;
    if (result == WALLET_FFI_PASSWORD_REQUIRED || result == WALLET_FFI_WRONG_PASSWORD)
        return WalletFailure::WrongPassword;
    return WalletFailure::OpenFailed;
}

bool isHex(const QString& value, qsizetype size, bool lowercaseOnly = true)
{
    if (value.size() != size)
        return false;

    for (const QChar character : value) {
        const bool digit = character >= QLatin1Char('0')
            && character <= QLatin1Char('9');
        const bool lowercase = character >= QLatin1Char('a')
            && character <= QLatin1Char('f');
        const bool uppercase = character >= QLatin1Char('A')
            && character <= QLatin1Char('F');
        if (!digit && !lowercase && (!uppercase || lowercaseOnly))
            return false;
    }
    return true;
}

QString littleEndianU128ToDecimal(const QString& value)
{
    if (!isHex(value, 32))
        return {};

    QString decimal = QStringLiteral("0");
    for (int byteIndex = 15; byteIndex >= 0; --byteIndex) {
        bool parsed = false;
        int carry = value.mid(byteIndex * 2, 2).toInt(&parsed, 16);
        if (!parsed)
            return {};

        for (qsizetype digit = decimal.size(); digit-- > 0;) {
            const int next = (decimal.at(digit).unicode() - QLatin1Char('0').unicode())
                * 256 + carry;
            decimal[digit] = QLatin1Char(static_cast<char>('0' + next % 10));
            carry = next / 10;
        }
        while (carry > 0) {
            decimal.prepend(QLatin1Char(static_cast<char>('0' + carry % 10)));
            carry /= 10;
        }
    }

    return decimal;
}

WalletSession failedSession(WalletFailure failure)
{
    WalletSession session;
    session.failure = failure;
    session.snapshot.failure = failure;
    return session;
}

WalletCreation failedCreation(WalletFailure failure)
{
    // Keep the provider API synchronous for the existing QtRO contract, but
    // let the SDK perform the long-running calibration asynchronously.
    WalletCreation creation;
    creation.failure = failure;
    creation.snapshot.failure = failure;
    return creation;
}

void reportSyncProgress(const WalletProvider::ProgressCallback& progress,
                        quint64 currentBlock,
                        quint64 targetBlock)
{
    if (!progress)
        return;

    WalletSyncProgress update;
    update.known = targetBlock > 0;
    update.currentBlock = qMin(currentBlock, targetBlock);
    update.targetBlock = targetBlock;
    update.remainingBlocks = targetBlock > update.currentBlock
        ? targetBlock - update.currentBlock : 0;
    progress(update);
}

bool waitForCapability(LogosModules* logos)
{
    for (int attempt = 1; attempt <= CAPABILITY_WARMUP_MAX_ATTEMPTS; ++attempt) {
        if (!logos->lez_core.version().isEmpty())
            return true;
        if (attempt < CAPABILITY_WARMUP_MAX_ATTEMPTS)
            QThread::msleep(CAPABILITY_WARMUP_RETRY_MS);
    }
    return false;
}

WalletAccountRead parsePublicAccount(const QString& accountId,
                                     const QString& payload)
{
    WalletAccountRead read;
    read.accountId = accountId;
    if (!isHex(accountId, 64))
        return read;

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return read;

    const QJsonObject account = document.object();
    const QJsonValue nonceValue = account.value(QStringLiteral("nonce"));
    const QJsonValue actors = account.value(QStringLiteral("actor_states"));
    // The wallet serializes nonces as decimal u128 strings.
    const QString nonce = nonceValue.toString();
    if (!nonceValue.isString() || !actors.isArray() || nonce.isEmpty()
        || balanceLess(QStringLiteral("340282366920938463463374607431768211455"), nonce))
        return read;
    for (const QChar digit : nonce) {
        if (digit < QLatin1Char('0') || digit > QLatin1Char('9'))
            return read;
    }
    // LEZ stores a nonzero native balance as a little-endian u128. An absent or
    // empty native-token state represents zero.
    QString nativeBalanceHex = ZERO_BALANCE_HEX;
    for (const auto& value : actors.toArray()) {
        if (!value.isObject())
            return read;
        const auto actor = value.toObject();
        const QJsonValue programValue = actor.value(QStringLiteral("program"));
        const QJsonValue state = actor.value(QStringLiteral("data"));
        // Missing or non-string fields must not read as empty strings.
        if (!programValue.isString() || !state.isString())
            return read;
        const QString program = programValue.toString();
        const QString data = state.toString();
        if (!isHex(program, 64) || data.size() % 2 != 0 || !isHex(data, data.size()))
            return read;
        if (program == NATIVE_TOKEN_PROGRAM_ID && !data.isEmpty()) {
            if (data.size() != 32 || data == ZERO_BALANCE_HEX)
                return read;
            nativeBalanceHex = data;
        }
    }
    read.balanceHex = nativeBalanceHex;
    read.status = QStringLiteral("ok");
    return read;
}
}

struct LogosWalletProvider::Impl {
    explicit Impl(LogosAPI* api)
        : ownedLogos(std::make_unique<LogosModules>(api)), logos(ownedLogos.get())
    {
    }

    explicit Impl(LogosModules* value)
        : logos(value)
    {
    }

    // SDK replies can outlive this provider. Invalidate their guards before
    // saving or releasing the module caller during teardown.
    std::unique_ptr<QObject> callbackContext = std::make_unique<QObject>();
    std::unique_ptr<LogosModules> ownedLogos;
    LogosModules* logos = nullptr;
    // The password of the wallet an unfinished restore left open.
    QString restorePassword;
    // What a restore found, until this app is gone: how deep it looked, and a mark of its phrase,
    // so that a deeper search can't turn the wallet into another one.
    unsigned foundDepth = 0;
    // How far the wallet reads in one call. It never asks the node for more blocks than that at
    // once, whatever its settings say, so after a refusal a small step gets any wallet through
    // without touching settings that other programs share.
    quint64 blocksAtOnce = SNAPSHOT_SYNC_CHUNK_BLOCKS;
    bool askForLess()
    {
        const bool less = blocksAtOnce > BLOCKS_PER_REQUEST;
        blocksAtOnce = BLOCKS_PER_REQUEST;
        return less;
    }
    QByteArray foundSalt, foundPhrase;
    QByteArray markOf(const QString& phrase) const
    {
        QByteArray text = phrase.toUtf8();
        const QByteArray mark = QMessageAuthenticationCode::hash(text, foundSalt, QCryptographicHash::Sha256);
        text.fill('\0');
        return mark;
    }
    // Held from the start of a restore until it is found, or until this app is gone: a search that
    // failed still has the wallet open.
    std::unique_ptr<QLockFile> restoreLock;
    // Between an open wallet that is being restored and its node. Kept after a search that failed,
    // not listening: the wallet knows no other address.
    std::unique_ptr<RestoreRelay> relay;
    WalletFailure lockRestore(const QString& storage)
    {
        if (restoreLock)
            return WalletFailure::None;
        auto lock = std::make_unique<QLockFile>(restoreLockPath(storage));
        // Only the end of the process that holds it frees it, not its age.
        lock->setStaleLockTime(0);
        if (!lock->tryLock(0))
            return lock->error() == QLockFile::LockFailedError ? WalletFailure::RestoreRunning : WalletFailure::FolderUnwritable;
        restoreLock = std::move(lock);
        return WalletFailure::None;
    }
};

LogosWalletProvider::LogosWalletProvider(LogosAPI* api)
    : m_impl(std::make_unique<Impl>(api))
{
}

LogosWalletProvider::LogosWalletProvider(LogosModules* logos)
    : m_impl(std::make_unique<Impl>(logos))
{
}

LogosWalletProvider::~LogosWalletProvider()
{
    m_impl->callbackContext.reset();
    if (m_connected)
        save();
}

WalletSession LogosWalletProvider::connect(const WalletPaths& paths)
{
    clearSnapshot();
    if (!m_impl->logos)
        return failedSession(WalletFailure::WalletUnavailable);
    if (!waitForCapability(m_impl->logos))
        return failedSession(WalletFailure::CapabilityUnavailable);
    if (QFileInfo::exists(unfinishedRestorePath(paths.storage)))
        return failedSession(WalletFailure::Unfinished);
    if (phraseIsUnconfirmed(paths.storage))
        return failedSession(WalletFailure::PhraseUnconfirmed);

    WalletSession session;
    if (!paths.requirePasswordCheck && paths.password.isEmpty() && sharedWalletIsOpen()) {
        session.adopted = true;
    } else {
        if (!QFileInfo::exists(paths.storage))
            return failedSession(WalletFailure::WalletMissing);
        const auto result = m_impl->logos->lez_core.open(
            paths.config, paths.storage, paths.password, USE_RPC_SEQUENCER);
        const WalletFailure failure = walletOpenFailure(result);
        if (failure != WalletFailure::None)
            return failedSession(failure);
    }

    m_connected = true;
    session.snapshot = snapshot(true);
    session.failure = session.snapshot.failure;
    return session;
}

void LogosWalletProvider::connectAsync(const WalletPaths& paths,
                                       SessionCallback callback,
                                       ProgressCallback progress)
{
    clearSnapshot();
    ++m_generation;
    const quint64 generation = m_generation;
    const auto sharedCallback = std::make_shared<SessionCallback>(std::move(callback));
    if (!m_impl->logos) {
        QTimer::singleShot(0, m_impl->callbackContext.get(), [sharedCallback]() {
            (*sharedCallback)(failedSession(WalletFailure::WalletUnavailable));
        });
        return;
    }

    const auto sharedProgress = std::make_shared<ProgressCallback>(std::move(progress));
    retryCapabilityAsync(paths, 1, generation, sharedCallback, sharedProgress);
}

void LogosWalletProvider::retryCapabilityAsync(
    const WalletPaths& paths,
    int attempt,
    quint64 generation,
    const std::shared_ptr<SessionCallback>& callback,
    const std::shared_ptr<ProgressCallback>& progress)
{
    if (generation != m_generation)
        return;

    const QPointer<QObject> alive(m_impl->callbackContext.get());
    m_impl->logos->lez_core.versionAsync(
        [this, alive, paths, attempt, generation, callback, progress](QString version) {
            if (!alive || generation != m_generation)
                return;
            if (version.isEmpty()) {
                if (attempt >= CAPABILITY_WARMUP_MAX_ATTEMPTS) {
                    (*callback)(failedSession(WalletFailure::CapabilityUnavailable));
                    return;
                }
                QTimer::singleShot(CAPABILITY_WARMUP_RETRY_MS,
                                   m_impl->callbackContext.get(),
                                   [this, paths, attempt, generation, callback, progress]() {
                    retryCapabilityAsync(paths, attempt + 1, generation, callback, progress);
                });
                return;
            }

            openAfterCapabilityAsync(paths, generation, callback, progress);
        });
}

void LogosWalletProvider::openAfterCapabilityAsync(
    const WalletPaths& paths,
    quint64 generation,
    const std::shared_ptr<SessionCallback>& callback,
    const std::shared_ptr<ProgressCallback>& progress)
{
    if (generation != m_generation)
        return;

    const QPointer<QObject> alive(m_impl->callbackContext.get());
    const auto finishOpen = std::make_shared<std::function<void(bool, WalletFailure)>>();
    *finishOpen = [this, alive, generation, callback, progress](bool adopted,
                                                         WalletFailure failure) {
        if (!alive || generation != m_generation)
            return;
        if (failure != WalletFailure::None) {
            (*callback)(failedSession(failure));
            return;
        }

        m_connected = true;
        loadSnapshotAsync(generation,
            [this, alive, generation, adopted, callback](WalletSnapshot snapshot) {
                if (!alive || generation != m_generation)
                    return;
                WalletSession session;
                session.adopted = adopted;
                session.failure = snapshot.failure;
                session.snapshot = std::move(snapshot);
                (*callback)(std::move(session));
            }, *progress);
    };

    // Each time, not only when the app starts: another copy can be searching for its accounts now.
    if (QFileInfo::exists(unfinishedRestorePath(paths.storage)))
        return (*finishOpen)(false, WalletFailure::Unfinished);
    if (phraseIsUnconfirmed(paths.storage))
        return (*finishOpen)(false, WalletFailure::PhraseUnconfirmed);

    const auto openStored = [this, alive, generation, paths, finishOpen]() {
        if (!alive || generation != m_generation)
            return;
        if (!QFileInfo::exists(paths.storage)) {
            (*finishOpen)(false, WalletFailure::WalletMissing);
            return;
        }
        m_impl->logos->lez_core.openAsync(
            paths.config, paths.storage, paths.password, USE_RPC_SEQUENCER,
            [this, alive, generation, finishOpen](int result) {
                if (!alive || generation != m_generation)
                    return;
                const WalletFailure failure = walletOpenFailure(result);
                if (failure != WalletFailure::OpenFailed)
                    return (*finishOpen)(false, failure);
                // Is it only that the one restored since the last start is still open?
                m_impl->logos->lez_core.get_sequencer_addrAsync(
                    [this, alive, generation, finishOpen](QString address) {
                        if (alive && generation == m_generation)
                            (*finishOpen)(false, RestoreRelay::isAddress(address)
                                                     ? WalletFailure::ReopenNeeded : WalletFailure::OpenFailed);
                    });
            });
    };

    // An explicit unlock must be checked by the wallet, even if a shared session appeared
    // while the password dialog was open.
    if (paths.requirePasswordCheck || !paths.password.isEmpty()) {
        openStored();
        return;
    }

    m_impl->logos->lez_core.get_sequencer_addrAsync(
        [this, alive, generation, finishOpen, openStored](QString address) {
            if (!alive || generation != m_generation)
                return;
            if (!address.isEmpty()) {
                (*finishOpen)(true, RestoreRelay::isAddress(address)
                                        ? WalletFailure::ReopenNeeded : WalletFailure::None);
                return;
            }
            m_impl->logos->lez_core.list_accountsAsync(
                [this, alive, generation, finishOpen, openStored](QVariantList accounts) {
                    if (!alive || generation != m_generation)
                        return;
                    if (!accounts.isEmpty())
                        (*finishOpen)(true, WalletFailure::None);
                    else
                        openStored();
                });
        });
}

WalletCreation LogosWalletProvider::createWallet(const WalletPaths& paths,
                                                  const QString& password)
{
    clearSnapshot();
    if (!m_impl->logos)
        return failedCreation(WalletFailure::WalletUnavailable);

    const QFileInfo configInfo(paths.config);
    const QFileInfo storageInfo(paths.storage);
    if (!QDir().mkpath(configInfo.absolutePath())
        || !QDir().mkpath(storageInfo.absolutePath())) {
        return failedCreation(WalletFailure::CreateFailed);
    }
    const QString unfinished = unfinishedRestorePath(paths.storage);
    const QString unconfirmed = unconfirmedPhrasePath(paths.storage);
    // One at a time here, whatever it makes the wallet from. Held for as long as the wallet module
    // may have one open that isn't whole, or whose phrase is on the screen: another copy of
    // Basecamp would write over its file.
    bool mayBeOpen = m_impl->restoreLock != nullptr;
    if (const WalletFailure failure = m_impl->lockRestore(paths.storage); failure != WalletFailure::None)
        return failedCreation(failure);
    const auto release = qScopeGuard([this, &mayBeOpen, alive = QPointer<QObject>(m_impl->callbackContext.get())] {
        if (alive && !mayBeOpen)
            m_impl->restoreLock.reset();
    });
    if (QFileInfo::exists(unfinished) || (paths.replaceUnconfirmed && phraseIsUnconfirmed(paths.storage))) {
        mayBeOpen = true;
        // No answer: the wallet module is busy, and a search is what keeps it busy for long.
        if (!walletAnswers())
            return failedCreation(WalletFailure::RestoreRunning);
        // Its wallet is still open, so no other can be made, and without the mark the half of it
        // that was found would pass for a whole one.
        if (sharedWalletIsOpen())
            return failedCreation(WalletFailure::RestartNeeded);
        mayBeOpen = false;
        if (!setAsideUnfinishedRestore(paths.storage))
            return failedCreation(WalletFailure::CreateFailed);
    } else if (QFileInfo::exists(paths.storage) || sharedWalletIsOpen()) {
        // Looked at now and not at the start: another program can have put it there since. The
        // wallet library would write over it.
        return failedCreation(WalletFailure::WalletExists);
    }
    if (!QFileInfo::exists(paths.config))
        limitBlocksPerRequest(paths.config);
    // One until it is whole and its phrase is here to be shown: no app opens such a wallet. The
    // other until somebody says that they have the phrase.
    QFile mark(unfinished), note(unconfirmed);
    if (!note.open(QIODevice::WriteOnly) || !mark.open(QIODevice::WriteOnly)) {
        note.remove();
        return failedCreation(WalletFailure::FolderUnwritable);
    }
    note.close();
    mark.close();

    struct CreationState {
        QString mnemonic;
        bool finished = false;
    };
    const auto state = std::make_shared<CreationState>();
    const QPointer<QObject> alive(m_impl->callbackContext.get());
    QElapsedTimer since;
    since.start();
    QEventLoop waitForCreation;
    QObject::connect(m_impl->callbackContext.get(), &QObject::destroyed,
                     &waitForCreation, &QEventLoop::quit);
    m_impl->logos->lez_core.create_newAsync(
        paths.config, paths.storage, password, USE_RPC_SEQUENCER,
        [state, waiting = QPointer<QEventLoop>(&waitForCreation)](QString mnemonic) {
            state->mnemonic = std::move(mnemonic);
            state->finished = true;
            if (waiting)
                waiting->quit();
        }, Timeout(WALLET_CREATE_TIMEOUT_MS));
    if (alive && !state->finished)
        waitForCreation.exec();
    if (!alive)
        return failedCreation(WalletFailure::WalletUnavailable);

    WalletCreation creation;
    creation.mnemonic = std::move(state->mnemonic);
    if (creation.mnemonic.isEmpty()) {
        // No answer isn't a refusal, in time or before it: it may still be made, or is made and open.
        if (since.hasExpired(WALLET_CREATE_TIMEOUT_MS) || QFileInfo::exists(paths.storage) || !walletAnswers()
            || sharedWalletIsOpen()) {
            mayBeOpen = true;
            return failedCreation(WalletFailure::RestartNeeded);
        }
        mayBeOpen = false;
        QFile::remove(unfinished);
        QFile::remove(unconfirmed);
        return failedCreation(WalletFailure::CreateFailed);
    }
    // Until somebody says that they have the phrase.
    mayBeOpen = true;

    m_connected = true;
    // Only this writes the wallet's file. The mark goes once there is a whole one.
    if (!save() || !QFile::remove(unfinished)) {
        creation.failure = WalletFailure::SaveFailed;
        creation.snapshot.failure = creation.failure;
        return creation;
    }

    return creation;
}

WalletFailure LogosWalletProvider::confirmPhrase(const WalletPaths& paths)
{
    const QString note = unconfirmedPhrasePath(paths.storage);
    const bool held = m_impl->restoreLock != nullptr;
    // Held by another copy: there the phrase is on the screen, or a wallet is being made.
    if (const WalletFailure failure = m_impl->lockRestore(paths.storage); failure != WalletFailure::None)
        return failure;
    const bool gone = !QFile::exists(note) || QFile::remove(note);
    // One that couldn't be saved is open and stays unfinished.
    if (!held || (gone && !QFileInfo::exists(unfinishedRestorePath(paths.storage))))
        m_impl->restoreLock.reset();
    return gone ? WalletFailure::None : WalletFailure::FolderUnwritable;
}

void LogosWalletProvider::restoreWalletAsync(const WalletPaths& paths, const QString& password,
                                             const QString& mnemonic, RestoreCallback callback,
                                             ProgressCallback progress)
{
    if (!recoveryPhraseProblem(mnemonic).isEmpty())
        return callback(WalletFailure::InvalidPhrase);
    if (!m_impl->logos)
        return callback(WalletFailure::WalletUnavailable);

    clearSnapshot();
    const quint64 generation = ++m_generation;
    const QPointer<QObject> alive(m_impl->callbackContext.get());
    const QString marker = unfinishedRestorePath(paths.storage);
    auto* watch = new QTimer(m_impl->callbackContext.get());
    const auto finish = std::make_shared<RestoreCallback>(
        [this, callback = std::move(callback), watch](WalletFailure failure) {
            delete watch;
            if (m_impl->relay)
                m_impl->relay->stop();
            callback(failure);
        });

    // Searches to a depth, and one deeper if that wasn't deep enough.
    // As high as the chain was when the search began. A wallet that read less misses accounts.
    const auto height = std::make_shared<int>(0);
    const auto startWatch = [this, alive, storage = paths.storage, progress, watch, height] {
        m_impl->logos->lez_core.get_current_block_heightAsync(
            [alive, storage, progress, watch = QPointer<QTimer>(watch), known = height](int height) {
                if (!alive || !watch || height <= 0)
                    return;
                *known = height;
                QObject::connect(watch, &QTimer::timeout, watch, [storage, progress, height] {
                    reportSyncProgress(progress, blocksRead(storage), quint64(height));
                });
                watch->start(WALLET_RESTORE_PROGRESS_MS);
            });
    };
    // Gone with the last of the functions below: when the search ends, fails or is stopped.
    struct Phrase {
        QString text;
        explicit Phrase(QString value) : text(std::move(value)) { }
        Q_DISABLE_COPY_MOVE(Phrase)
        ~Phrase() { wipe(text); }
    };
    const auto phrase = std::make_shared<Phrase>(tidyPhrase(mnemonic));
    const auto search = std::make_shared<std::function<void(unsigned)>>();
    const std::weak_ptr<std::function<void(unsigned)>> again = search;
    *search = [this, alive, generation, phrase, marker, finish, again, height](unsigned depth) {
        const auto keep = again.lock();
        m_impl->logos->lez_core.restore_storageAsync(phrase->text, depth,
            [this, alive, generation, phrase, marker, finish, keep, height, depth](int result) {
                if (!alive || generation != m_generation)
                    return;
                // After a deeper search the wallet is open with a password that isn't kept here any
                // more, so only a restart goes on from there.
                const auto failed = m_impl->restorePassword.isEmpty() ? WalletFailure::RestartNeeded : WalletFailure::RestoreFailed;
                if (result != WALLET_FFI_SUCCESS)
                    return (*finish)(result == WALLET_FFI_INVALID_PHRASE ? WalletFailure::InvalidPhrase : failed);
                // A call that got no answer also gives 0. A wallet that was searched is synced.
                // The chain grew while it searched, so what it read is at least what was there then.
                if (*height <= 0) {
                    const int now = m_impl->logos->lez_core.get_current_block_height();
                    // A chain younger than that gap has to be read too.
                    *height = now > 0 ? qMax(1, now - RESTORE_BLOCKS_BEHIND) : 0;
                }
                const int synced = m_impl->logos->lez_core.get_last_synced_block();
                if (*height <= 0 || synced < *height)
                    return (*finish)(failed);
                int used[2] = { 0, 0 };
                logos::CallError listError;
                const QVariantList accounts = m_impl->logos->lez_core.list_accounts(&listError);
                // Every wallet has at least the first account of its phrase.
                if (!listError.ok() || accounts.isEmpty())
                    return (*finish)(failed);
                for (const QVariant& account : accounts)
                    ++used[account.toMap().value(QStringLiteral("is_public")).toBool() ? 1 : 0];
                // The wallet drops unused accounts from the last one back to the first used one,
                // so more than the layers before it hold means that the last layer is in use.
                if (qMax(used[0], used[1]) >= 1 << (depth - 2) && depth < RESTORE_MAX_DEPTH)
                    return (*keep)(qMax(depth + 1, RESTORE_SECOND_DEPTH));
                if (!save() || !QFile::remove(marker))
                    return (*finish)(WalletFailure::SaveFailed);
                wipe(m_impl->restorePassword);
                m_impl->restoreLock.reset();
                m_impl->foundDepth = depth;
                m_impl->foundSalt = QUuid::createUuid().toRfc4122();
                m_impl->foundPhrase = m_impl->markOf(phrase->text);
                // The wallet keeps asking the relay until the next start opens it with the user's
                // own settings. Nothing is read or sent through it before that.
                (*finish)(WalletFailure::ReopenNeeded);
            }, Timeout(WALLET_RESTORE_TIMEOUT_MS));
    };

    if (!QDir().mkpath(QFileInfo(paths.config).absolutePath())
        || !QDir().mkpath(QFileInfo(paths.storage).absolutePath()))
        return (*finish)(WalletFailure::CreateFailed);
    if (const WalletFailure failure = m_impl->lockRestore(paths.storage); failure != WalletFailure::None)
        return (*finish)(failure);
    if (!walletAnswers()) {
        if (m_impl->restorePassword.isEmpty())
            m_impl->restoreLock.reset();
        return (*finish)(WalletFailure::RestoreRunning);
    }
    const bool unfinished = QFileInfo::exists(marker);
    if (sharedWalletIsOpen()) {
        if (!unfinished) {
            // Without a password: a deeper search in the wallet that was found here just now.
            const unsigned depth = qMin(qMax(m_impl->foundDepth + 2, RESTORE_SECOND_DEPTH), RESTORE_MAX_DEPTH);
            const bool deeper = password.isEmpty() && m_impl->foundDepth > 0 && m_impl->relay;
            const bool same = deeper && m_impl->markOf(phrase->text) == m_impl->foundPhrase;
            QFile mark(marker);
            if (!same || !m_impl->relay->start() || !mark.open(QIODevice::WriteOnly)) {
                m_impl->restoreLock.reset();
                return (*finish)(!deeper ? WalletFailure::WalletExists
                                 : same ? WalletFailure::RestartNeeded : WalletFailure::OtherPhrase);
            }
            mark.close();
            m_impl->foundDepth = 0;
            startWatch();
            return (*search)(depth);
        }
        if (m_impl->restorePassword.isEmpty() || password != m_impl->restorePassword
            || !m_impl->relay || !m_impl->relay->start())
            return (*finish)(WalletFailure::RestartNeeded);
        startWatch();
        return (*search)(RESTORE_DEPTH);
    }
    if (QFileInfo::exists(paths.storage) && !unfinished) {
        m_impl->restoreLock.reset();
        return (*finish)(WalletFailure::WalletExists);
    }
    limitBlocksPerRequest(paths.config);
    const QString settings = restoreSettingsPath(paths.storage);
    const QUrl node = nodeAddress(paths.config);
    m_impl->relay = std::make_unique<RestoreRelay>(node);
    QFile mark(marker);
    // The mark comes last: what fails before it leaves no trace.
    if (node.isEmpty() || !m_impl->relay->start()
        || !writeRestoreSettings(settings, paths.config, m_impl->relay->address())
        || !setAsideUnfinishedRestore(paths.storage) || !mark.open(QIODevice::WriteOnly)) {
        QFile::remove(settings);
        m_impl->restoreLock.reset();
        return (*finish)(WalletFailure::CreateFailed);
    }
    mark.close();
    // Whoever restores has the phrase.
    QFile::remove(unconfirmedPhrasePath(paths.storage));

    // The wallet can only restore into one that is open. The phrase of this one is never used.
    m_impl->logos->lez_core.create_newAsync(
        settings, paths.storage, password, USE_RPC_SEQUENCER,
        [this, alive, generation, password, settings, finish, search, startWatch](QString unused) {
            QFile::remove(settings);
            if (!alive || generation != m_generation)
                return;
            if (unused.isEmpty())
                return (*finish)(WalletFailure::CreateFailed);
            m_impl->restorePassword = password;
            startWatch();
            (*search)(RESTORE_DEPTH);
        }, Timeout(WALLET_CREATE_TIMEOUT_MS));
}

unsigned LogosWalletProvider::searchedDepth() const
{
    return m_impl->foundDepth;
}

WalletSnapshot LogosWalletProvider::snapshot(bool forceRefresh)
{
    if (m_snapshotReady && !forceRefresh)
        return m_snapshot;
    if (!m_connected) {
        WalletSnapshot result;
        result.failure = WalletFailure::WalletUnavailable;
        return result;
    }

    WalletSnapshot result = loadSnapshot();
    if (result.ok()) {
        m_snapshot = result;
        m_snapshotReady = true;
    }
    return result;
}

void LogosWalletProvider::snapshotAsync(bool forceRefresh,
                                        SnapshotCallback callback,
                                        ProgressCallback progress)
{
    if (m_snapshotReady && !forceRefresh) {
        const WalletSnapshot snapshot = m_snapshot;
        QTimer::singleShot(0, m_impl->callbackContext.get(),
                           [callback = std::move(callback), snapshot]() mutable {
            callback(snapshot);
        });
        return;
    }
    if (!m_connected) {
        WalletSnapshot snapshot;
        snapshot.failure = WalletFailure::WalletUnavailable;
        QTimer::singleShot(0, m_impl->callbackContext.get(),
                           [callback = std::move(callback), snapshot]() mutable {
            callback(snapshot);
        });
        return;
    }
    loadSnapshotAsync(++m_generation, std::move(callback), std::move(progress));
}

void LogosWalletProvider::currentBlockHeightAsync(HeightCallback callback)
{
    if (!m_impl->logos || !m_connected) {
        QTimer::singleShot(0, m_impl->callbackContext.get(),
                           [callback = std::move(callback)]() { callback(-1); });
        return;
    }

    const QPointer<QObject> alive(m_impl->callbackContext.get());
    m_impl->logos->lez_core.get_current_block_heightAsync(
        [alive, callback = std::move(callback)](int height) {
            if (alive)
                callback(height > 0 ? height : -1);
        });
}

void LogosWalletProvider::clearSnapshot()
{
    m_snapshot = {};
    m_snapshotReady = false;
}

WalletAccountCreation LogosWalletProvider::createAccount(bool isPublic)
{
    WalletAccountCreation creation;
    if (!m_connected || !m_impl->logos) {
        creation.failure = WalletFailure::WalletUnavailable;
        return creation;
    }

    creation.accountId = isPublic
        ? m_impl->logos->lez_core.create_account_public()
        : m_impl->logos->lez_core.create_account_private();
    if (!isHex(creation.accountId, 64)) {
        creation.failure = WalletFailure::CreateFailed;
        return creation;
    }
    if (!save()) {
        creation.failure = WalletFailure::SaveFailed;
        return creation;
    }

    if (isPublic)
        creation.publicAccount = readPublicAccount(creation.accountId);

    clearSnapshot();
    creation.snapshot = snapshot(true);
    return creation;
}

WalletAccountRead LogosWalletProvider::readPublicAccount(const QString& accountId) const
{
    if (!m_impl->logos)
        return WalletAccountRead { accountId };
    return parsePublicAccount(
        accountId,
        m_impl->logos->lez_core.get_account_public(accountId));
}

void LogosWalletProvider::disconnect()
{
    ++m_generation;
    if (m_connected)
        save();
    clearSnapshot();
    m_connected = false;
}

// An empty answer and none at all look the same otherwise.
bool LogosWalletProvider::walletAnswers() const
{
    logos::CallError error;
    if (m_impl->logos)
        m_impl->logos->lez_core.get_sequencer_addr(&error);
    return m_impl->logos && error.ok();
}

bool LogosWalletProvider::sharedWalletIsOpen() const
{
    if (!m_impl->logos)
        return false;
    if (!m_impl->logos->lez_core.get_sequencer_addr().isEmpty())
        return true;
    return !m_impl->logos->lez_core.list_accounts().isEmpty();
}

WalletSnapshot LogosWalletProvider::loadSnapshot()
{
    WalletSnapshot result;
    result.currentBlockHeight = static_cast<quint64>(
        qMax(0, m_impl->logos->lez_core.get_current_block_height()));
    quint64 synced = qMin(result.currentBlockHeight,
                          static_cast<quint64>(qMax(0, m_impl->logos->lez_core.get_last_synced_block())));
    while (synced < result.currentBlockHeight) {
        const quint64 next = qMin(result.currentBlockHeight, synced + m_impl->blocksAtOnce);
        if (m_impl->logos->lez_core.sync_to_block(static_cast<int>(next)) == WALLET_FFI_SUCCESS) {
            synced = next;
        } else if (!m_impl->askForLess()) {
            result.failure = WalletFailure::ReadFailed;
            return result;
        }
    }
    result.lastSyncedBlock = static_cast<quint64>(
        qMax(0, m_impl->logos->lez_core.get_last_synced_block()));
    result.sequencerAddress = m_impl->logos->lez_core.get_sequencer_addr();

    const QVariantList entries = m_impl->logos->lez_core.list_accounts();
    result.accounts.reserve(entries.size());
    result.publicAccountReads.reserve(entries.size());
    for (const QVariant& value : entries) {
        const QVariantMap entry = value.toMap();
        const QString address = entry.value(QStringLiteral("account_id")).toString();
        if (entry.isEmpty() || !isHex(address, 64)) {
            result.failure = WalletFailure::ReadFailed;
            return result;
        }

        WalletAccount account;
        account.address = address;
        account.isPublic = entry.value(QStringLiteral("is_public"), true).toBool();
        if (account.isPublic) {
            const WalletAccountRead read = readPublicAccount(address);
            result.publicAccountReads.append(read);
            account.balance = read.ok()
                ? littleEndianU128ToDecimal(read.balanceHex)
                : m_impl->logos->lez_core.get_balance(address, true);
        } else {
            account.balance = m_impl->logos->lez_core.get_balance(address, false);
        }
        result.accounts.append(account);
    }

    if (!save())
        result.failure = WalletFailure::SaveFailed;
    return result;
}

void LogosWalletProvider::loadSnapshotAsync(quint64 generation,
                                            SnapshotCallback callback,
                                            ProgressCallback progress)
{
    if (!m_impl->logos || generation != m_generation)
        return;

    const QPointer<QObject> alive(m_impl->callbackContext.get());
    const auto completed = std::make_shared<SnapshotCallback>(std::move(callback));
    const auto progressCallback = std::make_shared<ProgressCallback>(std::move(progress));
    const auto failed = std::make_shared<std::function<void(WalletFailure)>>();
    *failed = [this, alive, generation, completed](WalletFailure failure) {
        if (!alive || generation != m_generation)
            return;
        WalletSnapshot snapshot;
        snapshot.failure = failure;
        (*completed)(std::move(snapshot));
    };

    const auto loadAccounts = std::make_shared<std::function<void(int)>>();
    *loadAccounts = [this, alive, generation, completed, failed](int currentHeight) {
        if (!alive || generation != m_generation)
            return;

        m_impl->logos->lez_core.get_last_synced_blockAsync(
            [this, alive, generation, currentHeight, completed, failed](int lastSynced) {
                if (!alive || generation != m_generation)
                    return;
                m_impl->logos->lez_core.get_sequencer_addrAsync(
                    [this, alive, generation, currentHeight, lastSynced, completed, failed](
                        QString address) {
                        if (!alive || generation != m_generation)
                            return;
                        m_impl->logos->lez_core.list_accountsAsync(
                            [this, alive, generation, currentHeight, lastSynced,
                             address = std::move(address), completed, failed](
                                QVariantList entries) {
                                if (!alive || generation != m_generation)
                                    return;

                                struct SnapshotState {
                                    WalletSnapshot snapshot;
                                    QVector<WalletAccountRead> publicReads;
                                    QVector<bool> publicFlags;
                                    qsizetype remaining = 0;
                                };
                                auto state = std::make_shared<SnapshotState>();
                                state->snapshot.currentBlockHeight = static_cast<quint64>(
                                    qMax(0, currentHeight));
                                state->snapshot.lastSyncedBlock = static_cast<quint64>(
                                    qMax(0, lastSynced));
                                state->snapshot.sequencerAddress = std::move(address);
                                state->snapshot.accounts.resize(entries.size());
                                state->publicReads.resize(entries.size());
                                state->publicFlags.resize(entries.size());
                                state->remaining = entries.size();

                                for (qsizetype index = 0; index < entries.size(); ++index) {
                                    const QVariantMap entry = entries.at(index).toMap();
                                    const QString accountId = entry
                                        .value(QStringLiteral("account_id")).toString();
                                    if (entry.isEmpty() || !isHex(accountId, 64)) {
                                        (*failed)(WalletFailure::ReadFailed);
                                        return;
                                    }
                                    state->snapshot.accounts[index] = WalletAccount {
                                        accountId,
                                        {},
                                        entry.value(QStringLiteral("is_public"), true).toBool(),
                                    };
                                    state->publicFlags[index] =
                                        state->snapshot.accounts.at(index).isPublic;
                                }

                                auto finishOne = std::make_shared<std::function<void()>>();
                                *finishOne = [this, alive, generation, state, completed]() mutable {
                                    if (!alive || generation != m_generation || --state->remaining > 0)
                                        return;
                                    for (qsizetype index = 0;
                                         index < state->publicReads.size(); ++index) {
                                        if (state->publicFlags.at(index))
                                            state->snapshot.publicAccountReads.append(
                                                state->publicReads.at(index));
                                    }
                                    m_impl->logos->lez_core.saveAsync(
                                        [this, alive, generation, state, completed](int result) mutable {
                                            if (!alive || generation != m_generation)
                                                return;
                                            if (result != WALLET_FFI_SUCCESS)
                                                state->snapshot.failure = WalletFailure::SaveFailed;
                                            if (state->snapshot.ok()) {
                                                m_snapshot = state->snapshot;
                                                m_snapshotReady = true;
                                            }
                                            (*completed)(std::move(state->snapshot));
                                        });
                                };

                                if (entries.isEmpty()) {
                                    state->remaining = 1;
                                    (*finishOne)();
                                    return;
                                }

                                for (qsizetype index = 0; index < entries.size(); ++index) {
                                    const WalletAccount account = state->snapshot.accounts.at(index);
                                    if (!account.isPublic) {
                                        m_impl->logos->lez_core.get_balanceAsync(
                                            account.address, false,
                                            [state, finishOne, index](QString balance) {
                                                state->snapshot.accounts[index].balance =
                                                    std::move(balance);
                                                (*finishOne)();
                                            });
                                        continue;
                                    }

                                    m_impl->logos->lez_core.get_account_publicAsync(
                                        account.address,
                                        [this, alive, generation, state, finishOne, index,
                                         accountId = account.address](QString payload) {
                                            if (!alive || generation != m_generation)
                                                return;
                                            const WalletAccountRead read =
                                                parsePublicAccount(accountId, payload);
                                            state->publicReads[index] = read;
                                            if (read.ok()) {
                                                state->snapshot.accounts[index].balance =
                                                    littleEndianU128ToDecimal(read.balanceHex);
                                                (*finishOne)();
                                                return;
                                            }
                                            m_impl->logos->lez_core.get_balanceAsync(
                                                accountId, true,
                                                [state, finishOne, index](QString balance) {
                                                    state->snapshot.accounts[index].balance =
                                                        std::move(balance);
                                                    (*finishOne)();
                                                });
                                        });
                                }
                            });
                    });
            });
    };

    m_impl->logos->lez_core.get_current_block_heightAsync(
        [this, alive, generation, failed, loadAccounts, progressCallback](
            int currentHeight) {
            if (!alive || generation != m_generation)
                return;

            m_impl->logos->lez_core.get_last_synced_blockAsync(
                [this, alive, generation, currentHeight, failed, loadAccounts, progressCallback](
                    int lastSynced) {
                    if (!alive || generation != m_generation)
                        return;

                    const quint64 target = static_cast<quint64>(qMax(0, currentHeight));
                    const quint64 starting = qMin(
                        target, static_cast<quint64>(qMax(0, lastSynced)));
                    if (target <= starting) {
                        reportSyncProgress(*progressCallback, target, target);
                        (*loadAccounts)(currentHeight);
                        return;
                    }

                    reportSyncProgress(*progressCallback, starting, target);
                    const auto syncNext = std::make_shared<std::function<void(quint64)>>();
                    const std::weak_ptr<std::function<void(quint64)>> weakSyncNext = syncNext;
                    *syncNext = [this, alive, generation, currentHeight, target, failed,
                                 loadAccounts, progressCallback, weakSyncNext](quint64 current) {
                        if (!alive || generation != m_generation)
                            return;
                        if (current >= target) {
                            (*loadAccounts)(currentHeight);
                            return;
                        }

                        const quint64 next = qMin(target, current + m_impl->blocksAtOnce);
                        // Keep recursion alive only while the SDK owns a pending callback.
                        m_impl->logos->lez_core.sync_to_blockAsync(
                            static_cast<int>(next),
                            [this, alive, generation, target, current, next, failed,
                             progressCallback, syncNext = weakSyncNext.lock()](int result) {
                                if (!alive || generation != m_generation)
                                    return;
                                if (result != WALLET_FFI_SUCCESS) {
                                    if (m_impl->askForLess())
                                        return (*syncNext)(current);
                                    (*failed)(WalletFailure::ReadFailed);
                                    return;
                                }
                                reportSyncProgress(*progressCallback, next, target);
                                (*syncNext)(next);
                            });
                    };
                    (*syncNext)(starting);
                });
        });
}

bool LogosWalletProvider::save() const
{
    return m_impl->logos
        && m_impl->logos->lez_core.save() == WALLET_FFI_SUCCESS;
}
