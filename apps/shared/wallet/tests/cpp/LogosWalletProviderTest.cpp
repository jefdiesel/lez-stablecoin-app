#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QNetworkInterface>
#include <QNetworkReply>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTimer>
#include <QUrl>
#include <QtTest>

#include <unistd.h>

#include <memory>
#include <optional>
#include <tuple>
#include <utility>

#include "FakeWalletProvider.h"
#include "LogosWalletProvider.h"
#include "RestoreRelay.h"
#include "WalletAccountModel.h"
#include "WalletController.h"
#include "logos_sdk.h"

namespace {
const QString ACCOUNT_A(64, QLatin1Char('a'));
const QString ACCOUNT_B(64, QLatin1Char('b'));
const QString PROGRAM_ID(64, QLatin1Char('c'));
const QString ACCOUNT_D(64, QLatin1Char('d'));

// A public account as lez_core reads it: a decimal nonce and each program's state on it,
// the native balance (a little-endian u128) as the native token program's.
QString publicAccountJson(const QString& program = PROGRAM_ID,
                          const QString& balance = QStringLiteral("01000000000000000000000000000000"),
                          const QString& nonce = QStringLiteral("0"),
                          const QString& data = QStringLiteral("00ff"))
{
    return QString::fromUtf8(QJsonDocument(QJsonObject {
        { QStringLiteral("nonce"), nonce },
        { QStringLiteral("actor_states"), QJsonArray {
            QJsonObject {
                { QStringLiteral("program"), QString(64, QLatin1Char('0')) },
                { QStringLiteral("data"), balance },
            },
            QJsonObject {
                { QStringLiteral("program"), program },
                { QStringLiteral("data"), data },
            },
        } },
    }).toJson(QJsonDocument::Compact));
}

QVariantMap accountEntry(const QString& id, bool isPublic)
{
    return {
        { QStringLiteral("account_id"), id },
        { QStringLiteral("is_public"), isPublic },
    };
}
}

class LogosWalletProviderTest : public QObject {
    Q_OBJECT

private slots:
    void adoptsOpenWalletAndCachesSnapshots();
    void retriesCapabilityWarmupSynchronously();
    void retriesCapabilityWarmupBeforeReadingWallet();
    void boundsPersistentCapabilityWarmupFailure();
    void reportsProgressDuringAsyncSync();
    void catchesUpInSmallStepsAfterARefusal();
    void releasesAsyncSyncProgress_data();
    void releasesAsyncSyncProgress();
    void opensConfiguredWalletWhenNoSharedSessionExists();
    void createsAndPersistsWallet();
    void restoresWallet();
    void restoreLeavesNoRelayBehind_data();
    void restoreLeavesNoRelayBehind();
    void removesRestoreSettingsAtTheNextStart();
    void restoredWalletWaitsForTheNextStart();
    void relayAsksAgain();
    void relayReadsAhead();
    void relayPassesOnlyReads();
    void checksRecoveryPhrase_data();
    void checksRecoveryPhrase();
    void wipesThePhrase();
    void restoreTellsItsProgress();
    void restoreNeverReplacesWallet();
    void createNeverReplacesWallet();
    void walletWhosePhraseWasNeverShownIsNotOpened();
    void unfinishedWalletIsNotOpened();
    void walletWhosePhraseNobodyConfirmedSaysSo();
    void walletThatCannotBeSavedStaysUnfinished();
    void noAnswerWhileMakingAWalletIsNoRefusal();
    void unwritableFolderIsNoOtherCopy();
    void controllerAsksAboutAnUnconfirmedPhrase();
    void restoreThatCannotBeginLeavesNoTrace();
    void restoreStartsAgain();
    void limitsBlocksPerRequest();
    void controllerRestoresWallet();
    void controllerKeepsToTheWalletThatIsThere();
    void cancelsWalletCreationOnDestruction_data();
    void cancelsWalletCreationOnDestruction();
    void cancelsControllerCreationOnDestruction();
    void cancelsCapabilityRetryOnDestruction();
    void cancelsPendingReplyOnDestruction_data();
    void cancelsPendingReplyOnDestruction();
    void cancelsQueuedCompletionOnDestruction_data();
    void cancelsQueuedCompletionOnDestruction();
    void releasesCompletedSnapshotCallback_data();
    void releasesCompletedSnapshotCallback();
    void validatesCompletePublicAccountPayloads();
    void fallsBackToBalanceWhenPublicReadFails();
    void createsAndPersistsAccounts();
    void preservesCreatedAccountWhenPublicReadFails();
    void preservesCreatedAccountWhenSnapshotRefreshFails();
    void exposesStableAccountModelRoles();
    void fakeProviderImplementsConsumerContract();
    void controllerOwnsUiWalletFlow();
    void controllerLeavesEncryptedWalletLockedOnStartup();
    void controllerPreservesWalletPathsForWalletLifecycle();
    void controllerRejectsDuplicateOpenWhileStarting();
    void controllerCanRetryAfterOpenFailure();
    void controllerPollsSnapshotsAndRetriesAfterFailure();
    void controllerPollSkipsSyncWithoutNewBlocks();
    void controllerManualRetryReportsOutcome();
    void providerReadsBlockHeightWithoutSyncing();
    void controllerExposesProgressAndCancelsInitialSync();
    void controllerCreatesWalletBeforeAsyncSyncCompletes();
    void controllerStopsReachabilityChecksAfterDisconnect();
    void controllerSelectsFundedFeePayer();
    void actorWalletSelectsBelowLegacyReserve();
};

void LogosWalletProviderTest::adoptsOpenWalletAndCachesSnapshots()
{
    LogosModules modules;
    modules.lez_core.sequencerAddress = QStringLiteral("http://sequencer");
    modules.lez_core.currentBlockHeight = 12;
    modules.lez_core.lastSyncedBlock = 11;
    modules.lez_core.accounts = {
        accountEntry(ACCOUNT_A, true),
        accountEntry(ACCOUNT_B, false),
    };
    modules.lez_core.publicAccounts.insert(
        ACCOUNT_A, publicAccountJson());
    modules.lez_core.balances.insert(ACCOUNT_B, QStringLiteral("42"));

    LogosWalletProvider provider(&modules);
    const WalletSession session = provider.connect({ QStringLiteral("unused"), QStringLiteral("unused") });

    QVERIFY(session.ok());
    QVERIFY(session.adopted);
    QCOMPARE(session.snapshot.accounts.size(), 2);
    QCOMPARE(session.snapshot.accounts.at(0).balance, QStringLiteral("1"));
    QCOMPARE(session.snapshot.accounts.at(1).balance, QStringLiteral("42"));
    QCOMPARE(session.snapshot.publicAccountReads.size(), 1);
    QCOMPARE(session.snapshot.currentBlockHeight, quint64(12));
    QCOMPARE(session.snapshot.lastSyncedBlock, quint64(11));

    const int listCalls = modules.lez_core.listCalls;
    const int readCalls = modules.lez_core.publicReadCalls;
    QVERIFY(provider.snapshot().ok());
    QCOMPARE(modules.lez_core.listCalls, listCalls);
    QCOMPARE(modules.lez_core.publicReadCalls, readCalls);

    QVERIFY(provider.snapshot(true).ok());
    QVERIFY(modules.lez_core.listCalls > listCalls);
    QVERIFY(modules.lez_core.publicReadCalls > readCalls);

    modules.lez_core.publicAccounts[ACCOUNT_A] = publicAccountJson(
        PROGRAM_ID, QString(32, QLatin1Char('f')));
    QCOMPARE(provider.snapshot(true).accounts.at(0).balance,
             QStringLiteral("340282366920938463463374607431768211455"));

    provider.clearSnapshot();
    const int afterRefresh = modules.lez_core.listCalls;
    QVERIFY(provider.snapshot().ok());
    QVERIFY(modules.lez_core.listCalls > afterRefresh);

    provider.disconnect();
    QCOMPARE(provider.snapshot().failure, WalletFailure::WalletUnavailable);
}

void LogosWalletProviderTest::retriesCapabilityWarmupBeforeReadingWallet()
{
    LogosModules modules;
    modules.lez_core.sequencerAddress = QStringLiteral("http://sequencer");
    modules.lez_core.versionFailuresRemaining = 2;

    LogosWalletProvider provider(&modules);
    bool completed = false;
    WalletSession result;
    provider.connectAsync({}, [&completed, &result](WalletSession session) {
        result = std::move(session);
        completed = true;
    });

    QTRY_VERIFY_WITH_TIMEOUT(modules.lez_core.versionCalls >= 2, 1000);
    QCOMPARE(modules.lez_core.listCalls, 0);
    QTRY_VERIFY_WITH_TIMEOUT(completed, 3000);
    QVERIFY(result.ok());
    QCOMPARE(modules.lez_core.versionCalls, 3);
    QCOMPARE(modules.lez_core.listCalls, 1);
}

void LogosWalletProviderTest::retriesCapabilityWarmupSynchronously()
{
    LogosModules modules;
    modules.lez_core.sequencerAddress = QStringLiteral("http://sequencer");
    modules.lez_core.versionFailuresRemaining = 2;

    LogosWalletProvider provider(&modules);
    const WalletSession result = provider.connect({});

    QVERIFY(result.ok());
    QCOMPARE(modules.lez_core.versionCalls, 3);
    QCOMPARE(modules.lez_core.listCalls, 1);
}

void LogosWalletProviderTest::boundsPersistentCapabilityWarmupFailure()
{
    LogosModules modules;
    modules.lez_core.versionFailuresRemaining = -1;

    LogosWalletProvider provider(&modules);
    bool completed = false;
    WalletSession result;
    provider.connectAsync({}, [&completed, &result](WalletSession session) {
        result = std::move(session);
        completed = true;
    });

    QTRY_VERIFY_WITH_TIMEOUT(completed, 7000);
    QCOMPARE(result.failure, WalletFailure::CapabilityUnavailable);
    QVERIFY(modules.lez_core.versionCalls <= 100);
    QCOMPARE(modules.lez_core.listCalls, 0);
    QCOMPARE(modules.lez_core.openCalls, 0);
}

void LogosWalletProviderTest::reportsProgressDuringAsyncSync()
{
    LogosModules modules;
    modules.lez_core.sequencerAddress = QStringLiteral("http://sequencer");
    modules.lez_core.currentBlockHeight = 1500;

    LogosWalletProvider provider(&modules);
    QVector<WalletSyncProgress> progress;
    bool completed = false;
    provider.connectAsync({},
        [&completed](WalletSession session) {
            completed = session.ok();
        },
        [&progress](WalletSyncProgress update) {
            progress.append(update);
        });

    QTRY_VERIFY_WITH_TIMEOUT(completed, 1000);
    QVERIFY(progress.size() >= 4);
    QVERIFY(progress.first().known);
    QCOMPARE(progress.first().currentBlock, quint64(0));
    QCOMPARE(progress.first().targetBlock, quint64(1500));
    QCOMPARE(progress.first().remainingBlocks, quint64(1500));
    QVERIFY(progress.last().known);
    QCOMPARE(progress.last().currentBlock, quint64(1500));
    QCOMPARE(progress.last().targetBlock, quint64(1500));
    QCOMPARE(progress.last().remainingBlocks, quint64(0));
    for (qsizetype index = 1; index < progress.size(); ++index)
        QVERIFY(progress.at(index - 1).currentBlock < progress.at(index).currentBlock);
}

// A wallet somebody already has asks for 100 blocks at once, which the node can refuse for ever.
void LogosWalletProviderTest::catchesUpInSmallStepsAfterARefusal()
{
    for (const bool waits : { false, true }) {
        LogosModules modules;
        modules.lez_core.sequencerAddress = QStringLiteral("http://sequencer");
        modules.lez_core.currentBlockHeight = 1500;
        modules.lez_core.lastSyncedBlock = 1400;
        modules.lez_core.mostBlocks = 7;
        LogosWalletProvider provider(&modules);
        WalletSession session;
        bool completed = !waits;
        if (waits)
            provider.connectAsync({}, [&](WalletSession value) { completed = true; session = value; });
        else
            session = provider.connect({});
        QTRY_VERIFY_WITH_TIMEOUT(completed, 2000);
        QVERIFY(session.ok());
        QCOMPARE(modules.lez_core.lastSyncedBlock, 1500);
        // One refusal, then 15 steps.
        QCOMPARE(modules.lez_core.syncCalls, 16);
    }
    // Not even that few: said, and not tried for ever.
    LogosModules modules;
    modules.lez_core.sequencerAddress = QStringLiteral("http://sequencer");
    modules.lez_core.currentBlockHeight = 1500;
    modules.lez_core.mostBlocks = 1;
    LogosWalletProvider provider(&modules);
    QCOMPARE(provider.connect({}).failure, WalletFailure::ReadFailed);
    QCOMPARE(modules.lez_core.syncCalls, 2);
}

void LogosWalletProviderTest::releasesAsyncSyncProgress_data()
{
    QTest::addColumn<bool>("deferred");
    QTest::addColumn<bool>("fails");
    QTest::addColumn<bool>("cancelled");
    QTest::newRow("immediate-success") << false << false << false;
    QTest::newRow("deferred-success") << true << false << false;
    QTest::newRow("deferred-error") << true << true << false;
    QTest::newRow("deferred-disconnect") << true << false << true;
}

void LogosWalletProviderTest::releasesAsyncSyncProgress()
{
    QFETCH(bool, deferred);
    QFETCH(bool, fails);
    QFETCH(bool, cancelled);

    LogosModules modules;
    modules.lez_core.sequencerAddress = QStringLiteral("http://sequencer");
    modules.lez_core.currentBlockHeight = 1024;
    modules.lez_core.deferSync = deferred;
    modules.lez_core.syncResult = fails ? -1 : 0;

    std::weak_ptr<int> lifetime;
    int completed = 0;
    QVector<WalletSyncProgress> progress;
    WalletSession result;
    {
        LogosWalletProvider provider(&modules);
        auto token = std::make_shared<int>(42);
        lifetime = token;
        provider.connectAsync({},
            [&completed, &result](WalletSession session) {
                ++completed;
                result = std::move(session);
            },
            [token, &progress](WalletSyncProgress update) {
                progress.append(update);
            });
        token.reset();

        if (deferred) {
            QCOMPARE(completed, 0);
            QCOMPARE(modules.lez_core.syncCalls, 1);
            QVERIFY(!lifetime.expired());
            if (cancelled)
                provider.disconnect();
            modules.lez_core.finishSync();
            // After a failure once more, with fewer blocks.
            if (!cancelled) {
                QCOMPARE(completed, 0);
                QCOMPARE(modules.lez_core.syncCalls, 2);
                QVERIFY(!lifetime.expired());
                modules.lez_core.finishSync();
            }
        }

        QCOMPARE(completed, cancelled ? 0 : 1);
        QCOMPARE(modules.lez_core.syncCalls, cancelled ? 1 : 2);
        QCOMPARE(progress.size(), fails || cancelled ? 1 : 3);
        if (!cancelled)
            QCOMPARE(result.failure, fails ? WalletFailure::ReadFailed : WalletFailure::None);
        // Only progress owns this token, isolating the recursive sync callback.
        QVERIFY(lifetime.expired());
        QVERIFY(!modules.lez_core.pendingSync);
    }
    QVERIFY(lifetime.expired());
}

void LogosWalletProviderTest::opensConfiguredWalletWhenNoSharedSessionExists()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString storage = directory.filePath(QStringLiteral("storage.json"));
    QFile file(storage);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.close();

    LogosModules modules;
    LogosWalletProvider provider(&modules);
    const WalletSession session = provider.connect({
        directory.filePath(QStringLiteral("wallet.json")),
        storage,
    });

    QVERIFY(session.ok());
    QVERIFY(!session.adopted);
    QCOMPARE(modules.lez_core.openCalls, 1);
    QCOMPARE(modules.lez_core.openedStorage, storage);
    QVERIFY(modules.lez_core.openedPassword.isEmpty());
    QVERIFY(modules.lez_core.openedForceRpc);

    bool completed = false;
    provider.connectAsync({ QStringLiteral("config"), storage },
                          [&completed](WalletSession result) { completed = result.ok(); });
    QVERIFY(completed);
    QCOMPARE(modules.lez_core.openedConfig, QStringLiteral("config"));

    LogosModules missingModules;
    LogosWalletProvider missingProvider(&missingModules);
    QCOMPARE(missingProvider.connect({ QStringLiteral("config"), QStringLiteral("missing") }).failure,
             WalletFailure::WalletMissing);
}

void LogosWalletProviderTest::createsAndPersistsWallet()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    LogosModules modules;
    LogosWalletProvider provider(&modules);
    const WalletPaths paths {
        directory.filePath(QStringLiteral("config/wallet.json")),
        directory.filePath(QStringLiteral("state/storage.json")),
    };
    const WalletCreation creation = provider.createWallet(paths, QStringLiteral("secret"));

    QVERIFY(creation.ok());
    QCOMPARE(creation.mnemonic, modules.lez_core.mnemonic);
    QCOMPARE(modules.lez_core.createAsyncCalls, 1);
    QCOMPARE(modules.lez_core.createdConfig, paths.config);
    QCOMPARE(modules.lez_core.createdStorage, paths.storage);
    QVERIFY(modules.lez_core.createdForceRpc);
    QCOMPARE(modules.lez_core.createdPassword, QStringLiteral("secret"));
    QVERIFY(modules.lez_core.saveCalls >= 1);

    QCOMPARE(provider.confirmPhrase(paths), WalletFailure::None);
    LogosModules rejectedModules;
    rejectedModules.lez_core.mnemonic.clear();
    LogosWalletProvider rejectedProvider(&rejectedModules);
    QCOMPARE(rejectedProvider.createWallet(paths, QStringLiteral("secret")).failure,
             WalletFailure::CreateFailed);

    LogosModules unsavedModules;
    unsavedModules.lez_core.saveResult = 1;
    LogosWalletProvider unsavedProvider(&unsavedModules);
    const WalletCreation unsaved = unsavedProvider.createWallet(paths, QStringLiteral("secret"));
    QCOMPARE(unsaved.failure, WalletFailure::SaveFailed);
    QCOMPARE(unsaved.mnemonic, unsavedModules.lez_core.mnemonic);
}

namespace {
// Published with BIP-39 as a test: entropy of zeros.
const QString PHRASE = QStringLiteral("abandon abandon abandon abandon abandon abandon abandon abandon "
                                      "abandon abandon abandon about");

struct RestoreCase {
    QTemporaryDir directory;
    WalletPaths paths { directory.filePath(QStringLiteral("wallet/wallet_config.json")),
                        directory.filePath(QStringLiteral("wallet/storage.json")) };
    LogosModules modules;
    std::unique_ptr<LogosWalletProvider> provider = std::make_unique<LogosWalletProvider>(&modules);

    RestoreCase() { modules.lez_core.currentBlockHeight = 90; }
    bool write(const QString& path, const QByteArray& text = "x")
    {
        QFile file(path);
        return QDir().mkpath(QFileInfo(path).path()) && file.open(QIODevice::WriteOnly) && file.write(text) == text.size();
    }
    WalletFailure run(const QString& phrase = PHRASE, const QString& password = QStringLiteral("secret"))
    {
        auto failure = std::make_shared<std::optional<WalletFailure>>();
        provider->restoreWalletAsync(paths, password, phrase,
                                     [failure](WalletFailure value) { *failure = value; });
        [&] { QTRY_VERIFY(failure->has_value()); }();
        return failure->value_or(WalletFailure::ReadFailed);
    }
    bool unfinished() const { return QFileInfo::exists(unfinishedRestorePath(paths.storage)); }
};
}

void LogosWalletProviderTest::restoresWallet()
{
    RestoreCase test;
    auto& core = test.modules.lez_core;
    core.lastSyncedBlock = 90;
    // The last of 7 layers is only reached by the 32nd account.
    core.restores = { { 0, 31 } };
    QCOMPARE(test.run(QStringLiteral(" Abandon abandon\n") + PHRASE.section(QLatin1Char(' '), 2) + QStringLiteral("  ")), WalletFailure::ReopenNeeded);
    QCOMPARE(core.restoredPhrase, PHRASE);
    QCOMPARE(core.restoredDepths, std::vector<unsigned>({ 7 }));
    QCOMPARE(core.createdPassword, QStringLiteral("secret"));
    QVERIFY(core.saveCalls > 0);
    QVERIFY(!test.unfinished());

    // Somebody with more accounts than the small search covers.
    RestoreCase deep;
    deep.modules.lez_core.lastSyncedBlock = 90;
    deep.modules.lez_core.restores = { { 0, 32 }, { 0, 200 }, { 0, 200 } };
    QCOMPARE(deep.run(), WalletFailure::ReopenNeeded);
    QCOMPARE(deep.modules.lez_core.restoredDepths, std::vector<unsigned>({ 7, 9, 10 }));
    QCOMPARE(deep.provider->searchedDepth(), 10u);

    // Stopped before the end of the chain, or nobody says what it found: not a wallet to trust.
    RestoreCase early, silent, none;
    early.modules.lez_core.lastSyncedBlock = 89;
    early.modules.lez_core.restores = { { 0, 3 } };
    QCOMPARE(early.run(), WalletFailure::RestoreFailed);
    QVERIFY(early.unfinished());
    silent.modules.lez_core.lastSyncedBlock = 90;
    silent.modules.lez_core.restores = { { 0, 3 } };
    silent.modules.lez_core.listUnanswered = true;
    QCOMPARE(silent.run(), WalletFailure::RestoreFailed);
    none.modules.lez_core.lastSyncedBlock = 90;
    none.modules.lez_core.restores = { { 0, 0 } };
    QCOMPARE(none.run(), WalletFailure::RestoreFailed);

    // How high the chain was at the start stays unknown: what it read is held against now.
    for (const auto& [now, read, good] : { std::tuple(90, 90, true), std::tuple(90, 0, false), std::tuple(1000, 801, true),
                                           std::tuple(1000, 799, false), std::tuple(0, 90, false) }) {
        RestoreCase busy;
        busy.modules.lez_core.heightUnanswered = true;
        busy.modules.lez_core.currentBlockHeight = now;
        busy.modules.lez_core.lastSyncedBlock = read;
        busy.modules.lez_core.restores = { { 0, 3 } };
        QCOMPARE(busy.run(), good ? WalletFailure::ReopenNeeded : WalletFailure::RestoreFailed);
    }

    // Somebody misses an account, and looks deeper in the wallet that was just found.
    auto& again = test.modules.lez_core;
    again.sequencerAddress = QStringLiteral("http://node");
    again.restores = { { 0, 31 }, { 0, 31 }, { 11, 0 } };
    const QString zoo = QStringLiteral("zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo wrong");
    QCOMPARE(test.run(zoo, {}), WalletFailure::OtherPhrase);
    QCOMPARE(test.run(PHRASE, QStringLiteral("secret")), WalletFailure::WalletExists);
    QCOMPARE(again.restoredDepths, std::vector<unsigned>({ 7 }));
    QVERIFY(!test.unfinished());
    QCOMPARE(test.run(PHRASE, {}), WalletFailure::ReopenNeeded);
    QCOMPARE(again.restoredDepths, std::vector<unsigned>({ 7, 9 }));
    QVERIFY(!test.unfinished());
    // One that fails leaves half a wallet, and that is marked.
    QCOMPARE(test.provider->searchedDepth(), 9u);
    // Only a restart helps there, and that is said at once.
    QCOMPARE(test.run(PHRASE, {}), WalletFailure::RestartNeeded);
    QCOMPARE(again.restoredDepths, std::vector<unsigned>({ 7, 9, 11 }));
    QVERIFY(test.unfinished());

    for (const char* phrase : { "", "abandon abandon about", "zebra zebra zebra zebra zebra zebra zebra zebra zebra zebra zebra zebra" }) {
        RestoreCase wrong;
        QCOMPARE(wrong.run(QString::fromLatin1(phrase)), WalletFailure::InvalidPhrase);
        QCOMPARE(wrong.modules.lez_core.createAsyncCalls, 0);
    }
}

// Whatever becomes of a restore, the settings that other programs use name the node.
void LogosWalletProviderTest::restoreLeavesNoRelayBehind_data()
{
    QTest::addColumn<int>("result");
    QTest::addColumn<bool>("killed");
    QTest::newRow("found") << 0 << false;
    QTest::newRow("failed") << 11 << false;
    QTest::newRow("ended in the middle") << 0 << true;
}

void LogosWalletProviderTest::restoreLeavesNoRelayBehind()
{
    QFETCH(int, result);
    QFETCH(bool, killed);
    RestoreCase test;
    auto& core = test.modules.lez_core;
    const QByteArray own = R"({"sequencer":{"sequencer_addr":"http://mine.example/"},"extra":1})";
    QVERIFY(test.write(test.paths.config, own));
    core.lastSyncedBlock = 90;
    core.restores = { { result, 3 } };
    core.deferredMethod = QStringLiteral("restore_storage");
    std::optional<WalletFailure> ended;
    test.provider->restoreWalletAsync(test.paths, QStringLiteral("secret"), PHRASE, [&ended](WalletFailure value) { ended = value; });
    QTRY_COMPARE(core.pendingReplies.size(), size_t(1));
    const QUrl relay(QJsonDocument::fromJson(core.createdSettings).object().value(QStringLiteral("sequencer")).toObject()
                         .value(QStringLiteral("sequencer_addr")).toString());
    QVERIFY2(RestoreRelay::isAddress(relay.toString()), core.createdSettings.constData());
    const auto listens = [&relay] {
        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, quint16(relay.port()));
        return socket.waitForConnected(1000);
    };
    const auto settled = [&test] {
        QDir folder = QFileInfo(test.paths.storage).dir();
        for (const QString& name : folder.entryList(QDir::Files | QDir::Hidden)) {
            QFile file(folder.filePath(name));
            if (!file.open(QIODevice::ReadOnly) || file.readAll().contains("127.0.0.1"))
                return false;
        }
        return true;
    };
    QVERIFY(listens());
    // Not even while it runs: a power cut can come at any time.
    QVERIFY(settled());
    if (killed)
        test.provider.reset();
    else
        core.completePendingReplies();
    QCOMPARE(ended.has_value(), !killed);
    QVERIFY(!listens());
    QVERIFY(settled());
    QFile config(test.paths.config);
    QVERIFY(config.open(QIODevice::ReadOnly));
    QCOMPARE(QJsonDocument::fromJson(config.readAll()).object().value(QStringLiteral("sequencer")).toObject()
                 .value(QStringLiteral("sequencer_addr")).toString(), QStringLiteral("http://mine.example/"));
}

// The one moment in which a file does name the relay is while the wallet reads it.
void LogosWalletProviderTest::removesRestoreSettingsAtTheNextStart()
{
    RestoreCase test;
    const QString home = QFileInfo(test.paths.storage).path();
    const QString left = restoreSettingsPath(test.paths.storage);
    qputenv("LEE_WALLET_HOME_DIR", home.toLocal8Bit());
    const auto reset = qScopeGuard([] { qunsetenv("LEE_WALLET_HOME_DIR"); });
    FakeWalletProvider provider;
    QVERIFY(test.write(left));
    {
        // A restore that runs in another copy of the app still needs them.
        QLockFile other(restoreLockPath(test.paths.storage));
        QVERIFY(other.tryLock(0));
        WalletController controller(provider, QStringLiteral("WalletRestoreTest"));
        QVERIFY(QFile::exists(left));
    }
    WalletController controller(provider, QStringLiteral("WalletRestoreTest"));
    QVERIFY(!QFile::exists(left));
}

// The wallet of a restore asks an address that is gone. It isn't used before the next start.
void LogosWalletProviderTest::restoredWalletWaitsForTheNextStart()
{
    LogosModules modules;
    auto& core = modules.lez_core;
    core.sequencerAddress = QStringLiteral("http://127.0.0.1:4711/logos-restore-00");
    core.accounts << QVariantMap { { QStringLiteral("account_id"), QString(64, QLatin1Char('a')) }, { QStringLiteral("is_public"), true } };
    LogosWalletProvider provider(&modules);
    WalletPaths paths { QStringLiteral("/nowhere/wallet_config.json"), QStringLiteral("/nowhere/storage.json") };
    std::optional<WalletFailure> failure;
    provider.connectAsync(paths, [&failure](WalletSession session) { failure = session.failure; });
    QTRY_COMPARE(failure, std::optional(WalletFailure::ReopenNeeded));
    // With the password too: the wallet module says only that one is open.
    QTemporaryFile storage;
    QVERIFY(storage.open());
    paths.storage = storage.fileName();
    paths.password = QStringLiteral("secret");
    core.openResult = 99;
    failure.reset();
    provider.connectAsync(paths, [&failure](WalletSession session) { failure = session.failure; });
    QTRY_COMPARE(failure, std::optional(WalletFailure::ReopenNeeded));
    QCOMPARE(core.openCalls, 1);
    QCOMPARE(core.syncCalls, 0);
    QCOMPARE(core.publicReadCalls, 0);
    QVERIFY(!provider.createAccount(true).ok());
}

namespace {
// A node that does as told, for the relay.
struct FakeNode : QTcpServer {
    // For each request in turn: 0 closes without an answer, -1 never answers, else the status.
    QList<int> statuses;
    QByteArray body = R"({"jsonrpc":"2.0","id":1,"result":7})";
    // Answers questions for blocks with the range it was asked for.
    bool hasBlocks = false;
    QList<QByteArray> asked;
    FakeNode()
    {
        listen(QHostAddress::LocalHost);
        QObject::connect(this, &QTcpServer::newConnection, this, [this] {
            QTcpSocket* const socket = nextPendingConnection();
            const auto got = std::make_shared<QByteArray>();
            QObject::connect(socket, &QTcpSocket::readyRead, this, [this, socket, got] {
                *got += socket->readAll();
                if (!got->endsWith('}'))
                    return;
                asked << *got;
                got->clear();
                const int status = statuses.isEmpty() ? 200 : statuses.takeFirst();
                const QJsonObject question = QJsonDocument::fromJson(asked.last().mid(asked.last().indexOf("\r\n\r\n") + 4)).object();
                QByteArray body = this->body;
                if (hasBlocks && question.value(QStringLiteral("method")).toString() == QStringLiteral("getBlockRange")) {
                    const QJsonArray range = question.value(QStringLiteral("params")).toArray();
                    body = "{\"jsonrpc\":\"2.0\",\"id\":" + QByteArray::number(question.value(QStringLiteral("id")).toInt())
                        + ",\"result\":[\"" + QByteArray::number(range.at(0).toInt()) + '-' + QByteArray::number(range.at(1).toInt()) + "\"]}";
                }
                if (status < 0)
                    return;
                if (status > 0)
                    socket->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nConnection: close\r\nContent-Length: "
                                  + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
    }
    QUrl address() const { return QUrl(QStringLiteral("http://127.0.0.1:%1/node").arg(serverPort())); }
};

// Status and body of one question to an address.
std::pair<int, QByteArray> question(const QString& address, const QByteArray& body, const QByteArray& method = "POST",
                                    const QByteArray& login = "Basic abc")
{
    QNetworkAccessManager network;
    QNetworkRequest request { QUrl(address) };
    request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
    if (!login.isEmpty())
        request.setRawHeader("Authorization", login);
    QNetworkReply* const reply = network.sendCustomRequest(request, method, body);
    QSignalSpy finished(reply, &QNetworkReply::finished);
    finished.wait(5000);
    const std::pair result { reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), reply->readAll() };
    delete reply;
    return result;
}

const QByteArray READ = R"({"jsonrpc":"2.0","id":1,"method":"getLastBlockId","params":[]})";
}

void LogosWalletProviderTest::relayAsksAgain()
{
    FakeNode node;
    node.statuses = { 0, 503, -1, 429, 200 };
    RestoreRelay relay(node.address());
    relay.firstPauseMilliseconds = 5;
    relay.silenceMilliseconds = 100;
    QVERIFY(relay.start());
    QCOMPARE(question(relay.address(), READ), std::pair(200, node.body));
    QCOMPARE(node.asked.size(), 5);
    QVERIFY(node.asked.last().startsWith("POST /node "));
    QVERIFY(node.asked.last().toLower().contains("authorization: basic abc"));
    QVERIFY(node.asked.last().endsWith(READ));

    // A name and password in the node's own address reach the node, and nobody else's do.
    FakeNode locked;
    QUrl withLogin = locked.address();
    withLogin.setUserInfo(QStringLiteral("me:p%40ss"));
    RestoreRelay guarded(withLogin);
    QVERIFY(guarded.start());
    QCOMPARE(question(guarded.address(), READ, "POST", {}).first, 200);
    QVERIFY(locked.asked.last().contains("Basic " + QByteArray("me:p@ss").toBase64()));
    QVERIFY(!guarded.address().contains(QStringLiteral("me")));

    // Not for ever: the wallet waits a minute.
    node.statuses = QList<int>(50, 503);
    relay.patienceMilliseconds = 60;
    QCOMPARE(question(relay.address(), READ).first, 504);
    // An answer that will stay the same isn't asked for twice.
    node.asked.clear();
    node.statuses = { 401 };
    relay.patienceMilliseconds = 5000;
    QCOMPARE(question(relay.address(), READ).first, 401);
    QCOMPARE(node.asked.size(), 1);
}

// A network that is gone for a while isn't noticed by the wallet as long as there are blocks.
void LogosWalletProviderTest::relayReadsAhead()
{
    FakeNode node;
    node.hasBlocks = true;
    node.body = R"({"jsonrpc":"2.0","id":1,"result":60})";
    RestoreRelay relay(node.address());
    relay.firstPauseMilliseconds = 5;
    relay.patienceMilliseconds = 300;
    QVERIFY(relay.start());
    const auto range = [](int id, int first, int last) {
        return QStringLiteral(R"({"jsonrpc":"2.0","id":%1,"method":"getBlockRange","params":[%2,%3]})").arg(id).arg(first).arg(last).toUtf8();
    };
    const auto blocks = [](int id, int first, int last) {
        return std::pair(200, QStringLiteral(R"({"jsonrpc":"2.0","id":%1,"result":["%2-%3"]})").arg(id).arg(first).arg(last).toUtf8());
    };
    QCOMPARE(question(relay.address(), READ).first, 200);
    QCOMPARE(question(relay.address(), range(5, 1, 7)), blocks(5, 1, 7));
    // Up to the last block there is, each once.
    QTRY_COMPARE(node.asked.size(), 1 + 9);
    QVERIFY(node.asked.last().contains("[57,60]") || node.asked.at(8).contains("[57,60]")
            || node.asked.at(7).contains("[57,60]") || node.asked.at(6).contains("[57,60]"));
    node.close();
    for (int first = 8, id = 6; first <= 60; first += 7, ++id)
        QCOMPARE(question(relay.address(), range(id, first, qMin(first + 6, 60))), blocks(id, first, qMin(first + 6, 60)));
    QCOMPARE(node.asked.size(), 1 + 9);

    // Blocks that are still on their way, after some tries.
    FakeNode slow;
    slow.hasBlocks = true;
    slow.body = node.body;
    RestoreRelay second(slow.address());
    second.firstPauseMilliseconds = 100;
    second.questionsAhead = 1;
    QVERIFY(second.start());
    QCOMPARE(question(second.address(), READ).first, 200);
    slow.statuses = { 200, 503, 0, 200 };
    QCOMPARE(question(second.address(), range(5, 1, 7)).first, 200);
    QCOMPARE(question(second.address(), range(6, 8, 14)), blocks(6, 8, 14));
    // Another range than the next one is asked for as it is.
    QCOMPARE(question(second.address(), range(7, 1, 20)), blocks(7, 1, 20));
    QCOMPARE(question(second.address(), range(8, 21, 40)), blocks(8, 21, 40));
    // A refusal reaches the wallet, and only so much is kept.
    second.mostAhead = second.largestAhead = 200;
    QCOMPARE(question(second.address(), range(9, 1, 2)).first, 200);
    QTest::qWait(50);
    slow.statuses = QList<int>(4, 400);
    QCOMPARE(question(second.address(), range(10, 3, 4)).first, 200);
    QTest::qWait(50);
    QCOMPARE(question(second.address(), range(11, 5, 6)).first, 400);
}

void LogosWalletProviderTest::relayPassesOnlyReads()
{
    FakeNode node;
    RestoreRelay relay(node.address());
    QVERIFY(relay.start());
    for (const char* method : { "sendTransaction", "submitSystemApproval", "getAccountBalance", "" })
        QCOMPARE(question(relay.address(), QByteArray(READ).replace("getLastBlockId", method)).first, 403);
    // More than one question at once isn't looked into.
    QCOMPARE(question(relay.address(), '[' + READ + ']').first, 403);
    QCOMPARE(question(relay.address(), READ, "PUT").first, 404);
    // Whoever doesn't know the path gets nothing, and it is another one each time.
    const QUrl address(relay.address());
    QCOMPARE(question(QStringLiteral("http://127.0.0.1:%1/").arg(address.port()), READ).first, 404);
    QCOMPARE(question(relay.address() + QLatin1Char('0'), READ).first, 404);
    QCOMPARE(address.path().size(), 15 + 32);
    QVERIFY(QUrl(RestoreRelay(node.address()).address()).path() != address.path());
    // Cut off while it is still being sent, so the answer itself may not arrive.
    QVERIFY(question(relay.address(), QByteArray(70000, ' ') + READ).first != 200);
    QCOMPARE(node.asked.size(), 0);
    // Only from this computer.
    for (const QHostAddress& own : QNetworkInterface::allAddresses()) {
        if (own.isLoopback() || own.protocol() != QAbstractSocket::IPv4Protocol)
            continue;
        QTcpSocket outside;
        outside.connectToHost(own, quint16(address.port()));
        QVERIFY(!outside.waitForConnected(500));
    }

    relay.largestAnswer = 1000;
    node.body = QByteArray(5000, 'x');
    QCOMPARE(question(relay.address(), READ).first, 502);

    relay.stop();
    QCOMPARE(question(relay.address(), READ).first, 0);
    // A second try of the same restore finds it where it was.
    node.body = "{}";
    QVERIFY(relay.start());
    QCOMPARE(relay.address(), address.toString());
    QCOMPARE(question(relay.address(), READ).first, 200);
}

// All from the published BIP-39 test vectors, or those with a mistake in them.
void LogosWalletProviderTest::checksRecoveryPhrase_data()
{
    QTest::addColumn<QString>("phrase");
    QTest::addColumn<QString>("problem");
    const QString none;
    QTest::newRow("12 words") << PHRASE << none;
    QTest::newRow("18 words") << QStringLiteral("legal winner thank year wave sausage worth useful legal winner thank year wave sausage worth useful legal will") << none;
    QTest::newRow("24 words") << QStringLiteral("zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo zoo vote") << none;
    QTest::newRow("capitals and lines") << PHRASE.toUpper().replace(QLatin1Char(' '), QStringLiteral(" \n")) << none;
    QTest::newRow("empty") << QString() << QStringLiteral("phrase_length");
    QTest::newRow("13 words") << PHRASE + QStringLiteral(" about") << QStringLiteral("phrase_length");
    QTest::newRow("27 words") << QStringLiteral("zoo ").repeated(27) << QStringLiteral("phrase_length");
    QTest::newRow("unknown word") << QString(PHRASE).replace(QStringLiteral("about"), QStringLiteral("abuot")) << QStringLiteral("phrase_word:12");
    QTest::newRow("beyond the last word") << QString(PHRASE).replace(QStringLiteral("about"), QStringLiteral("zzz")) << QStringLiteral("phrase_word:12");
    QTest::newRow("wrong last word") << QString(PHRASE).replace(QStringLiteral("about"), QStringLiteral("ability")) << QStringLiteral("phrase_checksum");
    QTest::newRow("two words swapped") << QStringLiteral("winner legal thank year wave sausage worth useful legal winner thank year wave sausage worth useful legal will") << QStringLiteral("phrase_checksum");
}

void LogosWalletProviderTest::checksRecoveryPhrase()
{
    QFETCH(QString, phrase);
    QTEST(recoveryPhraseProblem(phrase), "problem");
}

void LogosWalletProviderTest::wipesThePhrase()
{
    QString secret(PHRASE.constData(), PHRASE.size());
    const QString shared = secret;
    wipe(secret);
    QVERIFY(secret.isEmpty());
    QCOMPARE(shared, QString(PHRASE.size(), QChar(0)));
    QString builtIn = QStringLiteral("part of the program");
    wipe(builtIn);
    QVERIFY(builtIn.isEmpty());

    const QString gone(PHRASE.size(), QChar(0));
    // Found, refused by the wallet, and given up in the middle.
    for (const int result : { 0, 11 }) {
        RestoreCase test;
        test.modules.lez_core.lastSyncedBlock = 90;
        test.modules.lez_core.restores = { { result, 3 } };
        test.run();
        QCOMPARE(test.modules.lez_core.restoredPhrase, PHRASE);
        QTRY_COMPARE(test.modules.lez_core.sentPhrase, gone);
    }
    RestoreCase stopped;
    auto& core = stopped.modules.lez_core;
    core.restores = { { 0, 3 } };
    core.deferredMethod = QStringLiteral("restore_storage");
    bool answered = false;
    stopped.provider->restoreWalletAsync(stopped.paths, QStringLiteral("secret"), PHRASE,
                                         [&answered](WalletFailure) { answered = true; });
    QTRY_COMPARE(core.pendingReplies.size(), size_t(1));
    stopped.provider.reset();
    core.completePendingReplies();
    QVERIFY(!answered);
    QCOMPARE(core.sentPhrase, gone);
}

void LogosWalletProviderTest::restoreTellsItsProgress()
{
    RestoreCase test;
    auto& core = test.modules.lez_core;
    core.currentBlockHeight = 200;
    core.lastSyncedBlock = 200;
    core.restores = { { 0, 3 } };
    core.deferredMethod = QStringLiteral("restore_storage");
    WalletSyncProgress last;
    bool done = false;
    test.provider->restoreWalletAsync(test.paths, QStringLiteral("secret"), PHRASE,
        [&done](WalletFailure) { done = true; }, [&last](WalletSyncProgress now) { last = now; });
    QTRY_COMPARE(core.pendingReplies.size(), size_t(1));
    // Three blocks: with no spent note, with two, and one that is only half written.
    QByteArray records(4, 0);
    records += QByteArray("\x02\0\0\0", 4) + QByteArray(64, 'n') + QByteArray("\x01\0\0\0", 4) + QByteArray(8, 'n');
    QFile file(QFileInfo(test.paths.storage).path() + QStringLiteral("/storage.nullifiers"));
    QVERIFY(file.open(QIODevice::WriteOnly) && file.write(records) == records.size());
    file.close();
    QTRY_VERIFY(last.known);
    QCOMPARE(last.currentBlock, quint64(2));
    QCOMPARE(last.targetBlock, quint64(200));
    core.completePendingReplies();
    QTRY_VERIFY(done);
}

void LogosWalletProviderTest::restoreNeverReplacesWallet()
{
    RestoreCase stored;
    QVERIFY(stored.write(stored.paths.storage));
    QCOMPARE(stored.run(), WalletFailure::WalletExists);
    QCOMPARE(stored.modules.lez_core.createAsyncCalls, 0);

    RestoreCase open;
    open.modules.lez_core.sequencerAddress = QStringLiteral("http://node");
    QCOMPARE(open.run(), WalletFailure::WalletExists);
    QVERIFY(open.modules.lez_core.restoredDepths.empty());
}

// It came after the app had looked: from the command line, a backup or a second copy.
void LogosWalletProviderTest::createNeverReplacesWallet()
{
    RestoreCase stored;
    QVERIFY(stored.write(stored.paths.storage, "somebody's"));
    QCOMPARE(stored.provider->createWallet(stored.paths, QStringLiteral("secret")).failure, WalletFailure::WalletExists);
    QCOMPARE(stored.modules.lez_core.createAsyncCalls, 0);
    QFile file(stored.paths.storage);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArray("somebody's"));
    QVERIFY(!stored.unfinished());

    RestoreCase open;
    open.modules.lez_core.sequencerAddress = QStringLiteral("http://node");
    QCOMPARE(open.provider->createWallet(open.paths, QStringLiteral("secret")).failure, WalletFailure::WalletExists);
    QCOMPARE(open.modules.lez_core.createAsyncCalls, 0);

    // Another copy has begun a restore here, or a wallet of its own.
    RestoreCase busy;
    QVERIFY(QDir().mkpath(QFileInfo(busy.paths.storage).path()));
    QLockFile lock(restoreLockPath(busy.paths.storage));
    QVERIFY(lock.tryLock(0));
    QCOMPARE(busy.provider->createWallet(busy.paths, QStringLiteral("secret")).failure, WalletFailure::RestoreRunning);
    QCOMPARE(busy.modules.lez_core.createAsyncCalls, 0);
    lock.unlock();
    QVERIFY(busy.provider->createWallet(busy.paths, QStringLiteral("secret")).ok());
    QVERIFY(!busy.unfinished());
    // And once its phrase is confirmed nothing stays locked.
    QVERIFY(!lock.tryLock(0));
    QCOMPARE(busy.provider->confirmPhrase(busy.paths), WalletFailure::None);
    QVERIFY(lock.tryLock(0));
}

void LogosWalletProviderTest::walletWhosePhraseWasNeverShownIsNotOpened()
{
    RestoreCase test;
    test.modules.lez_core.mnemonic.clear();
    // The wallet module made it, and its answer never came.
    QTimer::singleShot(0, [&test] { test.write(test.paths.storage); });
    QCOMPARE(test.provider->createWallet(test.paths, QStringLiteral("secret")).failure, WalletFailure::RestartNeeded);
    test.modules.lez_core.sequencerAddress = QStringLiteral("http://node");
    LogosWalletProvider otherApp(&test.modules);
    QCOMPARE(walletFailureCode(otherApp.connect(test.paths).failure), QStringLiteral("restore_unfinished"));
    // After a restart a new one can be made, and the other is kept beside it.
    test.provider.reset();
    LogosModules modules;
    LogosWalletProvider later(&modules);
    QVERIFY(later.createWallet(test.paths, QStringLiteral("secret")).ok());
    QVERIFY(!test.unfinished());
    QCOMPARE(QFileInfo(test.paths.storage).dir().entryList({ QStringLiteral("storage.json.unfinished-*") }).size(), 1);

    // A refusal leaves nothing.
    RestoreCase refused;
    refused.modules.lez_core.mnemonic.clear();
    QCOMPARE(refused.provider->createWallet(refused.paths, QStringLiteral("secret")).failure, WalletFailure::CreateFailed);
    QVERIFY(!refused.unfinished());
}

// Basecamp ended, or was ended, with the phrase on the screen.
void LogosWalletProviderTest::walletWhosePhraseNobodyConfirmedSaysSo()
{
    RestoreCase test;
    QVERIFY(test.provider->createWallet(test.paths, QStringLiteral("secret")).ok());
    QVERIFY(test.write(test.paths.storage, "first"));
    const auto said = [](LogosWalletProvider& provider, WalletPaths paths, const QString& password = {}) {
        paths.password = password;
        const QString now = walletFailureCode(provider.connect(paths).failure);
        std::optional<WalletFailure> later;
        provider.connectAsync(paths, [&later](WalletSession session) { later = session.failure; });
        [&] { QTRY_VERIFY(later.has_value()); }();
        return later && walletFailureCode(*later) == now ? now : QStringLiteral("differs");
    };
    // While it is shown a second Basecamp neither opens, confirms nor replaces it.
    LogosModules otherModules;
    LogosWalletProvider other(&otherModules);
    QCOMPARE(said(other, test.paths), QStringLiteral("phrase_unconfirmed"));
    QCOMPARE(other.confirmPhrase(test.paths), WalletFailure::RestoreRunning);
    WalletPaths instead = test.paths;
    instead.replaceUnconfirmed = true;
    QCOMPARE(other.createWallet(instead, QStringLiteral("secret")).failure, WalletFailure::RestoreRunning);
    QCOMPARE(otherModules.lez_core.createAsyncCalls, 0);

    test.provider.reset();
    LogosModules modules;
    LogosWalletProvider next(&modules);
    QCOMPARE(said(next, test.paths), QStringLiteral("phrase_unconfirmed"));
    QCOMPARE(said(next, test.paths, QStringLiteral("secret")), QStringLiteral("phrase_unconfirmed"));
    QCOMPARE(modules.lez_core.openCalls, 0);
    // Only who was told so replaces it, and it is kept.
    QCOMPARE(next.createWallet(test.paths, QStringLiteral("secret")).failure, WalletFailure::WalletExists);
    const auto text = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    QCOMPARE(text(test.paths.storage), QByteArray("first"));
    QVERIFY(next.createWallet(instead, QStringLiteral("secret")).ok());
    const QDir folder = QFileInfo(test.paths.storage).dir();
    const QStringList kept = folder.entryList({ QStringLiteral("storage.json.unfinished-*") });
    QCOMPARE(kept.size(), 1);
    QCOMPARE(text(folder.filePath(kept.first())), QByteArray("first"));
    // The new one is asked about as well, until somebody has its phrase.
    QVERIFY(test.write(test.paths.storage));
    QCOMPARE(said(next, test.paths), QStringLiteral("phrase_unconfirmed"));
    QCOMPARE(next.confirmPhrase(test.paths), WalletFailure::None);
    QCOMPARE(said(next, test.paths), QString());

    // Whoever restores has the phrase.
    RestoreCase restored;
    QVERIFY(restored.write(unconfirmedPhrasePath(restored.paths.storage)));
    restored.modules.lez_core.lastSyncedBlock = 90;
    restored.modules.lez_core.restores = { { 0, 3 } };
    QCOMPARE(restored.run(), WalletFailure::ReopenNeeded);
    QVERIFY(!QFile::exists(unconfirmedPhrasePath(restored.paths.storage)));
}

// As on a full disk. Only saving writes the file of a new wallet.
void LogosWalletProviderTest::walletThatCannotBeSavedStaysUnfinished()
{
    RestoreCase test;
    test.modules.lez_core.saveResult = 1;
    const WalletCreation made = test.provider->createWallet(test.paths, QStringLiteral("secret"));
    QCOMPARE(made.failure, WalletFailure::SaveFailed);
    QCOMPARE(made.mnemonic, test.modules.lez_core.mnemonic);
    QVERIFY(test.unfinished());
    // Also after its phrase was confirmed, and no other copy makes one while it is open.
    QCOMPARE(test.provider->confirmPhrase(test.paths), WalletFailure::None);
    QVERIFY(test.unfinished());
    LogosModules otherModules;
    LogosWalletProvider other(&otherModules);
    QCOMPARE(other.createWallet(test.paths, QStringLiteral("secret")).failure, WalletFailure::RestoreRunning);
}

// Not even a mark can be written, as on a disk that was full before. Nothing is begun.
void LogosWalletProviderTest::unwritableFolderIsNoOtherCopy()
{
    if (geteuid() == 0)
        QSKIP("root writes everywhere");
    RestoreCase test;
    QVERIFY(test.write(test.paths.storage) && test.write(unconfirmedPhrasePath(test.paths.storage)));
    const QString folder = QFileInfo(test.paths.storage).path();
    QFile::setPermissions(folder, QFile::ReadOwner | QFile::ExeOwner);
    const auto back = qScopeGuard([&folder] { QFile::setPermissions(folder, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner); });
    QCOMPARE(test.provider->confirmPhrase(test.paths), WalletFailure::FolderUnwritable);
    test.paths.replaceUnconfirmed = true;
    QCOMPARE(test.provider->createWallet(test.paths, QStringLiteral("secret")).failure, WalletFailure::FolderUnwritable);
    QCOMPARE(test.modules.lez_core.createAsyncCalls, 0);
}

// The wallet module was lost or busy, which isn't a refusal.
void LogosWalletProviderTest::noAnswerWhileMakingAWalletIsNoRefusal()
{
    RestoreCase test;
    test.modules.lez_core.mnemonic.clear();
    test.modules.lez_core.silent = true;
    QCOMPARE(test.provider->createWallet(test.paths, QStringLiteral("secret")).failure, WalletFailure::RestartNeeded);
    QVERIFY(test.unfinished());
    LogosModules otherModules;
    LogosWalletProvider other(&otherModules);
    QCOMPARE(other.createWallet(test.paths, QStringLiteral("secret")).failure, WalletFailure::RestoreRunning);

    // After a real refusal nothing is open, also in the place of an unfinished one.
    RestoreCase refused;
    QVERIFY(refused.write(unfinishedRestorePath(refused.paths.storage)));
    refused.modules.lez_core.mnemonic.clear();
    QCOMPARE(refused.provider->createWallet(refused.paths, QStringLiteral("secret")).failure, WalletFailure::CreateFailed);
    QVERIFY(!refused.unfinished());
    QVERIFY(other.createWallet(refused.paths, QStringLiteral("secret")).ok());
}

void LogosWalletProviderTest::controllerAsksAboutAnUnconfirmedPhrase()
{
    RestoreCase test;
    const QString application = QStringLiteral("WalletPhraseTest");
    qputenv("LEE_WALLET_HOME_DIR", QFileInfo(test.paths.storage).path().toLocal8Bit());
    const auto reset = qScopeGuard([&application] {
        qunsetenv("LEE_WALLET_HOME_DIR");
        QSettings(QStringLiteral("Logos"), application).clear();
    });
    const QString note = unconfirmedPhrasePath(test.paths.storage);
    QVERIFY(test.write(test.paths.storage) && test.write(note));
    FakeWalletProvider provider;
    WalletController controller(provider, application);
    QCOMPARE(controller.state().syncError, QStringLiteral("phrase_unconfirmed"));
    QVERIFY(controller.state().walletExists);
    controller.start();
    QTest::qWait(20);
    QCOMPARE(provider.connectCalls, 0);
    controller.createDefaultWallet(QStringLiteral("secret"));
    QVERIFY(provider.lastPaths.replaceUnconfirmed);
    // Another copy is showing it: nothing is opened.
    provider.confirmResult = WalletFailure::RestoreRunning;
    QVERIFY(!controller.confirmPhrase());
    QCOMPARE(controller.state().syncError, QStringLiteral("restore_running"));
    provider.confirmResult = WalletFailure::None;
    QVERIFY(controller.confirmPhrase());
    QCOMPARE(provider.lastPaths.storage, test.paths.storage);
    controller.createDefaultWallet(QStringLiteral("secret"));
    QVERIFY(!provider.lastPaths.replaceUnconfirmed);

    // One that appears later, from another app.
    FakeWalletProvider later;
    later.connectResult.failure = WalletFailure::PhraseUnconfirmed;
    QVERIFY(QFile::remove(note));
    WalletController started(later, application);
    QVERIFY(started.state().syncError.isEmpty());
    started.open();
    QTRY_COMPARE(started.state().syncError, QStringLiteral("phrase_unconfirmed"));
    QCOMPARE(started.state().syncStatus, QStringLiteral("closed"));
    QVERIFY(started.state().walletExists);

    // It couldn't be saved: the phrase is shown, and why.
    FakeWalletProvider full;
    QVERIFY(QFile::remove(test.paths.storage));
    full.createWalletResult.mnemonic = QStringLiteral("one two three");
    full.createWalletResult.failure = WalletFailure::SaveFailed;
    WalletController unsaved(full, application);
    QCOMPARE(unsaved.createDefaultWallet(QStringLiteral("secret")), QStringLiteral("one two three"));
    QCOMPARE(unsaved.state().syncError, QStringLiteral("save_failed"));

    // Nothing was begun, and the page can say why.
    FakeWalletProvider unwritable;
    unwritable.createWalletResult = {};
    unwritable.createWalletResult.failure = WalletFailure::FolderUnwritable;
    WalletController stopped(unwritable, application);
    QVERIFY(stopped.createDefaultWallet(QStringLiteral("secret")).isEmpty());
    QCOMPARE(stopped.state().syncError, QStringLiteral("folder_unwritable"));

    // A wallet that was there when a restore was asked for is unlocked next.
    FakeWalletProvider there;
    WalletController restores(there, application);
    QVERIFY(!restores.state().walletExists);
    QVERIFY(restores.restoreWallet(QStringLiteral("secret"), PHRASE));
    there.pendingRestore(WalletFailure::WalletExists);
    QCOMPARE(restores.state().syncError, QStringLiteral("wallet_exists"));
    QVERIFY(restores.state().walletExists);
}

// A second copy that started before the search there broke off.
void LogosWalletProviderTest::unfinishedWalletIsNotOpened()
{
    RestoreCase test;
    QVERIFY(test.write(test.paths.storage));
    QVERIFY(test.write(unfinishedRestorePath(test.paths.storage)));
    for (const QString& password : { QString(), QStringLiteral("secret") }) {
        WalletPaths paths = test.paths;
        paths.password = password;
        QCOMPARE(walletFailureCode(test.provider->connect(paths).failure), QStringLiteral("restore_unfinished"));
        std::optional<WalletFailure> said;
        test.provider->connectAsync(paths, [&said](WalletSession session) { said = session.failure; });
        QTRY_VERIFY(said.has_value());
        QCOMPARE(walletFailureCode(*said), QStringLiteral("restore_unfinished"));
    }
    QCOMPARE(test.modules.lez_core.openCalls, 0);
}

void LogosWalletProviderTest::restoreThatCannotBeginLeavesNoTrace()
{
    RestoreCase test;
    QVERIFY(test.write(test.paths.config, R"({"sequencer":{"sequencer_addr":""}})"));
    QCOMPARE(test.run(), WalletFailure::CreateFailed);
    QVERIFY(!test.unfinished());
    LogosModules modules;
    LogosWalletProvider other(&modules);
    WalletFailure said = WalletFailure::None;
    other.restoreWalletAsync(test.paths, QStringLiteral("secret"), PHRASE, [&said](WalletFailure value) { said = value; });
    QTRY_COMPARE(said, WalletFailure::CreateFailed);
}

void LogosWalletProviderTest::restoreStartsAgain()
{
    RestoreCase test;
    auto& core = test.modules.lez_core;
    // Refused, then no answer at all, which looks like success but for the block, then found.
    core.restores = { { 17, 0 }, { 11, 0 }, { 0, 3 }, { 0, 3 } };
    QCOMPARE(test.run(), WalletFailure::InvalidPhrase);
    QVERIFY(test.unfinished());
    core.sequencerAddress = QStringLiteral("http://node");
    QCOMPARE(test.run(), WalletFailure::RestoreFailed);
    QCOMPARE(test.run(), WalletFailure::RestoreFailed);
    QVERIFY(test.unfinished());
    // The wallet left open has the first password.
    QCOMPARE(test.run(PHRASE, QStringLiteral("other")), WalletFailure::RestartNeeded);
    core.lastSyncedBlock = 90;
    QCOMPARE(test.run(), WalletFailure::ReopenNeeded);
    QCOMPARE(core.createAsyncCalls, 1);
    QVERIFY(!test.unfinished());

    // A new wallet can't be made while the one of a failed search is open, and the mark that says
    // it isn't whole stays.
    RestoreCase instead;
    auto& half = instead.modules.lez_core;
    half.restores = { { 11, 0 } };
    QCOMPARE(instead.run(), WalletFailure::RestoreFailed);
    half.sequencerAddress = QStringLiteral("http://node");
    QCOMPARE(instead.provider->createWallet(instead.paths, QStringLiteral("secret")).failure, WalletFailure::RestartNeeded);
    QCOMPARE(half.createAsyncCalls, 1);
    QVERIFY(instead.unfinished());
    // Another copy of the app, with a wallet module of its own, leaves it alone too.
    LogosModules otherModules;
    LogosWalletProvider other(&otherModules);
    QCOMPARE(other.createWallet(instead.paths, QStringLiteral("secret")).failure, WalletFailure::RestoreRunning);
    WalletFailure refused = WalletFailure::None;
    other.restoreWalletAsync(instead.paths, QStringLiteral("secret"), PHRASE, [&refused](WalletFailure value) { refused = value; });
    QTRY_COMPARE(refused, WalletFailure::RestoreRunning);
    QCOMPARE(otherModules.lez_core.createAsyncCalls, 0);
    // No answer doesn't mean that no wallet is open.
    RestoreCase busy;
    busy.modules.lez_core.silent = true;
    QCOMPARE(busy.run(), WalletFailure::RestoreRunning);
    QVERIFY(!busy.unfinished());
    QCOMPARE(busy.modules.lez_core.createAsyncCalls, 0);
    // After a new start it can be made, and then the mark goes.
    instead.provider.reset();
    QVERIFY(instead.write(instead.paths.storage));
    QVERIFY(other.createWallet(instead.paths, QStringLiteral("secret")).ok());
    QVERIFY(!instead.unfinished());
    QCOMPARE(QFileInfo(instead.paths.storage).dir().entryList({ QStringLiteral("storage.json.unfinished-*") }).size(), 1);

    // After a new start what the last try left is kept beside the new wallet.
    RestoreCase later;
    later.modules.lez_core.lastSyncedBlock = 90;
    later.modules.lez_core.restores = { { 0, 3 } };
    QVERIFY(later.write(later.paths.storage));
    QVERIFY(later.write(unfinishedRestorePath(later.paths.storage)));
    QCOMPARE(later.run(), WalletFailure::ReopenNeeded);
    QCOMPARE(QFileInfo(later.paths.storage).dir().entryList({ QStringLiteral("storage.json.unfinished-*") }).size(), 1);
    QVERIFY(!later.unfinished());
}

void LogosWalletProviderTest::limitsBlocksPerRequest()
{
    const auto blocks = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly)
            ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
    };
    RestoreCase test;
    QVERIFY(test.provider->createWallet(test.paths, QStringLiteral("secret")).ok());
    const QJsonObject written = blocks(test.paths.config);
    QCOMPARE(written.value(QStringLiteral("seq_block_poll_max_amount")).toInt(), 7);
    QVERIFY(written.value(QStringLiteral("sequencer")).toObject().contains(QStringLiteral("sequencer_addr")));

    // The command line wallet and other apps use these settings too.
    const QByteArray own = R"({"sequencer":{"sequencer_addr":"http://mine"},"seq_block_poll_max_amount":100,"extra":1})";
    RestoreCase existing;
    QVERIFY(existing.write(existing.paths.storage) && existing.write(existing.paths.config, own));
    existing.provider->connect(existing.paths);
    QCOMPARE(QJsonDocument(blocks(existing.paths.config)), QJsonDocument::fromJson(own));

    // A restore that is refused halfway has to start over, so there the number goes down.
    RestoreCase restored;
    QVERIFY(restored.write(restored.paths.config, own));
    restored.modules.lez_core.lastSyncedBlock = 90;
    restored.modules.lez_core.restores = { { 0, 1 } };
    QCOMPARE(restored.run(), WalletFailure::ReopenNeeded);
    const QJsonObject lowered = blocks(restored.paths.config);
    QCOMPARE(lowered.value(QStringLiteral("seq_block_poll_max_amount")).toInt(), 7);
    QCOMPARE(lowered.value(QStringLiteral("extra")).toInt(), 1);
    // Settings of another app, without the number: the wallet then takes its own, which is 100.
    RestoreCase silent;
    const QByteArray without = R"({"sequencer":{"sequencer_addr":"http://mine"}})";
    QVERIFY(silent.write(silent.paths.config, without));
    silent.modules.lez_core.lastSyncedBlock = 90;
    silent.modules.lez_core.restores = { { 0, 1 } };
    QCOMPARE(silent.run(), WalletFailure::ReopenNeeded);
    QCOMPARE(blocks(silent.paths.config).value(QStringLiteral("seq_block_poll_max_amount")).toInt(), 7);
    QCOMPARE(lowered.value(QStringLiteral("sequencer")).toObject().value(QStringLiteral("sequencer_addr")).toString(),
             QStringLiteral("http://mine"));
}

void LogosWalletProviderTest::controllerRestoresWallet()
{
    const QString settingsApplication = QStringLiteral("WalletRestoreTest");
    QSettings settings(QStringLiteral("Logos"), settingsApplication);
    settings.clear();
    FakeWalletProvider provider;
    provider.deferAsync = true;
    WalletController controller(provider, settingsApplication);
    QVERIFY(!controller.restoreWallet({}, PHRASE));
    QVERIFY(!controller.restoreWallet(QStringLiteral("secret"), QStringLiteral("made up words")));
    QCOMPARE(controller.state().syncError, QStringLiteral("phrase_length"));
    QVERIFY(provider.restoredPhrase.isEmpty());
    QVERIFY(controller.restoreWallet(QStringLiteral("secret"), PHRASE));
    QCOMPARE(controller.state().syncStatus, QStringLiteral("restoring"));
    // Neither a second one nor an opening gets in between.
    QVERIFY(!controller.restoreWallet(QStringLiteral("secret"), PHRASE));
    QVERIFY(!controller.open());
    provider.pendingRestore(WalletFailure::RestoreFailed);
    QCOMPARE(controller.state().syncStatus, QStringLiteral("closed"));
    QCOMPARE(controller.state().syncError, QStringLiteral("restore_failed"));
    QVERIFY(!controller.state().isWalletOpen);

    QVERIFY(controller.restoreWallet(QStringLiteral("secret"), PHRASE));
    QVERIFY(controller.state().syncError.isEmpty());
    provider.pendingRestore(WalletFailure::None);
    QVERIFY(controller.state().isWalletOpen);
    QCOMPARE(controller.state().syncStatus, QStringLiteral("syncing"));
    provider.finishSnapshot();
    QCOMPARE(controller.state().syncStatus, QStringLiteral("ready"));
    controller.disconnect();

    // Found, and not open: there is a wallet, and what to do is said.
    QVERIFY(controller.restoreWallet(QStringLiteral("secret"), PHRASE));
    QVERIFY(!controller.restoreWallet({}, PHRASE));
    provider.pendingRestore(WalletFailure::ReopenNeeded);
    QCOMPARE(controller.state().syncStatus, QStringLiteral("closed"));
    QCOMPARE(controller.state().syncError, QStringLiteral("reopen_needed"));
    // Only the deeper search goes on from here, and another phrase doesn't end that.
    QVERIFY(!controller.restoreWallet(QStringLiteral("secret"), PHRASE));
    QVERIFY(controller.restoreWallet({}, PHRASE));
    provider.pendingRestore(WalletFailure::OtherPhrase);
    QCOMPARE(controller.state().syncError, QStringLiteral("other_phrase"));
    QVERIFY(controller.state().walletExists);
    QVERIFY(controller.restoreWallet({}, PHRASE));
    provider.depth = 10;
    provider.pendingRestore(WalletFailure::ReopenNeeded);
    QCOMPARE(controller.state().syncError, QStringLiteral("reopen_needed:10"));

    QVERIFY(controller.state().walletExists);
    QVERIFY(!controller.state().isWalletOpen);
    QVERIFY(!controller.state().canSubmit());
    settings.clear();
}

void LogosWalletProviderTest::controllerKeepsToTheWalletThatIsThere()
{
    const QString settingsApplication = QStringLiteral("WalletThereTest");
    QSettings settings(QStringLiteral("Logos"), settingsApplication);
    settings.clear();
    FakeWalletProvider provider;
    provider.createWalletResult.failure = WalletFailure::WalletExists;
    WalletController controller(provider, settingsApplication);
    QVERIFY(controller.createDefaultWallet(QStringLiteral("secret")).isEmpty());
    QVERIFY(controller.state().walletExists);
    QCOMPARE(controller.state().syncError, QStringLiteral("wallet_exists"));

    provider.connectResult.failure = WalletFailure::Unfinished;
    QVERIFY(controller.open(QStringLiteral("secret"), true));
    QVERIFY(!controller.state().walletExists);
    QVERIFY(!controller.state().isWalletOpen);
    QCOMPARE(controller.state().syncStatus, QStringLiteral("closed"));
    QCOMPARE(controller.state().syncError, QStringLiteral("restore_unfinished"));
    settings.clear();
}

void LogosWalletProviderTest::cancelsWalletCreationOnDestruction_data()
{
    QTest::addColumn<bool>("lateReply");
    QTest::newRow("queued-reply") << false;
    QTest::newRow("reply-after-return") << true;
}

void LogosWalletProviderTest::cancelsWalletCreationOnDestruction()
{
    QFETCH(bool, lateReply);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    LogosModules modules;
    if (lateReply)
        modules.lez_core.deferredMethod = QStringLiteral("create_new");
    auto provider = std::make_unique<LogosWalletProvider>(&modules);
    QTimer::singleShot(0, [&provider] { provider.reset(); });
    const WalletCreation creation = provider->createWallet({
        directory.filePath(QStringLiteral("config.json")),
        directory.filePath(QStringLiteral("storage.json")),
    }, QStringLiteral("secret"));
    QVERIFY(!provider);
    QCOMPARE(creation.failure, WalletFailure::WalletUnavailable);
    QVERIFY(creation.mnemonic.isEmpty());
    QCOMPARE(modules.lez_core.saveCalls, 0);
    // The SDK can deliver its reply after the canceled call has returned.
    QTest::qWait(1);
    if (lateReply) {
        QCOMPARE(modules.lez_core.pendingReplies.size(), size_t(1));
        modules.lez_core.completePendingReplies();
    }
}

void LogosWalletProviderTest::cancelsControllerCreationOnDestruction()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    LogosModules modules;
    LogosWalletProvider provider(&modules);
    auto controller = std::make_unique<WalletController>(
        provider, QStringLiteral("WalletCreationTeardownTest"));
    QTimer::singleShot(0, [&controller] { controller.reset(); });
    const QString mnemonic = controller->createWallet(
        directory.filePath(QStringLiteral("config.json")),
        directory.filePath(QStringLiteral("storage.json")),
        QStringLiteral("secret"));
    QVERIFY(!controller);
    QVERIFY(mnemonic.isEmpty());
    QCOMPARE(modules.lez_core.createAsyncCalls, 1);
    // Once before, to see whether a wallet is open. Never for the new one.
    QCOMPARE(modules.lez_core.listCalls, 1);
}

void LogosWalletProviderTest::cancelsCapabilityRetryOnDestruction()
{
    LogosModules modules;
    modules.lez_core.versionFailuresRemaining = 1;
    bool completed = false;
    auto provider = std::make_unique<LogosWalletProvider>(&modules);
    provider->connectAsync({}, [&completed](WalletSession) { completed = true; });
    QCOMPARE(modules.lez_core.versionCalls, 1);
    provider.reset();
    QTest::qWait(100);
    QCOMPARE(modules.lez_core.versionCalls, 1);
    QVERIFY(!completed);
}

void LogosWalletProviderTest::cancelsPendingReplyOnDestruction_data()
{
    QTest::addColumn<QString>("method");
    QTest::addColumn<int>("occurrence");
    QTest::addColumn<bool>("isPublic");
    QTest::addColumn<bool>("validPublicRead");
    QTest::addColumn<bool>("sharedSession");
    for (const QString& method : { QStringLiteral("version"),
                                  QStringLiteral("get_sequencer_addr"),
                                  QStringLiteral("list_accounts"),
                                  QStringLiteral("open"),
                                  QStringLiteral("get_current_block_height"),
                                  QStringLiteral("sync_to_block"),
                                  QStringLiteral("get_last_synced_block"),
                                  QStringLiteral("save") }) {
        QTest::newRow(qPrintable(method)) << method << 1 << true << true << false;
    }
    QTest::newRow("snapshot-address") << QStringLiteral("get_sequencer_addr")
                                      << 2 << true << true << false;
    QTest::newRow("second-sync-chunk") << QStringLiteral("sync_to_block")
                                      << 2 << true << true << false;
    QTest::newRow("snapshot-last-synced") << QStringLiteral("get_last_synced_block")
                                         << 2 << true << true << false;
    QTest::newRow("snapshot-accounts") << QStringLiteral("list_accounts")
                                       << 2 << true << true << false;
    QTest::newRow("public-account") << QStringLiteral("get_account_public")
                                   << 1 << true << true << true;
    QTest::newRow("public-account-fallback") << QStringLiteral("get_account_public")
                                            << 1 << true << false << true;
    QTest::newRow("public-balance-fallback") << QStringLiteral("get_balance")
                                            << 1 << true << false << true;
    QTest::newRow("private-balance") << QStringLiteral("get_balance")
                                    << 1 << false << false << true;
}

void LogosWalletProviderTest::cancelsPendingReplyOnDestruction()
{
    QFETCH(QString, method);
    QFETCH(int, occurrence);
    QFETCH(bool, isPublic);
    QFETCH(bool, validPublicRead);
    QFETCH(bool, sharedSession);
    QTemporaryDir directory;
    QFile storage(directory.filePath(QStringLiteral("storage.json")));
    QVERIFY(storage.open(QIODevice::WriteOnly));
    storage.close();
    LogosModules modules;
    modules.lez_core.currentBlockHeight = 1024;
    modules.lez_core.deferredMethod = method;
    modules.lez_core.deferredOccurrence = occurrence;
    if (sharedSession) {
        modules.lez_core.sequencerAddress = QStringLiteral("http://sequencer");
        modules.lez_core.accounts = { accountEntry(ACCOUNT_A, isPublic) };
        if (validPublicRead)
            modules.lez_core.publicAccounts.insert(ACCOUNT_A, publicAccountJson());
        modules.lez_core.balances.insert(ACCOUNT_A, QStringLiteral("1"));
    }
    bool completed = false;
    auto retained = std::make_shared<int>(0);
    const std::weak_ptr<int> weak = retained;
    auto retainedProgress = std::make_shared<int>(0);
    const std::weak_ptr<int> weakProgress = retainedProgress;
    auto provider = std::make_unique<LogosWalletProvider>(&modules);
    provider->connectAsync({ {}, storage.fileName(), {} },
                           [&completed, retained = std::move(retained)](WalletSession) {
        completed = true;
    }, [retainedProgress = std::move(retainedProgress)](WalletSyncProgress) {});
    QCOMPARE(modules.lez_core.pendingReplies.size(), size_t(1));
    QVERIFY(!completed);
    provider.reset();
    modules.lez_core.completePendingReplies();
    QVERIFY(!completed);
    QVERIFY(weak.expired());
    QVERIFY(weakProgress.expired());
    QVERIFY(modules.lez_core.pendingReplies.empty());
}

void LogosWalletProviderTest::cancelsQueuedCompletionOnDestruction_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("missing-module") << 0;
    QTest::newRow("disconnected-snapshot") << 1;
    QTest::newRow("cached-snapshot") << 2;
}

void LogosWalletProviderTest::cancelsQueuedCompletionOnDestruction()
{
    QFETCH(int, mode);
    LogosModules modules;
    modules.lez_core.sequencerAddress = QStringLiteral("http://sequencer");
    auto provider = std::make_unique<LogosWalletProvider>(mode == 0 ? nullptr : &modules);
    bool completed = false;
    if (mode == 0) {
        provider->connectAsync({}, [&completed](WalletSession) { completed = true; });
    } else {
        if (mode == 2)
            QVERIFY(provider->connect({}).ok());
        provider->snapshotAsync(false, [&completed](WalletSnapshot) { completed = true; });
    }
    provider.reset();
    QTest::qWait(1);
    QVERIFY(!completed);
}

void LogosWalletProviderTest::releasesCompletedSnapshotCallback_data()
{
    QTest::addColumn<bool>("withAccounts");
    QTest::addColumn<int>("saveResult");
    QTest::newRow("empty") << false << 0;
    QTest::newRow("public-and-private") << true << 0;
    QTest::newRow("save-failure") << true << 1;
}

void LogosWalletProviderTest::releasesCompletedSnapshotCallback()
{
    QFETCH(bool, withAccounts);
    QFETCH(int, saveResult);
    LogosModules modules;
    modules.lez_core.sequencerAddress = QStringLiteral("http://sequencer");
    if (withAccounts) {
        modules.lez_core.accounts = { accountEntry(ACCOUNT_A, true), accountEntry(ACCOUNT_B, false) };
        modules.lez_core.publicAccounts.insert(ACCOUNT_A, publicAccountJson());
        modules.lez_core.balances.insert(ACCOUNT_B, QStringLiteral("2"));
    }
    LogosWalletProvider provider(&modules);
    QVERIFY(provider.connect({}).ok());
    modules.lez_core.saveResult = saveResult;
    for (int attempt = 0; attempt < 3; ++attempt) {
        auto retained = std::make_shared<int>(0);
        const std::weak_ptr<int> weak = retained;
        bool completed = false;
        provider.snapshotAsync(true, [&completed, saveResult,
                                      retained = std::move(retained)](WalletSnapshot snapshot) {
            QCOMPARE(snapshot.failure, saveResult == 0 ? WalletFailure::None : WalletFailure::SaveFailed);
            completed = true;
        });
        QVERIFY(completed);
        QVERIFY(weak.expired());
    }
}

void LogosWalletProviderTest::validatesCompletePublicAccountPayloads()
{
    LogosModules modules;
    modules.lez_core.publicAccounts.insert(ACCOUNT_A, publicAccountJson());
    LogosWalletProvider provider(&modules);

    const WalletAccountRead valid = provider.readPublicAccount(ACCOUNT_A);
    QVERIFY(valid.ok());
    QCOMPARE(valid.accountId, ACCOUNT_A);
    QCOMPARE(valid.balanceHex, QStringLiteral("01000000000000000000000000000000"));

    modules.lez_core.publicAccounts[ACCOUNT_A] = publicAccountJson(PROGRAM_ID.toUpper());
    QVERIFY(!provider.readPublicAccount(ACCOUNT_A).ok());
    modules.lez_core.publicAccounts[ACCOUNT_A] = publicAccountJson(
        PROGRAM_ID, QStringLiteral("01"));
    QVERIFY(!provider.readPublicAccount(ACCOUNT_A).ok());
    modules.lez_core.publicAccounts[ACCOUNT_A] = publicAccountJson(
        PROGRAM_ID, QStringLiteral("01000000000000000000000000000000"),
        QStringLiteral("0"), QStringLiteral("abc"));
    QVERIFY(!provider.readPublicAccount(ACCOUNT_A).ok());
    // The pre-actor shape (an owner and a hex balance) is not an account.
    modules.lez_core.publicAccounts[ACCOUNT_A] = QString::fromUtf8(QJsonDocument(QJsonObject {
        { QStringLiteral("program_owner"), PROGRAM_ID },
        { QStringLiteral("balance"), QStringLiteral("01000000000000000000000000000000") },
        { QStringLiteral("nonce"), QString(32, QLatin1Char('0')) },
        { QStringLiteral("data"), QString() },
    }).toJson(QJsonDocument::Compact));
    QVERIFY(!provider.readPublicAccount(ACCOUNT_A).ok());
    modules.lez_core.publicAccounts[ACCOUNT_A] = QStringLiteral("[]");
    QVERIFY(!provider.readPublicAccount(ACCOUNT_A).ok());
    QVERIFY(!provider.readPublicAccount(QStringLiteral("invalid")).ok());
}

void LogosWalletProviderTest::fallsBackToBalanceWhenPublicReadFails()
{
    LogosModules modules;
    modules.lez_core.sequencerAddress = QStringLiteral("http://sequencer");
    modules.lez_core.accounts = { accountEntry(ACCOUNT_A, true) };
    modules.lez_core.balances.insert(ACCOUNT_A, QStringLiteral("42"));

    LogosWalletProvider provider(&modules);
    const WalletSession session = provider.connect({});

    QVERIFY(session.ok());
    QCOMPARE(session.snapshot.accounts.size(), 1);
    QCOMPARE(session.snapshot.accounts.at(0).balance, QStringLiteral("42"));
    QCOMPARE(session.snapshot.publicAccountReads.size(), 1);
    QVERIFY(!session.snapshot.publicAccountReads.at(0).ok());
}

void LogosWalletProviderTest::createsAndPersistsAccounts()
{
    LogosModules modules;
    modules.lez_core.sequencerAddress = QStringLiteral("http://sequencer");
    modules.lez_core.publicAccountId = ACCOUNT_A;
    modules.lez_core.accounts = { accountEntry(ACCOUNT_A, true) };
    modules.lez_core.publicAccounts.insert(ACCOUNT_A, publicAccountJson());
    LogosWalletProvider provider(&modules);
    QVERIFY(provider.connect({}).ok());

    const int savesBeforeCreate = modules.lez_core.saveCalls;
    const WalletAccountCreation creation = provider.createAccount(true);
    QVERIFY(creation.ok());
    QCOMPARE(creation.accountId, ACCOUNT_A);
    QVERIFY(creation.publicAccount.ok());
    QCOMPARE(creation.snapshot.accounts.size(), 1);
    QVERIFY(modules.lez_core.saveCalls > savesBeforeCreate);

    modules.lez_core.saveResult = 1;
    QCOMPARE(provider.createAccount(true).failure, WalletFailure::SaveFailed);
}

void LogosWalletProviderTest::preservesCreatedAccountWhenPublicReadFails()
{
    LogosModules modules;
    modules.lez_core.sequencerAddress = QStringLiteral("http://sequencer");
    modules.lez_core.publicAccountId = ACCOUNT_A;
    modules.lez_core.accounts = { accountEntry(ACCOUNT_A, true) };
    modules.lez_core.balances.insert(ACCOUNT_A, QStringLiteral("7"));
    LogosWalletProvider provider(&modules);
    QVERIFY(provider.connect({}).ok());

    const WalletAccountCreation creation = provider.createAccount(true);

    QVERIFY(creation.ok());
    QCOMPARE(creation.accountId, ACCOUNT_A);
    QVERIFY(!creation.publicAccount.ok());
    QCOMPARE(creation.snapshot.accounts.size(), 1);
    QCOMPARE(creation.snapshot.accounts.at(0).balance, QStringLiteral("7"));
}

void LogosWalletProviderTest::preservesCreatedAccountWhenSnapshotRefreshFails()
{
    LogosModules modules;
    modules.lez_core.sequencerAddress = QStringLiteral("http://sequencer");
    modules.lez_core.publicAccountId = ACCOUNT_A;
    modules.lez_core.publicAccounts.insert(ACCOUNT_A, publicAccountJson());
    LogosWalletProvider provider(&modules);
    QVERIFY(provider.connect({}).ok());

    modules.lez_core.currentBlockHeight = 1;
    modules.lez_core.syncResult = 1;
    const WalletAccountCreation creation = provider.createAccount(true);

    QVERIFY(creation.ok());
    QCOMPARE(creation.accountId, ACCOUNT_A);
    QCOMPARE(creation.snapshot.failure, WalletFailure::ReadFailed);
}

void LogosWalletProviderTest::exposesStableAccountModelRoles()
{
    WalletAccountModel model;
    QSignalSpy countChanged(&model, &WalletAccountModel::countChanged);
    model.replaceAccounts({
        { ACCOUNT_A, QStringLiteral("10"), true },
        { ACCOUNT_B, QStringLiteral("20"), false },
    });

    QCOMPARE(model.count(), 2);
    QCOMPARE(countChanged.count(), 1);
    QCOMPARE(model.roleNames().value(WalletAccountModel::NameRole), QByteArray("name"));
    QCOMPARE(model.data(model.index(0), WalletAccountModel::NameRole).toString(),
             QStringLiteral("Account 1"));
    QCOMPARE(model.data(model.index(1), WalletAccountModel::AddressRole).toString(), ACCOUNT_B);
    QCOMPARE(model.data(model.index(1), WalletAccountModel::BalanceRole).toString(),
             QStringLiteral("20"));
    QVERIFY(!model.data(model.index(1), WalletAccountModel::IsPublicRole).toBool());
}

void LogosWalletProviderTest::fakeProviderImplementsConsumerContract()
{
    FakeWalletProvider provider;
    provider.snapshotResult.accounts = { { ACCOUNT_A, QStringLiteral("5"), true } };

    QCOMPARE(provider.snapshot(true).accounts.size(), 1);
    QVERIFY(provider.lastForceRefresh);
    QCOMPARE(provider.readPublicAccount(ACCOUNT_B).accountId, ACCOUNT_B);
    QCOMPARE(provider.readCalls, 1);
    provider.disconnect();
    QCOMPARE(provider.disconnectCalls, 1);
}

void LogosWalletProviderTest::controllerOwnsUiWalletFlow()
{
    const QString settingsApplication = QStringLiteral("WalletControllerTest");
    QSettings settings(QStringLiteral("Logos"), settingsApplication);
    settings.clear();

    // walletExists checks the default storage, so don't depend on the host's wallet.
    QTemporaryDir walletHome;
    QVERIFY(walletHome.isValid());
    QFile storage(walletHome.filePath(QStringLiteral("storage.json")));
    QVERIFY(storage.open(QIODevice::WriteOnly));
    storage.close();
    const QByteArray previousHome = qgetenv("LEE_WALLET_HOME_DIR");
    const bool hadPreviousHome = qEnvironmentVariableIsSet("LEE_WALLET_HOME_DIR");
    qputenv("LEE_WALLET_HOME_DIR", walletHome.path().toLocal8Bit());
    const auto restoreHome = qScopeGuard([&]() {
        if (hadPreviousHome)
            qputenv("LEE_WALLET_HOME_DIR", previousHome);
        else
            qunsetenv("LEE_WALLET_HOME_DIR");
    });

    FakeWalletProvider provider;
    provider.connectResult.snapshot.accounts = {
        { ACCOUNT_A, QStringLiteral("5"), true },
    };
    provider.connectResult.snapshot.lastSyncedBlock = 7;
    provider.connectResult.snapshot.currentBlockHeight = 8;

    WalletController controller(provider, settingsApplication);
    QSignalSpy stateChanged(&controller, &WalletController::stateChanged);

    QVERIFY(controller.open());
    QCOMPARE(provider.connectCalls, 1);
    QVERIFY(controller.state().isWalletOpen);
    QVERIFY(controller.state().walletExists);
    QCOMPARE(controller.state().lastSyncedBlock, 7);
    QCOMPARE(controller.state().currentBlockHeight, 8);
    QCOMPARE(controller.accountModel()->count(), 1);

    provider.snapshotResult.accounts = {
        { ACCOUNT_A, QStringLiteral("9"), true },
    };
    controller.refresh();
    QVERIFY(provider.lastForceRefresh);
    QCOMPARE(controller.balance(ACCOUNT_A, true), QStringLiteral("9"));

    provider.createAccountResult.accountId = ACCOUNT_B;
    provider.createAccountResult.snapshot.accounts = {
        { ACCOUNT_A, QStringLiteral("9"), true },
        { ACCOUNT_B, QStringLiteral("3"), false },
    };
    QCOMPARE(controller.createAccount(false), ACCOUNT_B);
    QVERIFY(!provider.lastAccountWasPublic);
    QCOMPARE(controller.accountModel()->count(), 2);

    controller.disconnect();
    QCOMPARE(provider.disconnectCalls, 1);
    QVERIFY(!controller.state().isWalletOpen);
    QCOMPARE(controller.accountModel()->count(), 0);
    QVERIFY(stateChanged.count() >= 4);

    settings.clear();
}

void LogosWalletProviderTest::controllerLeavesEncryptedWalletLockedOnStartup()
{
    const QString application = QStringLiteral("WalletPasswordStartupTest");
    QSettings settings(QStringLiteral("Logos"), application);
    settings.clear();
    FakeWalletProvider provider;
    provider.connectResult.failure = WalletFailure::WrongPassword;
    WalletController controller(provider, application);
    controller.start();
    QTRY_COMPARE(provider.connectCalls, 1);
    QCOMPARE(controller.state().syncStatus, QStringLiteral("closed"));
    QVERIFY(controller.state().walletExists);
    QVERIFY(controller.state().syncError.isEmpty());

    QVERIFY(controller.open(QStringLiteral("incorrect")));
    QCOMPARE(controller.state().syncStatus, QStringLiteral("closed"));
    QCOMPARE(controller.state().syncError, QStringLiteral("wrong_password"));
    QVERIFY(controller.state().walletExists);
    QVERIFY(!controller.state().isWalletOpen);
    QVERIFY(!controller.state().initialSync);

    provider.connectResult.failure = WalletFailure::None;
    QVERIFY(controller.open(QStringLiteral("correct")));
    QCOMPARE(controller.state().syncStatus, QStringLiteral("ready"));
    QVERIFY(controller.state().syncError.isEmpty());
    QVERIFY(controller.state().isWalletOpen);
    settings.clear();
}

void LogosWalletProviderTest::controllerPreservesWalletPathsForWalletLifecycle()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString config = directory.filePath(QStringLiteral("wallet.json"));
    const QString storage = directory.filePath(QStringLiteral("storage.json"));
    const QString application = QStringLiteral("WalletPathsTest");
    QSettings settings(QStringLiteral("Logos"), application);
    settings.clear();
    FakeWalletProvider provider;
    provider.createWalletResult.mnemonic = QStringLiteral("test mnemonic");
    WalletController controller(provider, application);

    QCOMPARE(controller.createWallet(QUrl::fromLocalFile(config).toString(),
                                     QUrl::fromLocalFile(storage).toString(), {}),
             QStringLiteral("test mnemonic"));
    QCOMPARE(provider.lastPaths.config, config);
    QCOMPARE(provider.lastPaths.storage, storage);

    controller.disconnect();
    QVERIFY(controller.open());
    QCOMPARE(provider.lastPaths.config, config);
    QCOMPARE(provider.lastPaths.storage, storage);
    settings.clear();
}

void LogosWalletProviderTest::controllerRejectsDuplicateOpenWhileStarting()
{
    const QString settingsApplication = QStringLiteral("WalletDuplicateOpenTest");
    QSettings settings(QStringLiteral("Logos"), settingsApplication);
    settings.clear();

    FakeWalletProvider provider;
    provider.deferAsync = true;
    WalletController controller(provider, settingsApplication);

    QVERIFY(controller.open());
    QCOMPARE(provider.connectCalls, 1);
    QCOMPARE(controller.state().syncStatus, QStringLiteral("opening"));
    QVERIFY(!controller.open());
    QCOMPARE(provider.connectCalls, 1);

    provider.finishConnect();
    QTRY_COMPARE_WITH_TIMEOUT(controller.state().syncStatus,
                              QStringLiteral("ready"), 1000);
    QVERIFY(controller.state().canSubmit());
    QVERIFY(!controller.open());
    QCOMPARE(provider.connectCalls, 1);

    settings.clear();
}

void LogosWalletProviderTest::controllerCanRetryAfterOpenFailure()
{
    const QString settingsApplication = QStringLiteral("WalletRetryOpenTest");
    QSettings settings(QStringLiteral("Logos"), settingsApplication);
    settings.clear();

    FakeWalletProvider provider;
    provider.connectResult.failure = WalletFailure::CapabilityUnavailable;
    WalletController controller(provider, settingsApplication);

    QVERIFY(controller.open());
    QCOMPARE(controller.state().syncStatus, QStringLiteral("error"));
    QCOMPARE(controller.state().syncError, QStringLiteral("capability_unavailable"));

    provider.connectResult = {};
    provider.connectResult.snapshot.accounts = {
        { ACCOUNT_A, QStringLiteral("5"), true },
    };
    QVERIFY(controller.open());
    QVERIFY(controller.state().isWalletOpen);
    QCOMPARE(provider.connectCalls, 2);

    settings.clear();
}

void LogosWalletProviderTest::controllerPollsSnapshotsAndRetriesAfterFailure()
{
    const QString settingsApplication = QStringLiteral("WalletSnapshotPollingTest");
    QSettings settings(QStringLiteral("Logos"), settingsApplication);
    settings.clear();

    FakeWalletProvider provider;
    provider.deferAsync = true;
    provider.connectResult.snapshot.accounts = {
        { ACCOUNT_A, QStringLiteral("5"), true },
    };
    provider.connectResult.snapshot.lastSyncedBlock = 7;
    provider.connectResult.snapshot.currentBlockHeight = 8;

    WalletController controller(provider, settingsApplication);
    QVERIFY(controller.open());
    provider.finishConnect();
    QTRY_COMPARE_WITH_TIMEOUT(controller.state().syncStatus,
                              QStringLiteral("ready"), 1000);
    QStringList statuses;
    connect(&controller, &WalletController::stateChanged, this, [&]() {
        statuses.append(controller.state().syncStatus);
    });

    auto* pollTimer = controller.findChild<QTimer*>(
        QStringLiteral("walletSnapshotPollTimer"));
    QVERIFY(pollTimer);
    // Unknown height (-1): the poll falls back to a full refresh.
    pollTimer->start(1);
    QTRY_COMPARE_WITH_TIMEOUT(provider.snapshotCalls, 1, 1000);
    QCOMPARE(controller.state().syncStatus, QStringLiteral("ready"));
    QVERIFY(controller.state().canSubmit());

    pollTimer->start(1);
    QTest::qWait(20);
    QCOMPARE(provider.snapshotCalls, 1);

    // Isolated failures keep the wallet usable; the third in a row reports it.
    provider.snapshotResult.failure = WalletFailure::ReadFailed;
    for (int failure = 1; failure <= 3; ++failure) {
        provider.finishSnapshot();
        QVERIFY(pollTimer->isActive());
        if (failure < 3) {
            QCOMPARE(controller.state().syncStatus, QStringLiteral("ready"));
            QVERIFY(controller.state().syncError.isEmpty());
        }
        pollTimer->setInterval(1);
        QTRY_COMPARE_WITH_TIMEOUT(provider.snapshotCalls, failure + 1, 1000);
    }
    QCOMPARE(controller.state().syncStatus, QStringLiteral("error"));
    QCOMPARE(controller.state().syncError, QStringLiteral("read_failed"));
    QVERIFY(controller.state().canSubmit());

    provider.snapshotResult = {};
    provider.snapshotResult.accounts = {
        { ACCOUNT_A, QStringLiteral("9"), true },
    };
    provider.finishSnapshot();
    QCOMPARE(controller.state().syncStatus, QStringLiteral("ready"));
    QVERIFY(controller.state().syncError.isEmpty());
    QCOMPARE(controller.balance(ACCOUNT_A, true), QStringLiteral("9"));
    QVERIFY(!statuses.contains(QStringLiteral("syncing")));

    controller.disconnect();
    settings.clear();
}

void LogosWalletProviderTest::controllerPollSkipsSyncWithoutNewBlocks()
{
    const QString settingsApplication = QStringLiteral("WalletSnapshotHeightTest");
    QSettings settings(QStringLiteral("Logos"), settingsApplication);
    settings.clear();

    FakeWalletProvider provider;
    provider.connectResult.snapshot.lastSyncedBlock = 7;
    provider.connectResult.snapshot.currentBlockHeight = 7;

    WalletController controller(provider, settingsApplication);
    QVERIFY(controller.open());
    QCOMPARE(controller.state().syncStatus, QStringLiteral("ready"));
    auto* pollTimer = controller.findChild<QTimer*>(
        QStringLiteral("walletSnapshotPollTimer"));
    QVERIFY(pollTimer);

    provider.blockHeightResult = 7;
    pollTimer->start(1);
    QTRY_COMPARE_WITH_TIMEOUT(provider.blockHeightCalls, 1, 1000);
    QCOMPARE(provider.snapshotCalls, 0);
    QVERIFY(pollTimer->isActive());

    provider.blockHeightResult = 9;
    provider.snapshotResult.lastSyncedBlock = 9;
    provider.snapshotResult.currentBlockHeight = 9;
    pollTimer->start(1);
    QTRY_COMPARE_WITH_TIMEOUT(provider.snapshotCalls, 1, 1000);
    QCOMPARE(provider.blockHeightCalls, 2);
    QCOMPARE(controller.state().lastSyncedBlock, 9);

    // A manual refresh always syncs, whatever the height.
    controller.refresh();
    QCOMPARE(provider.snapshotCalls, 2);
    QCOMPARE(provider.blockHeightCalls, 2);

    controller.disconnect();
    settings.clear();
}

void LogosWalletProviderTest::controllerManualRetryReportsOutcome()
{
    const QString settingsApplication = QStringLiteral("WalletManualRetryTest");
    QSettings settings(QStringLiteral("Logos"), settingsApplication);
    settings.clear();

    FakeWalletProvider provider;
    provider.deferAsync = true;
    provider.createWalletResult.mnemonic = QStringLiteral("one two three");

    WalletController controller(provider, settingsApplication);
    controller.createDefaultWallet(QStringLiteral("secret"));
    QVERIFY(controller.state().initialSync);
    // Refreshes wait for the initial sync instead of replacing it.
    controller.refresh();
    QCOMPARE(provider.snapshotCalls, 1);
    provider.finishSnapshot();
    QCOMPARE(controller.state().syncStatus, QStringLiteral("ready"));

    provider.snapshotResult.failure = WalletFailure::ReadFailed;
    for (int failure = 1; failure <= 3; ++failure) {
        controller.refresh();
        provider.finishSnapshot();
    }
    QCOMPARE(controller.state().syncStatus, QStringLiteral("error"));

    // A retry from the error state always changes syncStatus, so the UI can
    // tell when it finished, whether it failed again or recovered.
    QStringList statuses;
    connect(&controller, &WalletController::stateChanged, this, [&]() {
        statuses.append(controller.state().syncStatus);
    });
    controller.refresh();
    provider.finishSnapshot();
    QCOMPARE(statuses, QStringList({ QStringLiteral("syncing"), QStringLiteral("error") }));

    statuses.clear();
    provider.snapshotResult = {};
    controller.refresh();
    provider.finishSnapshot();
    QCOMPARE(statuses, QStringList({ QStringLiteral("syncing"), QStringLiteral("ready") }));

    controller.disconnect();
    settings.clear();
}

void LogosWalletProviderTest::providerReadsBlockHeightWithoutSyncing()
{
    qint64 height = 0;
    {
        LogosModules modules;
        LogosWalletProvider provider(&modules);
        provider.currentBlockHeightAsync([&height](qint64 value) { height = value; });
        QTRY_COMPARE_WITH_TIMEOUT(height, qint64(-1), 1000);
    }

    QTemporaryDir directory;
    QFile storage(directory.filePath(QStringLiteral("storage.json")));
    QVERIFY(storage.open(QIODevice::WriteOnly));
    storage.close();
    LogosModules modules;
    LogosWalletProvider provider(&modules);
    QVERIFY(provider.connect({ {}, storage.fileName(), {} }).ok());
    const int syncs = modules.lez_core.syncCalls;
    const int saves = modules.lez_core.saveCalls;
    modules.lez_core.currentBlockHeight = 12;
    height = 0;
    provider.currentBlockHeightAsync([&height](qint64 value) { height = value; });
    QTRY_COMPARE_WITH_TIMEOUT(height, qint64(12), 1000);
    QCOMPARE(modules.lez_core.syncCalls, syncs);
    QCOMPARE(modules.lez_core.saveCalls, saves);
}

void LogosWalletProviderTest::controllerExposesProgressAndCancelsInitialSync()
{
    const QString settingsApplication = QStringLiteral("WalletSyncProgressTest");
    QSettings settings(QStringLiteral("Logos"), settingsApplication);
    settings.clear();

    FakeWalletProvider provider;
    provider.deferAsync = true;
    provider.connectResult.snapshot.accounts = {
        { ACCOUNT_A, QStringLiteral("5"), true },
    };

    WalletController controller(provider, settingsApplication);
    QVERIFY(controller.open());
    QVERIFY(!controller.state().canSubmit());
    provider.reportConnectProgress({ true, 100, 500, 400 });
    QTRY_COMPARE_WITH_TIMEOUT(controller.state().syncCurrentBlock, 100, 1000);
    QCOMPARE(controller.state().syncStatus, QStringLiteral("syncing"));
    QCOMPARE(controller.state().syncTargetBlock, 500);
    QCOMPARE(controller.state().syncRemainingBlocks, 400);
    QVERIFY(controller.state().syncProgressKnown);

    controller.cancelSync();
    QCOMPARE(controller.state().syncStatus, QStringLiteral("error"));
    QCOMPARE(controller.state().syncError, QStringLiteral("sync_cancelled"));
    QVERIFY(!controller.state().canSubmit());
    QVERIFY(!controller.state().syncProgressKnown);
    provider.reportConnectProgress({ true, 200, 500, 300 });
    provider.finishConnect();
    QCOMPARE(controller.state().syncStatus, QStringLiteral("error"));
    QVERIFY(!controller.state().isWalletOpen);

    controller.disconnect();

    settings.clear();
}

void LogosWalletProviderTest::controllerCreatesWalletBeforeAsyncSyncCompletes()
{
    const QString settingsApplication = QStringLiteral("WalletCreationSyncProgressTest");
    QSettings settings(QStringLiteral("Logos"), settingsApplication);
    settings.clear();

    FakeWalletProvider provider;
    provider.deferAsync = true;
    provider.createWalletResult.mnemonic = QStringLiteral("one two three");

    WalletController controller(provider, settingsApplication);
    QCOMPARE(controller.createDefaultWallet(QStringLiteral("secret")),
             QStringLiteral("one two three"));
    QCOMPARE(controller.state().syncStatus, QStringLiteral("syncing"));
    QVERIFY(controller.state().isWalletOpen);
    provider.reportSnapshotProgress({ true, 8, 20, 12 });
    QTRY_COMPARE_WITH_TIMEOUT(controller.state().syncCurrentBlock, 8, 1000);

    provider.finishSnapshot();
    QTRY_COMPARE_WITH_TIMEOUT(controller.state().syncStatus,
                              QStringLiteral("ready"), 1000);
    QVERIFY(!controller.state().syncProgressKnown);

    controller.disconnect();
    settings.clear();
}

void LogosWalletProviderTest::controllerStopsReachabilityChecksAfterDisconnect()
{
    const QString settingsApplication = QStringLiteral("WalletReachabilityTest");
    QSettings settings(QStringLiteral("Logos"), settingsApplication);
    settings.clear();

    FakeWalletProvider provider;
    provider.connectResult.snapshot.sequencerAddress = QStringLiteral("http://127.0.0.1:1");
    WalletController controller(provider, settingsApplication);
    auto* network = controller.findChild<QNetworkAccessManager*>();
    QVERIFY(network);
    QSignalSpy finished(network, &QNetworkAccessManager::finished);

    QVERIFY(controller.open());
    QTRY_VERIFY_WITH_TIMEOUT(!finished.isEmpty(), 1000);
    controller.disconnect();
    finished.clear();

    auto* timer = controller.findChild<QTimer*>(QStringLiteral("walletReachabilityTimer"));
    QVERIFY(timer);
    timer->setInterval(1);
    controller.start();
    QTest::qWait(50);
    QCOMPARE(finished.count(), 0);

    settings.clear();
}

void LogosWalletProviderTest::controllerSelectsFundedFeePayer()
{
    const QString settingsApplication = QStringLiteral("WalletFeePayerTest");
    QSettings settings(QStringLiteral("Logos"), settingsApplication);
    settings.clear();

    // u128 balances beyond 64 bits, a private account, and one with a positive
    // balance below the minimum fee reserve.
    FakeWalletProvider provider;
    provider.connectResult.snapshot.accounts = {
        { ACCOUNT_A, QStringLiteral("16000007"), true },
        { ACCOUNT_B, QStringLiteral("99999999999999999999"), true },
        { ACCOUNT_D, QStringLiteral("100000000000000000000"), true },
        { PROGRAM_ID, QStringLiteral("900000000000000000000"), false },
    };
    WalletController controller(provider, settingsApplication);
    QVERIFY(controller.open());
    QCOMPARE(controller.state().feePayerId, ACCOUNT_D);

    // The account model exposes the same eligibility to the QML payer picker.
    const WalletAccountModel* model = controller.accountModel();
    const auto payable = [model](int row) {
        return model->data(model->index(row), WalletAccountModel::CanPayFeesRole).toBool();
    };
    QVERIFY(!payable(0));
    QVERIFY(payable(1));
    QVERIFY(payable(2));
    QVERIFY(!payable(3));

    QVERIFY(!controller.setFeePayer(ACCOUNT_A));
    QVERIFY(!controller.setFeePayer(PROGRAM_ID));
    QVERIFY(controller.setFeePayer(ACCOUNT_B.toUpper()));
    QCOMPARE(controller.state().feePayerId, ACCOUNT_B);

    // One kept for something else is neither taken nor chosen, and is the payer again after.
    controller.setReserved({ ACCOUNT_B.toUpper() });
    QVERIFY(controller.state().feePayerId != ACCOUNT_B);
    QVERIFY(!controller.state().feePayerId.isEmpty());
    QVERIFY(!controller.setFeePayer(ACCOUNT_B));
    controller.setReserved({});
    QCOMPARE(controller.state().feePayerId, ACCOUNT_B);

    // The choice survives a restart. A saved payer with a positive balance below
    // the fee reserve is passed over for a funded account, without forgetting it.
    WalletController restarted(provider, settingsApplication);
    QVERIFY(restarted.open());
    QCOMPARE(restarted.state().feePayerId, ACCOUNT_B);
    provider.snapshotResult.accounts = {
        { ACCOUNT_B, QStringLiteral("1"), true },
        { ACCOUNT_D, QStringLiteral("1000000000"), true },
    };
    restarted.refresh();
    QCOMPARE(restarted.state().feePayerId, ACCOUNT_D);

    // Exactly the reserve qualifies, so the saved choice comes back once refunded.
    provider.snapshotResult.accounts = {
        { ACCOUNT_B, QStringLiteral("16000008"), true },
        { ACCOUNT_D, QStringLiteral("1000000000"), true },
    };
    restarted.refresh();
    QCOMPARE(restarted.state().feePayerId, ACCOUNT_B);

    provider.snapshotResult.accounts = { { ACCOUNT_A, QStringLiteral("16000007"), true } };
    restarted.refresh();
    QVERIFY(restarted.state().feePayerId.isEmpty());

    restarted.disconnect();
    QVERIFY(restarted.state().feePayerId.isEmpty());

    settings.clear();
}

void LogosWalletProviderTest::actorWalletSelectsBelowLegacyReserve()
{
    const QString application = QStringLiteral("ActorWalletFeePayerTest");
    QSettings settings(QStringLiteral("Logos"), application);
    settings.clear();
    FakeWalletProvider provider;
    provider.connectResult.snapshot.accounts = {
        { ACCOUNT_A, QStringLiteral("10000000"), true },
        { ACCOUNT_B, QStringLiteral("0"), true },
        { ACCOUNT_D, QStringLiteral("9000000000"), false },
    };

    WalletController controller(provider, application, QStringLiteral("1"));
    QVERIFY(controller.open());
    QCOMPARE(controller.state().feePayerId, ACCOUNT_A);
    QVERIFY(controller.setFeePayer(ACCOUNT_A));
    QVERIFY(!controller.setFeePayer(ACCOUNT_B));
    QVERIFY(!controller.setFeePayer(ACCOUNT_D));
    const auto* model = controller.accountModel();
    QVERIFY(model->data(model->index(0), WalletAccountModel::CanPayFeesRole).toBool());
    QVERIFY(!model->data(model->index(1), WalletAccountModel::CanPayFeesRole).toBool());
    settings.clear();
}

QTEST_GUILESS_MAIN(LogosWalletProviderTest)

#include "LogosWalletProviderTest.moc"
