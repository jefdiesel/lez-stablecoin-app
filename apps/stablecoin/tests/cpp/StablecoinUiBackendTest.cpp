#include "StablecoinUiBackend.h"

#include "LogosWalletProvider.h"
#include "OperationFlow.h"
#include "WalletController.h"
#include "logos_sdk.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QScopeGuard>
#include <QSettings>

#include <csignal>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#include <sys/resource.h>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QtTest>

#include <algorithm>
#include <memory>

// The real backend, wallet controller and settings on a small fake chain. Every case is
// about money: what is sent, how often, and what the user is told about it.
extern QString walletSequencerAddress;
extern int walletAccountsCreated;
extern bool walletBalancesUnread;
extern bool walletPayerUnread;
extern bool walletMeFunded;
extern bool walletMeRich;
extern WalletFailure walletRestoreEnd;
extern QMap<QString, bool> walletOthers;

namespace {

const QString ME = QStringLiteral("me");

// The notes about sent transactions, as they are on the device: a count, then a line for
// each wallet, program and network.
QString notesFile()
{
    const QString settings = QSettings(QStringLiteral("Logos"), QStringLiteral("StablecoinUI")).fileName();
    return QFileInfo(settings).absoluteDir().filePath(QStringLiteral("StablecoinUI.transactions"));
}
QByteArray contents(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
void overwrite(const QByteArray& text)
{
    QFile file(notesFile());
    QVERIFY(file.open(QIODevice::WriteOnly) && file.write(text) == text.size());
}
QList<QByteArray> notes()
{
    QList<QByteArray> lines = contents(notesFile()).split('\n');
    lines.removeAll(QByteArray());
    return lines.mid(1);
}
QStringList damagedFiles()
{
    const QFileInfo file(notesFile());
    QStringList found;
    for (const QString& name : file.absoluteDir().entryList({ file.fileName() + QStringLiteral(".damaged-*") }))
        found << file.absoluteDir().filePath(name);
    return found;
}

// The wallet of these tests was restored here.
void cameFromItsPhrase()
{
    const QString file = QFileInfo(qEnvironmentVariable("LEE_WALLET_HOME_DIR")).canonicalFilePath() + QStringLiteral("/storage.json");
    QSettings(QStringLiteral("Logos"), QStringLiteral("StablecoinUI")).setValue(QStringLiteral("restored/")
        + QString::fromLatin1(QCryptographicHash::hash(file.toUtf8(), QCryptographicHash::Sha256).toHex()), true);
}

struct App {
    explicit App(LogosModules& modules) : logos(modules) { start(modules); }
    LogosModules& logos;
    void start(LogosModules& modules)
    {
        backend = std::make_unique<StablecoinUiBackend>();
        backend->setModules(&modules);
        backend->onContextReady();
        // Shorter waits than the user's.
        if (auto* flow = backend->findChild<OperationFlow*>()) {
            flow->pollMilliseconds = 20;
            flow->patienceMilliseconds = 400;
        }
        if (auto* timer = backend->findChild<QTimer*>(QStringLiteral("catchUp")))
            timer->setInterval(20);
        if (auto* timer = backend->findChild<QTimer*>(QStringLiteral("records")))
            timer->setInterval(20);
        QTRY_VERIFY(backend->positionsLoaded());
    }
    QString state() const { return backend->flow().value(QStringLiteral("state")).toString(); }
    QString error() const { return backend->flow().value(QStringLiteral("error")).toString(); }
    QVariantMap question(const char* operation, int collateral, int stablecoin) const
    {
        return { { QStringLiteral("operation"), QLatin1String(operation) }, { QStringLiteral("ownerId"), ME },
                 { QStringLiteral("collateralAmount"), QString::number(collateral) },
                 { QStringLiteral("stablecoinAmount"), QString::number(stablecoin) },
                 { QStringLiteral("userCollateralHoldingId"), QStringLiteral("collateralHolding") },
                 { QStringLiteral("userStablecoinHoldingId"), QStringLiteral("stableHolding") } };
    }
    // What the page sends when the user presses the button under a preview.
    QVariantMap agreed(const char* operation, int collateral, int stablecoin)
    {
        QVariantMap request = question(operation, collateral, stablecoin);
        request[QStringLiteral("earlier")] = earlier();
        request[QStringLiteral("shown")]
            = backend->previewOperation(request).value(QStringLiteral("preview")).toMap();
        return request;
    }
    QVariantMap agreedClose(int debt)
    {
        QVariantMap request = question("close", 0, 0);
        const QVariantMap first = question("repay", 0, debt);
        request[QStringLiteral("preview")] = first;
        request[QStringLiteral("shown")]
            = backend->previewOperation(first).value(QStringLiteral("preview")).toMap();
        return request;
    }
    // The same questions as the private way asks them, about a position with its own account.
    QVariantMap agreedPrivately(const char* operation, int collateral, int stablecoin, const QString& owner)
    {
        const bool closing = qstrcmp(operation, "close") == 0;
        QVariantMap request { { QStringLiteral("operation"), QLatin1String(operation) }, { QStringLiteral("ownerId"), owner },
                              { QStringLiteral("collateralAmount"), QString::number(collateral) },
                              { QStringLiteral("stablecoinAmount"), QString::number(closing ? 0 : stablecoin) },
                              { QStringLiteral("fromPrivate"), true }, { QStringLiteral("earlier"), earlier() } };
        QVariantMap first = request;
        if (closing) {
            first[QStringLiteral("operation")] = QStringLiteral("repay");
            first[QStringLiteral("stablecoinAmount")] = QString::number(stablecoin);
            request[QStringLiteral("preview")] = first;
        }
        request[QStringLiteral("shown")] = backend->previewOperation(first).value(QStringLiteral("preview")).toMap();
        return priced(request);
    }
    // With the price that the page showed for it.
    QVariantMap priced(QVariantMap request)
    {
        const QVariantMap estimate = backend->estimateFee(request);
        QVariantMap fee;
        for (const char* name : { "estimatedFee", "feeEach", "setAside", "transactions", "limits" }) fee[QLatin1String(name)] = estimate.value(QLatin1String(name));
        request[QStringLiteral("agreedFee")] = fee;
        return request;
    }
    // For tests that are about something else: with limits that are never reached.
    static QVariantMap limited(QVariantMap request)
    {
        if (request.contains(QStringLiteral("agreedFee"))) return request;
        QVariantMap limits;
        for (const char* step : { "open", "holding", "mint", "deposit", "withdraw", "repay", "close" })
            limits[QLatin1String(step)] = QStringLiteral("1000000");
        request[QStringLiteral("agreedFee")] = QVariantMap { { QStringLiteral("limits"), limits } };
        return request;
    }
    QVariantMap claim(const QString& owner)
    {
        QVariantMap request { { QStringLiteral("operation"), QStringLiteral("claim") }, { QStringLiteral("ownerId"), owner },
                              { QStringLiteral("auctionId"), QStringLiteral("auction-") + owner } };
        const QVariantMap plan = backend->previewClaim(request);
        request[QStringLiteral("toId")] = request[QStringLiteral("userCollateralHoldingId")] = plan.value(QStringLiteral("toId"));
        request[QStringLiteral("collateralAmount")] = plan.value(QStringLiteral("collateral"));
        request[QStringLiteral("payerId")] = plan.value(QStringLiteral("payerId"));
        request[QStringLiteral("agreedFee")] = plan;
        request[QStringLiteral("earlier")] = earlier();
        return request;
    }
    QString found(const char* name) const { return backend->liquidations().value(QLatin1String(name)).toString(); }
    QStringList names(const char* name) const { return backend->privateFunds().value(QLatin1String(name)).toStringList(); }
    QVariantList auctions() const { return backend->liquidations().value(QStringLiteral("rows")).toList(); }
    QVariantMap note(const QString& owner) const { return logos.stablecoin_module.note(owner); }
    bool noNotes() const { return logos.stablecoin_module.book().read().positions.empty(); }
    // What the first transaction the user stopped waiting for has come to.
    QVariantMap first() const { return backend->property("earlierTransactions").toList().value(0).toMap(); }
    QString settled() const { return first().value(QStringLiteral("settled")).toString(); }
    void seen() { backend->dismissEarlier(first().value(QStringLiteral("recordId")).toString()); }
    int earlier() const { return int(backend->property("earlierTransactions").toList().size()); }
    QString recordsError() const { return backend->property("recordsError").toString(); }
    QString start(const QVariantMap& request)
    {
        const QVariantMap result = backend->startOperation(limited(request));
        return result.value(QStringLiteral("error")).toString();
    }

    std::unique_ptr<StablecoinUiBackend> backend;
};

} // namespace

class StablecoinUiBackendTest : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<LogosModules> logos;
    FakeChain& chain() { return logos->chain; }

    // Savings on private accounts, and an account of its own for the position.
    QString savings()
    {
        walletOthers = { { QStringLiteral("saved"), false }, { QStringLiteral("coins"), false }, { QStringLiteral("own"), true } };
        chain().funds[QStringLiteral("saved")] = { true, 1000, 700, -1 };
        chain().funds[QStringLiteral("coins")] = { true, 0, -1, 50 };
        chain().funds[QStringLiteral("own")] = {};
        chain().nonces[QStringLiteral("own")] = 0;
        chain().beforeFunds = [this] { showNewAccounts(); };
        return QStringLiteral("own");
    }
    // What is private and what isn't, over all accounts.
    int total(int FakeChain::Funds::*asset, bool hidden)
    {
        int sum = 0;
        for (const FakeChain::Funds& funds : std::as_const(chain().funds))
            if (funds.hidden == hidden && funds.*asset > 0) sum += funds.*asset;
        return sum;
    }
    // Accounts the backend makes on the way are private when the wallet says so.
    void showNewAccounts()
    {
        for (auto other = walletOthers.cbegin(); other != walletOthers.cend(); ++other)
            if (!other.value()) chain().funds[other.key()].hidden = true;
    }

private slots:
    void init()
    {
        QSettings(QStringLiteral("Logos"), QStringLiteral("StablecoinUI")).clear();
        QFile::remove(notesFile());
        for (const QString& old : damagedFiles())
            QFile::remove(old);
        logos = std::make_unique<LogosModules>();
        walletSequencerAddress = QStringLiteral("http://127.0.0.1:1");
        walletAccountsCreated = 0;
        walletBalancesUnread = walletPayerUnread = walletMeFunded = walletMeRich = false;
        walletOthers.clear();
        chain().positions[ME] = { 300, 100 };
        chain().nonces = { { ME, 7 }, { QStringLiteral("payer"), 3 } };
    }

    void sendsOneTransactionAndShowsTheResult()
    {
        App app(*logos);
        QCOMPARE(app.start(app.agreed("mint", 0, 50)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 9000);
        QCOMPARE(chain().accepted.size(), 1);
        QTRY_COMPARE(app.backend->behindOwnerId(), QString());
        // The wallet can take minutes to simulate and send.
        QVERIFY(chain().lastTimeout > 120000);
    }

    // Finding 3: what the user agreed to is not what would happen any more.
    void aPositionChangedAfterThePreviewIsShownAgainAndNothingIsSent()
    {
        App app(*logos);
        const QVariantMap request = app.agreed("mint", 0, 50);
        chain().positions[ME].debt = 130;
        const QVariantMap result = app.backend->startOperation(request);
        QCOMPARE(result.value(QStringLiteral("error")).toString(), QStringLiteral("preview_changed"));
        QCOMPARE(result.value(QStringLiteral("preview")).toMap().value(QStringLiteral("before")).toMap()
                     .value(QStringLiteral("normalizedDebtAmount")).toString(), QStringLiteral("130"));
        QTest::qWait(100);
        QVERIFY(chain().accepted.isEmpty());
    }

    void aMinimumRaisedAfterThePreviewIsShownAgain()
    {
        App app(*logos);
        const QVariantMap request = app.agreed("mint", 0, 50);
        chain().minimumRatio = 190;
        QCOMPARE(app.start(request), QStringLiteral("preview_changed"));
        QTest::qWait(100);
        QVERIFY(chain().accepted.isEmpty());
    }

    void withoutAPreviewNothingIsSent()
    {
        App app(*logos);
        QCOMPARE(app.start(app.question("mint", 0, 50)), QStringLiteral("preview_changed"));
        QTest::qWait(100);
        QVERIFY(chain().accepted.isEmpty());
    }

    // Finding 4.
    void closingRunsItsThreeSteps()
    {
        App app(*logos);
        QCOMPARE(app.start(app.agreedClose(100)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 20000);
        QCOMPARE(chain().accepted.size(), 3);
        QVERIFY(!chain().positions.contains(ME));
    }

    void debtAnotherClientAddsBetweenClosingStepsIsNotRepaid()
    {
        chain().includeAtOnce = false;
        App app(*logos);
        QCOMPARE(app.start(app.agreedClose(100)), QString());
        QTRY_COMPARE(chain().accepted.size(), 1);
        chain().includePending();
        chain().positions[ME].debt = 60;
        ++chain().nonces[ME];
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 9000);
        QCOMPARE(app.error(), QStringLiteral("position_changed"));
        // Neither a second repayment, nor one that was sent and then disowned.
        QCOMPARE(chain().accepted.size(), 1);
        QCOMPARE(chain().positions[ME].debt, 60);
    }

    // Finding 5: accepted, but the answer was lost on the way.
    void aLostAnswerIsUnknownAndNeverSentAgain_data()
    {
        QTest::addColumn<QString>("answer");
        QTest::addColumn<QString>("callError");
        QTest::newRow("the module's wallet call timed out") << QStringLiteral("submission_unknown") << QString();
        QTest::newRow("the call to the module timed out") << QString() << QStringLiteral("timeout");
        QTest::newRow("the connection to the module broke") << QString() << QStringLiteral("transport_error");
    }
    void aLostAnswerIsUnknownAndNeverSentAgain()
    {
        QFETCH(QString, answer);
        QFETCH(QString, callError);
        chain().includeAtOnce = false;
        chain().lostAnswer = answer;
        chain().callError = callError.toStdString();
        App app(*logos);
        app.start(app.agreed("mint", 0, 50));
        QTRY_VERIFY(app.state() != QStringLiteral("running") && !app.state().isEmpty());
        QCOMPARE(app.state(), QStringLiteral("unknown"));
        QCOMPARE(app.error(), QStringLiteral("submission_unknown"));
        QCOMPARE(app.start(app.agreed("mint", 0, 50)), QStringLiteral("operation_unresolved"));
        app.backend->dismissFlow();
        QCOMPARE(app.state(), QStringLiteral("unknown"));

        // Included at last: the nonce says it is over, and the debt was taken on once.
        chain().includePending();
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 5000);
        QCOMPARE(app.error(), QStringLiteral("outcome_unreadable"));
        QCOMPARE(chain().accepted.size(), 1);
        QCOMPARE(chain().positions[ME].debt, 150);
    }

    void aWalletThatWasNeverReachedSentNothing()
    {
        chain().callError = "object_unavailable";
        chain().includeAtOnce = false;
        App app(*logos);
        app.start(app.agreed("mint", 0, 50));
        QTRY_COMPARE(app.state(), QStringLiteral("failed"));
        QCOMPARE(app.error(), QStringLiteral("wallet_submission_failed"));
    }

    // Finding 6.
    void anUnconfirmedTransactionBlocksASecondOneAcrossARestart()
    {
        chain().includeAtOnce = false;
        {
            App app(*logos);
            QCOMPARE(app.start(app.agreed("mint", 0, 50)), QString());
            QTRY_COMPARE(chain().accepted.size(), 1);
            QTRY_VERIFY(!app.backend->flow().value(QStringLiteral("steps")).toList().value(0).toMap()
                            .value(QStringLiteral("transactionId")).toString().isEmpty());
        }
        App again(*logos);
        QTRY_COMPARE(again.state(), QStringLiteral("unknown"));
        QCOMPARE(again.error(), QStringLiteral("restored"));
        QCOMPARE(again.start(again.agreed("mint", 0, 50)), QStringLiteral("operation_unresolved"));
        chain().includePending();
        QTRY_COMPARE_WITH_TIMEOUT(again.state(), QStringLiteral("done"), 5000);
        QCOMPARE(chain().accepted.size(), 1);
        QCOMPARE(chain().positions[ME].debt, 150);
        // And its record is gone.
        App third(*logos);
        QTest::qWait(100);
        QCOMPARE(third.state(), QString());
    }

    // One failed read, and no new block for minutes: that is not an empty account.
    void aBalanceThatCouldNotBeReadIsReadAgainWithoutANewBlock()
    {
        walletBalancesUnread = true;
        App app(*logos);
        const QVariantMap request = app.agreed("deposit", 10, 0);
        QCOMPARE(app.start(request), QStringLiteral("fee_payer_unread"));
        QCOMPARE(chain().accepted.size(), 0);
        walletBalancesUnread = false;
        app.backend->findChild<QTimer*>(QStringLiteral("refresh"))->setInterval(20);
        QTRY_COMPARE(app.backend->feePayerId(), QStringLiteral("payer"));
        QCOMPARE(app.start(app.agreed("deposit", 10, 0)), QString());
        QTRY_COMPARE(app.state(), QStringLiteral("done"));
    }

    // The blocks of the opening took so long that the limit moved past the amount.
    void aMintAfterASlowOpeningIsCheckedAgain()
    {
        chain().includeAtOnce = false;
        chain().positions.remove(ME);
        App app(*logos);
        QCOMPARE(app.start(app.agreed("open", 300, 100)), QString());
        QTRY_COMPARE(chain().accepted.size(), 1);
        chain().minimumRatio = 400;
        chain().includePending();
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 5000);
        QCOMPARE(app.error(), QStringLiteral("position_undercollateralized"));
        QCOMPARE(chain().accepted.size(), 1);
        QCOMPARE(chain().positions[ME].collateral, 300);
        QCOMPARE(chain().positions[ME].debt, 0);
    }

    // Three steps, a minute-long block at each: none is a failure, each is sent once.
    void aSlowNetworkStillClosesThePosition()
    {
        chain().includeAtOnce = false;
        chain().blocksPass = false;
        App app(*logos);
        QCOMPARE(app.start(app.agreedClose(100)), QString());
        for (int sent = 1; sent <= 3; ++sent) {
            QTRY_COMPARE(chain().accepted.size(), sent);
            QTRY_VERIFY(app.backend->flow().value(QStringLiteral("canStopWaiting")).toBool());
            QTest::qWait(300);
            QCOMPARE(app.state(), QStringLiteral("running"));
            chain().includePending();
        }
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 5000);
        QCOMPARE(chain().accepted.size(), 3);
        QVERIFY(!chain().positions.contains(ME));
    }

    void noConfirmationInTimeStillBlocksUntilTheUserStopsWaiting()
    {
        chain().includeAtOnce = false;
        App app(*logos);
        app.start(app.agreed("mint", 0, 50));
        QTRY_COMPARE(app.error(), QStringLiteral("inclusion_timeout"));
        QCOMPARE(app.state(), QStringLiteral("unknown"));
        QTRY_VERIFY(app.backend->flow().value(QStringLiteral("canStopWaiting")).toBool());
        QVERIFY(QMetaObject::invokeMethod(app.backend.get(), "stopWaiting"));
        QCOMPARE(app.state(), QString());

        // It lands after all. The next action is told so before anything is sent.
        const QVariantMap request = app.agreed("mint", 0, 50);
        chain().includePending();
        QCOMPARE(app.start(request), QStringLiteral("earlier_settled"));
        QCOMPARE(chain().accepted.size(), 1);
        QCOMPARE(app.settled(), QStringLiteral("applied"));
        app.seen();
        QCOMPARE(app.start(app.agreed("deposit", 10, 0)), QString());
    }

    void aSecondSendInTheSamePlaceIsRefusedAndTheDebtTakenOnce()
    {
        chain().includeAtOnce = false;
        App app(*logos);
        app.start(app.agreed("mint", 0, 50));
        QTRY_VERIFY(app.backend->flow().value(QStringLiteral("canStopWaiting")).toBool());
        const QVariantMap unaware = app.agreed("mint", 0, 50);
        QVERIFY(QMetaObject::invokeMethod(app.backend.get(), "stopWaiting"));
        // The old one can still go through: not without the user knowing.
        QCOMPARE(app.start(unaware), QStringLiteral("earlier_waiting"));
        QCOMPARE(app.earlier(), 1);
        QCOMPARE(app.start(app.agreed("mint", 0, 50)), QString());
        QTRY_COMPARE(app.state(), QStringLiteral("unknown"));
        chain().includePending();
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 5000);
        QCOMPARE(chain().accepted.size(), 1);
        QCOMPARE(chain().positions[ME].debt, 150);
    }

    // It lands between the last look at it and the next send. That one would mint the same again.
    void oneThatLandsRightBeforeTheNextSendIsNotRepeated()
    {
        chain().includeAtOnce = false;
        App app(*logos);
        app.start(app.agreed("mint", 0, 50));
        QTRY_VERIFY(app.backend->flow().value(QStringLiteral("canStopWaiting")).toBool());
        QVERIFY(QMetaObject::invokeMethod(app.backend.get(), "stopWaiting"));
        chain().beforeSend = [this] { chain().includePending(); };
        QCOMPARE(app.start(app.agreed("mint", 0, 50)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 5000);
        chain().beforeSend = nullptr;
        QCOMPARE(app.error(), QStringLiteral("earlier_went_first"));
        QCOMPARE(chain().accepted.size(), 1);
        QCOMPARE(chain().positions[ME].debt, 150);
    }

    // Waiting no longer for one position says nothing about what is out for another.
    void goingOnWithOnePositionDoesNotGiveUpWhatIsOutForAnother()
    {
        const QString own = savings();
        chain().includeAtOnce = false;
        {
            App app(*logos);
            QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
            QTRY_COMPARE(app.state(), QStringLiteral("unknown"));
        }
        QVERIFY(QFile::remove(notesFile()));
        App app(*logos);
        app.start(app.agreed("mint", 0, 50));
        QTRY_VERIFY(app.backend->flow().value(QStringLiteral("canStopWaiting")).toBool());
        QVERIFY(QMetaObject::invokeMethod(app.backend.get(), "stopWaiting"));
        QCOMPARE(app.earlier(), 1);
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QStringLiteral("earlier_elsewhere"));
        QCOMPARE(chain().accepted.size(), 2);
    }

    void aTransactionThatWasOvertakenIsReportedAsReplaced()
    {
        chain().includeAtOnce = false;
        App app(*logos);
        app.start(app.agreed("mint", 0, 50));
        QTRY_COMPARE(chain().accepted.size(), 1);
        // Another client of the same account got in first, and the sequencer dropped this one.
        chain().pending.clear();
        ++chain().nonces[ME];
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 9000);
        QCOMPARE(app.error(), QStringLiteral("transaction_replaced"));
    }

    void aSequencerThatStopsAfterTheSendSettlesNothing()
    {
        chain().includeAtOnce = false;
        App app(*logos);
        app.start(app.agreed("mint", 0, 50));
        QTRY_COMPARE(chain().accepted.size(), 1);
        chain().sequencerDown = true;
        QTRY_COMPARE(app.state(), QStringLiteral("unknown"));
        QTest::qWait(300);
        QCOMPARE(app.state(), QStringLiteral("unknown"));
        chain().sequencerDown = false;
        chain().includePending();
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 5000);
    }

    // Second review, A. Between the app's read of the nonces and the moment the wallet
    // picks its own, another client's transaction with the same fee payer lands.
    void anotherTransactionJustBeforeTheSendDoesNotMakeOursDead_data()
    {
        QTest::addColumn<bool>("answered");
        QTest::newRow("with a transaction ID") << true;
        QTest::newRow("without an answer") << false;
    }
    void anotherTransactionJustBeforeTheSendDoesNotMakeOursDead()
    {
        QFETCH(bool, answered);
        chain().includeAtOnce = false;
        chain().beforeSend = [&] { ++chain().nonces[QStringLiteral("payer")]; };
        if (!answered)
            chain().callError = "timeout";
        App app(*logos);
        app.start(app.agreed("mint", 0, 50));
        QTRY_COMPARE(chain().accepted.size(), 1);
        QTest::qWait(700);
        QVERIFY2(app.state() == QStringLiteral("unknown"), qPrintable(app.state() + QLatin1Char(' ') + app.error()));
        QCOMPARE(app.start(app.agreed("mint", 0, 50)), QStringLiteral("operation_unresolved"));
        chain().includePending();
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), answered ? QStringLiteral("done") : QStringLiteral("failed"), 5000);
        QCOMPARE(chain().positions[ME].debt, 150);
    }

    void ourOwnInclusionWithALateReceiptIsNotAReplacement()
    {
        chain().includeAtOnce = false;
        App app(*logos);
        app.start(app.agreed("mint", 0, 50));
        QTRY_COMPARE(chain().accepted.size(), 1);
        chain().blocksPass = false;
        chain().receiptsLag = true;
        chain().includePending();
        QTest::qWait(300);
        QVERIFY2(app.state() != QStringLiteral("failed"), qPrintable(app.error()));
        chain().receiptsLag = false;
        chain().blocksPass = true;
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 5000);
    }

    // Second review, B: not finding the note is not the same as there being none.
    void aNoteThatCannotBeFoundAtOnceStillBlocks_data()
    {
        QTest::addColumn<int>("failures");
        QTest::addColumn<QString>("address");
        QTest::newRow("the module's first answer fails") << 1 << QStringLiteral("http://127.0.0.1:1");
        QTest::newRow("the address is spelled differently") << 0 << QStringLiteral("HTTP://localhost:1/");
        QTest::newRow("no address yet") << 0 << QString();
    }
    void aNoteThatCannotBeFoundAtOnceStillBlocks()
    {
        QFETCH(int, failures);
        QFETCH(QString, address);
        chain().includeAtOnce = false;
        {
            App app(*logos);
            app.start(app.agreed("mint", 0, 50));
            QTRY_COMPARE(chain().accepted.size(), 1);
            QTRY_VERIFY(!app.backend->flow().value(QStringLiteral("steps")).toList().value(0).toMap()
                            .value(QStringLiteral("transactionId")).toString().isEmpty());
        }
        const auto before = notes();
        QCOMPARE(before.size(), 1);
        chain().programInfoFailures = failures;
        walletSequencerAddress = address;
        App again(*logos);
        const QString refused = again.start(again.agreed("mint", 0, 50));
        QVERIFY2(refused == QStringLiteral("records_unread") || refused == QStringLiteral("operation_unresolved"),
                 qPrintable(QStringLiteral("started: ") + refused));
        QCOMPARE(chain().accepted.size(), 1);
        if (address.isEmpty()) {
            QCOMPARE(again.recordsError(), QStringLiteral("records_unread"));
            QCOMPARE(notes(), before);
            return;
        }
        QTRY_COMPARE(again.state(), QStringLiteral("unknown"));
        QCOMPARE(again.recordsError(), QString());
        chain().includePending();
        QTRY_COMPARE_WITH_TIMEOUT(again.state(), QStringLiteral("done"), 5000);
        QCOMPARE(chain().positions[ME].debt, 150);
    }

    // Second review, B, and third review, 3.
    void damagedNotesBlockUntilTheUserDecidesAndAreKept_data()
    {
        QTest::addColumn<QString>("how");
        QTest::addColumn<bool>("keepsNote");
        for (const char* how : { "cut off inside the note", "cut off before the note", "empty", "no steps" })
            QTest::newRow(how) << QString::fromLatin1(how) << false;
        QTest::newRow("another line is damaged") << QStringLiteral("another") << true;
    }
    void damagedNotesBlockUntilTheUserDecidesAndAreKept()
    {
        QFETCH(QString, how);
        QFETCH(bool, keepsNote);
        chain().includeAtOnce = false;
        {
            App app(*logos);
            app.start(app.agreed("mint", 0, 50));
            QTRY_COMPARE(chain().accepted.size(), 1);
            QTest::qWait(50);
        }
        QCOMPARE(notes().size(), 1);
        const QByteArray good = contents(notesFile());
        const qsizetype note = good.indexOf('\n') + 1;
        const QByteArray damaged = how == QStringLiteral("empty") ? QByteArray()
            : how == QStringLiteral("cut off before the note")    ? good.left(note)
            : how == QStringLiteral("cut off inside the note")    ? good.left(note + 40)
            : how == QStringLiteral("no steps") ? good.left(note) + "{\"key\":\"k\",\"open\":{\"kind\":\"mint\"}}\n"
                                                : good + "{\"key\":\n";
        overwrite(damaged);
        App again(*logos);
        QCOMPARE(again.start(again.agreed("mint", 0, 50)), QStringLiteral("records_damaged"));
        QCOMPARE(chain().accepted.size(), 1);
        QCOMPARE(contents(notesFile()), damaged);
        QCOMPARE(again.backend->property("recordsFile").toString(), notesFile());
        QVERIFY(QMetaObject::invokeMethod(again.backend.get(), "setRecordsAside"));
        QCOMPARE(again.recordsError(), QString());
        QCOMPARE(damagedFiles().size(), 1);
        QCOMPARE(contents(damagedFiles().first()), damaged);
        if (keepsNote) {
            // A transaction it still knows of goes on blocking.
            QCOMPARE(again.state(), QStringLiteral("unknown"));
            QCOMPARE(again.start(again.agreed("mint", 0, 50)), QStringLiteral("operation_unresolved"));
        }
        chain().includePending();
        QTRY_VERIFY_WITH_TIMEOUT(again.state() != QStringLiteral("unknown"), 5000);
        QCOMPARE(again.start(again.agreed("mint", 0, 10)), QString());
    }

    void notesThatMayNotBeReadAreNamedAndTriedAgain()
    {
        overwrite("{\"notes\":0}\n");
        QVERIFY(QFile::setPermissions(notesFile(), {}));
        if (QFile(notesFile()).open(QIODevice::ReadOnly))
            QSKIP("this user may read everything");
        App app(*logos);
        QCOMPARE(app.recordsError(), QStringLiteral("records_denied"));
        QCOMPARE(app.start(app.agreed("mint", 0, 50)), QStringLiteral("records_denied"));
        QCOMPARE(chain().accepted.size(), 0);
        QVERIFY(QFile::setPermissions(notesFile(), QFile::ReadOwner | QFile::WriteOwner));
        QTRY_COMPARE(app.recordsError(), QString());
        QCOMPARE(app.start(app.agreed("mint", 0, 50)), QString());
    }

    // Fourth review, 1: without a copy and a new file, the damaged one stays and blocks.
    void damagedNotesStayWhenTheyCannotBeSetAside_data()
    {
        QTest::addColumn<QString>("fails");
        QTest::newRow("the copy") << QStringLiteral("copy");
        QTest::newRow("the new file") << QStringLiteral("write");
    }
    void damagedNotesStayWhenTheyCannotBeSetAside()
    {
        QFETCH(QString, fails);
        chain().includeAtOnce = false;
        {
            App app(*logos);
            app.start(app.agreed("mint", 0, 50));
            QTRY_COMPARE(chain().accepted.size(), 1);
            QTest::qWait(50);
        }
        const QByteArray damaged = contents(notesFile()) + "{\"key\":\n";
        QVERIFY(damaged.size() > 400);
        overwrite(damaged);
        App again(*logos);
        rlimit before {};
        QCOMPARE(getrlimit(RLIMIT_FSIZE, &before), 0);
        if (fails == QStringLiteral("copy")) {
            // Room for the lock and not for the copy, as on a full disk.
            signal(SIGXFSZ, SIG_IGN);
            rlimit small = before;
            small.rlim_cur = 300;
            QCOMPARE(setrlimit(RLIMIT_FSIZE, &small), 0);
        } else {
            QVERIFY(QFile::setPermissions(notesFile(), QFile::ReadOwner));
        }
        QMetaObject::invokeMethod(again.backend.get(), "setRecordsAside");
        setrlimit(RLIMIT_FSIZE, &before);
        QFile::setPermissions(notesFile(), QFile::ReadOwner | QFile::WriteOwner);
        QCOMPARE(contents(notesFile()), damaged);
        QCOMPARE(damagedFiles(), QStringList());
        QCOMPARE(again.recordsError(), QStringLiteral("records_damaged"));
        QCOMPARE(again.backend->property("asideError").toString(), QStringLiteral("aside_failed"));
        QCOMPARE(again.start(again.agreed("mint", 0, 50)), QStringLiteral("records_damaged"));
        // Nor after a restart, and then it works.
        App later(*logos);
        QCOMPARE(later.recordsError(), QStringLiteral("records_damaged"));
        QMetaObject::invokeMethod(later.backend.get(), "setRecordsAside");
        QCOMPARE(later.backend->property("asideError").toString(), QString());
        QCOMPARE(later.recordsError(), QString());
        QCOMPARE(later.state(), QStringLiteral("unknown"));
        QCOMPARE(chain().accepted.size(), 1);
    }

    // Fourth review, 2: one bad entry doesn't take the good ones on its line with it.
    void aBadEntryLeavesTheOthersOfItsLine_data()
    {
        QTest::addColumn<QByteArray>("bad");
        QTest::newRow("among those given up") << QByteArray("\"givenUp\":[{\"kind\":\"mint\"}],");
        QTest::newRow("instead of a list") << QByteArray("\"givenUp\":7,");
    }
    void aBadEntryLeavesTheOthersOfItsLine()
    {
        QFETCH(QByteArray, bad);
        chain().includeAtOnce = false;
        {
            App app(*logos);
            app.start(app.agreed("mint", 0, 50));
            QTRY_COMPARE(chain().accepted.size(), 1);
            QTest::qWait(50);
        }
        QByteArray text = contents(notesFile());
        QVERIFY(text.contains("\"open\":"));
        overwrite(text.replace("\"open\":", bad + "\"open\":"));
        App again(*logos);
        QCOMPARE(again.recordsError(), QStringLiteral("records_damaged"));
        QMetaObject::invokeMethod(again.backend.get(), "setRecordsAside");
        QCOMPARE(again.recordsError(), QString());
        QCOMPARE(again.state(), QStringLiteral("unknown"));
        QCOMPARE(again.start(again.agreed("mint", 0, 50)), QStringLiteral("operation_unresolved"));
        QCOMPARE(chain().accepted.size(), 1);
    }

    // Third review, 5.
    void settingNotesAsideWaitsForOtherCopiesAndLooksAgain()
    {
        chain().includeAtOnce = false;
        App app(*logos);
        app.start(app.agreed("mint", 0, 50));
        QTRY_COMPARE(notes().size(), 1);
        QTRY_VERIFY(notes().first().contains("tx0"));
        app.backend.reset();
        const QByteArray good = contents(notesFile());
        overwrite("{");
        App second(*logos);
        QCOMPARE(second.recordsError(), QStringLiteral("records_damaged"));
        // While another copy writes, nothing is moved.
        {
            QLockFile other(notesFile() + QStringLiteral(".lock"));
            QVERIFY(other.lock());
            QVERIFY(QMetaObject::invokeMethod(second.backend.get(), "setRecordsAside"));
            QCOMPARE(contents(notesFile()), QByteArray("{"));
            QCOMPARE(second.backend->property("asideError").toString(), QStringLiteral("records_busy"));
        }
        // It put the notes right.
        overwrite(good);
        QVERIFY(QMetaObject::invokeMethod(second.backend.get(), "setRecordsAside"));
        QCOMPARE(contents(notesFile()), good);
        QVERIFY(damagedFiles().isEmpty());
        QCOMPARE(second.state(), QStringLiteral("unknown"));
    }

    void theSlowerOfTwoCopiesHearsWhyItSentNothing()
    {
        chain().includeAtOnce = false;
        App first(*logos);
        App second(*logos);
        const QVariantMap theirs = second.agreed("mint", 0, 50);
        // The other copy writes its note after this one looked, and before it writes its own.
        chain().beforeNote = [&] {
            QCOMPARE(second.start(theirs), QString());
            QTRY_COMPARE(chain().accepted.size(), 1);
        };
        QCOMPARE(first.start(first.agreed("mint", 0, 50)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(first.state(), QStringLiteral("failed"), 5000);
        QCOMPARE(first.error(), QStringLiteral("records_taken"));
        QCOMPARE(chain().accepted.size(), 1);
    }

    // Fifth review, 6: the user stops waiting in one copy, and another copy runs the action.
    void stoppingInOneCopyStopsTheOther_data()
    {
        QTest::addColumn<bool>("includedFirst");
        QTest::newRow("before it is included") << false;
        QTest::newRow("after it is included and before the other copy saw it") << true;
    }
    void stoppingInOneCopyStopsTheOther()
    {
        QFETCH(bool, includedFirst);
        chain().includeAtOnce = false;
        App first(*logos);
        QCOMPARE(first.start(first.agreedClose(100)), QString());
        QTRY_COMPARE(chain().accepted.size(), 1);
        App second(*logos);
        QTRY_COMPARE(second.state(), QStringLiteral("unknown"));
        QTRY_VERIFY(second.backend->flow().value(QStringLiteral("canStopWaiting")).toBool());
        // No event runs from here, so the first copy doesn't see it before the second stops.
        if (includedFirst)
            chain().includePending();
        second.backend->stopWaiting();
        if (!includedFirst) {
            QCOMPARE(second.earlier(), 1);
            chain().includePending();
        }
        QTRY_COMPARE(first.state(), QStringLiteral("failed"));
        QCOMPARE(first.error(), QStringLiteral("stopped_elsewhere"));
        QTest::qWait(300);
        QCOMPARE(chain().accepted.size(), 1);
        QVERIFY(chain().positions.contains(ME));
        // It is the user's to go on with, in either copy.
        second.backend->refreshProtocol();
        QCOMPARE(second.earlier(), 0);
        chain().includeAtOnce = true;
        first.backend->refreshProtocol();
        QCOMPARE(first.start(first.agreedClose(0)), QString());
        QTRY_COMPARE(first.state(), QStringLiteral("done"));
        QVERIFY(!chain().positions.contains(ME));
    }
    // The step the other copy has sent by then is shown, and is the last one it sends.
    void stoppingTooLateShowsWhatTheOtherCopySent()
    {
        chain().includeAtOnce = false;
        App first(*logos);
        QCOMPARE(first.start(first.agreedClose(100)), QString());
        QTRY_COMPARE(chain().accepted.size(), 1);
        App second(*logos);
        // Slow enough to be behind the first.
        second.backend->findChild<OperationFlow*>()->pollMilliseconds = 200;
        QTRY_VERIFY(second.backend->flow().value(QStringLiteral("canStopWaiting")).toBool());
        chain().includePending();
        QTRY_COMPARE(chain().accepted.size(), 2);
        QTest::qWait(50);
        second.backend->stopWaiting();
        QCOMPARE(second.state(), QStringLiteral("unknown"));
        QCOMPARE(second.backend->flow().value(QStringLiteral("current")).toInt(), 1);
        chain().includePending();
        QTRY_COMPARE(first.error(), QStringLiteral("stopped_elsewhere"));
        QCOMPARE(chain().accepted.size(), 2);
    }
    // Fifth review, 2: no answer before the send is not a lost answer to the send.
    void aCheckWithoutAnAnswerSentNothing()
    {
        chain().includeAtOnce = false;
        chain().positions.remove(ME);
        App app(*logos);
        QCOMPARE(app.start(app.agreed("open", 300, 100)), QString());
        QTRY_COMPARE(chain().accepted.size(), 1);
        chain().onPreview = [] { return QVariantMap(); };
        chain().includePending();
        QTRY_COMPARE(app.state(), QStringLiteral("failed"));
        QCOMPARE(app.error(), QStringLiteral("check_unanswered"));
        QCOMPARE(chain().accepted.size(), 1);
        QVERIFY(notes().isEmpty());
        // Nor at the click.
        chain().onPreview = nullptr;
        const QVariantMap mint = app.agreed("mint", 0, 50);
        chain().onPreview = [] { return QVariantMap(); };
        QCOMPARE(app.start(mint), QStringLiteral("check_unanswered"));
        QCOMPARE(app.backend->previewOperation(mint).value(QStringLiteral("error")).toString(),
                 QStringLiteral("account_read_failed"));
        chain().onPreview = nullptr;
        chain().includeAtOnce = true;
        QCOMPARE(app.start(mint), QString());
        QTRY_COMPARE(app.state(), QStringLiteral("done"));
        QCOMPARE(chain().accepted.size(), 2);
    }
    // Fifth review, 5: the account for the stablecoin can take blocks too.
    void aMintAfterItsAccountIsCheckedAgain()
    {
        chain().includeAtOnce = false;
        chain().hasStablecoin = false;
        App app(*logos);
        QVariantMap request = app.question("mint", 0, 50);
        request.remove(QStringLiteral("userStablecoinHoldingId"));
        request[QStringLiteral("shown")]
            = app.backend->previewOperation(request).value(QStringLiteral("preview")).toMap();
        QCOMPARE(app.start(request), QString());
        QTRY_COMPARE(chain().accepted.size(), 1);
        chain().minimumRatio = 400;
        chain().includePending();
        QTRY_COMPARE(app.state(), QStringLiteral("failed"));
        QCOMPARE(app.error(), QStringLiteral("position_undercollateralized"));
        QCOMPARE(chain().accepted.size(), 1);
    }

    // Third review, 2: a second account would be made for a stablecoin the user holds.
    void withUnreadTokenAccountsAMintMakesNoSecondOne_data()
    {
        QTest::addColumn<QString>("operation");
        QTest::newRow("mint") << QStringLiteral("mint");
        QTest::newRow("open") << QStringLiteral("open");
    }
    void withUnreadTokenAccountsAMintMakesNoSecondOne()
    {
        QFETCH(QString, operation);
        chain().holdingsUnread = true;
        App app(*logos);
        const auto start = [&] {
            const bool opening = operation == QStringLiteral("open");
            QVariantMap request = app.question(operation.toLatin1().constData(), opening ? 300 : 0, 50);
            if (opening)
                request[QStringLiteral("ownerId")] = QStringLiteral("new");
            request.remove(QStringLiteral("userStablecoinHoldingId"));
            request[QStringLiteral("shown")]
                = app.backend->previewOperation(request).value(QStringLiteral("preview")).toMap();
            return app.start(request);
        };
        QCOMPARE(start(), QStringLiteral("holdings_unread"));
        QTest::qWait(50);
        QCOMPARE(chain().accepted.size(), 0);
        // It looks again by itself, and finds the account.
        chain().holdingsUnread = false;
        QCOMPARE(start(), QStringLiteral("holding_found"));
        QCOMPARE(app.backend->stablecoinHoldings().size(), 1);
        QCOMPARE(chain().accepted.size(), 0);
        // Really none: then one is made.
        chain().hasStablecoin = false;
        QCOMPARE(start(), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 9000);
        QCOMPARE(chain().accepted.at(chain().accepted.size() - 2).step, QStringLiteral("holding"));
    }

    // Third review, 1: what the preview says depends on when it is asked.
    void aRepaymentTheFeeOutgrewIsRefusedAndTheNextOneGoesThrough()
    {
        chain().secondsPerUnit = 10;
        chain().minimumDebt = 20;
        App app(*logos);
        // Offered for ten minutes: 100 of debt and 60 of fee.
        const QVariantMap old = app.agreed("repay", 0, 160);
        chain().now = 470;
        QVariantMap answer = app.backend->startOperation(app.limited(app.agreed("repay", 0, 160)));
        QCOMPARE(answer.value(QStringLiteral("error")).toString(), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 9000);
        QCOMPARE(chain().positions[ME].debt, 0);
        // Later than that it is refused before anything is sent, and says what broke.
        chain().positions[ME].debt = 100;
        chain().now = 500;
        const int sent = int(chain().accepted.size());
        answer = app.backend->startOperation(old);
        QCOMPARE(answer.value(QStringLiteral("error")).toString(), QStringLiteral("preview_changed"));
        QCOMPARE(answer.value(QStringLiteral("preview")).toMap().value(QStringLiteral("violationLater")).toString(),
                 QStringLiteral("debt_below_minimum"));
        QCOMPARE(chain().accepted.size(), sent);
    }

    void aSecondCopyOfTheAppSeesWhatTheFirstSent()
    {
        chain().includeAtOnce = false;
        App first(*logos);
        App second(*logos);
        QCOMPARE(first.start(first.agreed("mint", 0, 50)), QString());
        QTRY_COMPARE(chain().accepted.size(), 1);
        QTest::qWait(50);
        const auto before = notes();
        QCOMPARE(second.start(second.agreed("mint", 0, 50)), QStringLiteral("operation_unresolved"));
        QCOMPARE(second.state(), QStringLiteral("unknown"));
        QCOMPARE(notes(), before);
        chain().includePending();
        QTRY_COMPARE_WITH_TIMEOUT(first.state(), QStringLiteral("done"), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(second.state(), QStringLiteral("done"), 5000);
        QVERIFY(notes().isEmpty());
    }

    // Second review, C.
    void aTransactionGivenUpOnStaysInSightUntilItIsSettled()
    {
        chain().includeAtOnce = false;
        {
            App app(*logos);
            app.start(app.agreed("mint", 0, 50));
            QTRY_VERIFY(app.backend->flow().value(QStringLiteral("canStopWaiting")).toBool());
            // Also while the module doesn't answer, which is when people give up.
            chain().programInfoFailures = 5;
            QVERIFY(QMetaObject::invokeMethod(app.backend.get(), "stopWaiting"));
            QCOMPARE(app.earlier(), 1);
            QCOMPARE(app.recordsError(), QString());
            chain().programInfoFailures = 0;
            app.backend->refreshProtocol();
            QCOMPARE(app.earlier(), 1);
        }
        App again(*logos);
        QTRY_COMPARE(again.earlier(), 1);
        const QVariantMap shown = again.backend->property("earlierTransactions").toList().first().toMap();
        QCOMPARE(shown.value(QStringLiteral("ownerId")).toString(), ME);
        QCOMPARE(shown.value(QStringLiteral("transactionId")).toString(), QStringLiteral("tx0"));
        QVERIFY(!shown.value(QStringLiteral("mayBeIncluded")).toBool());
        chain().includePending();
        again.backend->refreshProtocol();
        QCOMPARE(again.earlier(), 1);
        QCOMPARE(again.settled(), QStringLiteral("applied"));
        again.seen();
        QCOMPARE(again.earlier(), 0);
        QVERIFY(notes().isEmpty());
    }

    // The wallet sends it after the user stopped waiting, and the user presses again.
    void aLateSendIsShownBeforeTheNextClick_data()
    {
        QTest::addColumn<QString>("operation");
        QTest::addColumn<bool>("privately");
        QTest::addColumn<int>("when");
        const char* whens[] = { "the page knows before the click", "the click finds it out", "the app is restarted" };
        for (const char* operation : { "open", "deposit", "mint", "withdraw", "repay", "close" })
            for (const bool privately : { false, true })
                for (int when = 0; when < 3; ++when)
                    QTest::addRow("%s%s, %s", operation, privately ? " privately" : "", whens[when])
                        << QString::fromLatin1(operation) << privately << when;
    }
    void aLateSendIsShownBeforeTheNextClick()
    {
        QFETCH(QString, operation);
        QFETCH(bool, privately);
        QFETCH(int, when);
        const QString owner = privately ? savings() : ME;
        if (operation == QStringLiteral("open"))
            chain().positions.remove(owner);
        else if (privately)
            chain().positions[owner] = { 300, 40 };
        if (privately)
            chain().funds[owner] = { false, 400, 0, -1 };
        auto app = std::make_unique<App>(*logos);
        const auto ask = [&] {
            const QByteArray name = operation.toLatin1();
            const int collateral = operation == QStringLiteral("open") ? 300 : operation == QStringLiteral("deposit") || operation == QStringLiteral("withdraw") ? 10 : 0;
            const int coins = operation == QStringLiteral("mint") || operation == QStringLiteral("repay") ? 10 : 0;
            return privately ? app->agreedPrivately(name.constData(), collateral, operation == QStringLiteral("close") ? 40 : coins, owner)
                : operation == QStringLiteral("close") ? app->agreedClose(100)
                : app->agreed(name.constData(), collateral, coins);
        };
        chain().includeAtOnce = false;
        chain().walletIsSlow = true;
        QCOMPARE(app->start(ask()), QString());
        QTRY_VERIFY(app->backend->flow().value(QStringLiteral("canStopWaiting")).toBool());
        app->backend->stopWaiting();
        QCOMPARE(app->earlier(), 1);
        QCOMPARE(app->settled(), QString());
        // What the page would send now, had it not heard of anything new.
        QVariantMap click = ask();
        click[QStringLiteral("earlier")] = 1;
        QCOMPARE(chain().accepted.size(), 0);
        chain().wakeWallet();
        chain().includePending();
        QCOMPARE(chain().accepted.size(), 1);
        chain().includeAtOnce = true;
        if (when == 2)
            app = std::make_unique<App>(*logos);
        if (when != 1) {
            app->backend->refreshProtocol();
            QCOMPARE(app->settled(), QStringLiteral("moved"));
        }
        for (int press = 0; press < 3; ++press)
            QCOMPARE(app->start(click), QStringLiteral("earlier_settled"));
        QCOMPARE(app->settled(), QStringLiteral("moved"));
        QVERIFY(!app->first().value(QStringLiteral("followed")).toBool());
        QTest::qWait(60);
        QCOMPARE(chain().accepted.size(), 1);
        // Only once the user has seen it.
        app->seen();
        QCOMPARE(app->earlier(), 0);
        QVERIFY(app->start(click) != QStringLiteral("earlier_settled"));
    }
    void aLaterTransactionMakesItUnclearWhichOneWentThrough()
    {
        App app(*logos);
        chain().walletIsSlow = true;
        QCOMPARE(app.start(app.agreed("mint", 0, 10)), QString());
        QTRY_VERIFY(app.backend->flow().value(QStringLiteral("canStopWaiting")).toBool());
        app.backend->stopWaiting();
        // The wallet never sent it. The user was told that it may still come, and goes on.
        chain().asleep.clear();
        chain().walletIsSlow = false;
        QCOMPARE(app.start(app.agreed("mint", 0, 10)), QString());
        QTRY_COMPARE(app.state(), QStringLiteral("done"));
        app.backend->refreshProtocol();
        QCOMPARE(app.settled(), QStringLiteral("moved"));
        QVERIFY(app.first().value(QStringLiteral("followed")).toBool());
        QCOMPARE(chain().accepted.size(), 1);
    }

    // Third review, 5: included before the app could read the nonces again, so they don't
    // move for it any more.
    void aTransactionIncludedAtOnceIsNotSaidToWait_data()
    {
        QTest::addColumn<bool>("hasId");
        QTest::newRow("without an ID it may have gone through") << false;
        QTest::newRow("with an ID its receipt settles it") << true;
    }
    void aTransactionIncludedAtOnceIsNotSaidToWait()
    {
        QFETCH(bool, hasId);
        App app(*logos);
        chain().receiptsLag = true;
        if (!hasId)
            chain().lostAnswer = QStringLiteral("submission_unknown");
        app.start(app.agreed("mint", 0, 50));
        QTRY_VERIFY(app.backend->flow().value(QStringLiteral("canStopWaiting")).toBool());
        QVERIFY(QMetaObject::invokeMethod(app.backend.get(), "stopWaiting"));
        QCOMPARE(app.earlier(), 1);
        QVERIFY(app.backend->property("earlierTransactions").toList().first().toMap()
                    .value(QStringLiteral("mayBeIncluded")).toBool());
        chain().receiptsLag = false;
        app.backend->refreshProtocol();
        QCOMPARE(app.settled(), hasId ? QStringLiteral("applied") : QString());
    }

    // Second review, E.
    void anAccountWhoseOpeningWasRefusedIsUsedAgain()
    {
        App app(*logos);
        const QString owner = app.backend->prepareOwner();
        const auto open = [&] {
            QVariantMap request = app.question("open", 300, 0);
            request[QStringLiteral("ownerId")] = owner;
            request[QStringLiteral("shown")]
                = app.backend->previewOperation(request).value(QStringLiteral("preview")).toMap();
            return app.start(request);
        };
        chain().refuseNext = QStringLiteral("would_revert");
        QCOMPARE(open(), QString());
        QTRY_COMPARE(app.state(), QStringLiteral("failed"));
        QCOMPARE(app.backend->prepareOwner(), owner);
        QCOMPARE(open(), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 5000);
        QVERIFY(app.backend->prepareOwner() != owner);
    }

    // The network took it, so the account stands in public next to who paid for it.
    void anAccountWhoseOpeningWasRevertedIsNotUsedAgain()
    {
        App app(*logos);
        const QString owner = app.backend->prepareOwner();
        QVariantMap request = app.question("open", 300, 0);
        request[QStringLiteral("ownerId")] = owner;
        request[QStringLiteral("shown")]
            = app.backend->previewOperation(request).value(QStringLiteral("preview")).toMap();
        chain().revertNext = true;
        QCOMPARE(app.start(request), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state() + QLatin1Char(' ') + app.error(), QStringLiteral("failed transaction_reverted"), 9000);
        QVERIFY(app.backend->prepareOwner() != owner);
    }

    // Also without the app's doing: somebody else signed with it, in this session.
    void anAccountThatSignedMeanwhileIsNotUsed()
    {
        App app(*logos);
        const QString owner = app.backend->prepareOwner();
        ++chain().nonces[owner];
        const QString other = app.backend->prepareOwner();
        QVERIFY(!other.isEmpty() && other != owner);
        QCOMPARE(app.backend->prepareOwner(), other);
    }

    // A wallet from its phrase makes an account again that it had before, perhaps for a private position.
    void anAddedAccountWasNeverUsedOrIsAskedAbout()
    {
        App app(*logos);
        const auto next = [](int more) { return QStringLiteral("fresh%1").arg(walletAccountsCreated + more); };
        const QString old = next(1), fresh = next(2);
        chain().nonces[old] = 3;
        QVERIFY(app.backend->createAccountPublic().endsWith(fresh));
        const auto agreed = [&](const QString& id) {
            const auto opened = logos->stablecoin_module.book().read().opened;
            return std::count(opened.begin(), opened.end(), id.toStdString()) > 0;
        };
        QVERIFY(agreed(fresh) && !agreed(old));
        // Nobody can tell now: it is there, and the person is asked when it is used.
        chain().sequencerDown = true;
        const QString unknown = next(1);
        QVERIFY(app.backend->createAccountPublic().endsWith(unknown));
        QVERIFY(!agreed(unknown));
    }

    // Each start of the app used to leave an unused account behind, and a restore stops at a row of 32.
    void anUnusedAccountIsUsedByTheNextRun()
    {
        const auto made = [this] { App app(*logos); return app.backend->prepareOwner(); };
        const QString owner = made();
        const int accounts = walletAccountsCreated;
        for (int run = 0; run < 40; ++run)
            QCOMPARE(made(), owner);
        QCOMPARE(walletAccountsCreated, accounts);
        {
            // Two copies at once never share one.
            App first(*logos), second(*logos);
            QCOMPARE(first.backend->prepareOwner(), owner);
            QVERIFY(second.backend->prepareOwner() != owner);
        }
        // Somebody paid to it meanwhile.
        chain().funds[owner].native = 5;
        const QString other = made();
        QVERIFY(other != owner);
        {
            App app(*logos);
            QCOMPARE(app.backend->prepareOwner(), other);
            QVariantMap request = app.question("open", 300, 0);
            request[QStringLiteral("ownerId")] = other;
            request[QStringLiteral("shown")]
                = app.backend->previewOperation(request).value(QStringLiteral("preview")).toMap();
            chain().refuseNext = QStringLiteral("submission_unknown");
            QCOMPARE(app.start(request), QString());
            QTRY_VERIFY(app.state() != QStringLiteral("running"));
            QCOMPARE(app.state() + QLatin1Char(' ') + app.error(), QStringLiteral("unknown submission_unknown"));
        }
        // Perhaps used, so never again.
        QVERIFY(made() != other);
    }

    // The first step is tried out, also the account for the stablecoins, and the others follow from it.
    void aPublicFeeIsForEveryTransaction()
    {
        chain().funds[QStringLiteral("payer")] = { false, 500, -1, -1 };
        App app(*logos);
        const auto fees = [&](const QVariantMap& request) {
            const QVariantMap answer = app.backend->estimateFee(request);
            return QStringList { answer.value(QStringLiteral("error")).toString(), answer.value(QStringLiteral("transactions")).toString(),
                                 answer.value(QStringLiteral("estimatedFee")).toString(), answer.value(QStringLiteral("fees")).toString() };
        };
        QCOMPARE(fees(app.question("deposit", 10, 0)), (QStringList { {}, QStringLiteral("1"), QStringLiteral("5"), {} }));
        // 5 for repaying as tried out, and for the others their gas by the price, 2.
        QCOMPARE(fees(app.agreedClose(100)), (QStringList { {}, QStringLiteral("3"), QStringLiteral("5"), QString::number(5 + 2 * (103757 + 18632)) }));
        QVariantMap first = app.question("mint", 0, 10);
        first.remove(QStringLiteral("userStablecoinHoldingId"));
        const QStringList both = fees(first);
        QCOMPARE(both.at(0), QString());
        QCOMPARE(both.at(1), QStringLiteral("2"));
        QVERIFY(both.at(2).toInt() > 0);
        QCOMPARE(both.at(3).toInt(), both.at(2).toInt() + 2 * 247660);
        QCOMPARE(chain().accepted.size(), 0);
    }

    // What the page calls the most is the sum of the limits that are signed.
    void noPublicStepCostsMoreThanWasShown()
    {
        App app(*logos);
        QVariantMap closing = app.agreedClose(100);
        const QVariantMap shown = app.backend->estimateFee(closing);
        closing = app.priced(closing);
        QCOMPARE(app.start(closing), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 9000);
        // Half as much again as the least that the network takes for the first.
        QCOMPARE(chain().limits, (QStringList { QStringLiteral("9"), QString::number(3 * 103757), QString::number(3 * 18632) }));
        qulonglong all = 0;
        for (const QString& limit : std::as_const(chain().limits)) all += limit.toULongLong();
        QCOMPARE(shown.value(QStringLiteral("most")).toString(), QString::number(all));
        // The account for the stablecoins has one as well.
        chain().hasStablecoin = false;
        chain().limits.clear();
        QVariantMap first = app.question("open", 300, 50);
        first[QStringLiteral("ownerId")] = QStringLiteral("new");
        first.remove(QStringLiteral("userStablecoinHoldingId"));
        first[QStringLiteral("shown")] = app.backend->previewOperation(first).value(QStringLiteral("preview")).toMap();
        QCOMPARE(app.start(app.priced(first)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 9000);
        QCOMPARE(chain().limits, (QStringList { QStringLiteral("9"), QString::number(3 * 42465), QString::number(3 * 247660) }));
    }
    void nothingIsSentWithoutALimit()
    {
        App app(*logos);
        QVariantMap request = app.agreed("mint", 0, 50);
        request[QStringLiteral("agreedFee")] = QVariantMap { { QStringLiteral("estimatedFee"), QStringLiteral("5") } };
        QCOMPARE(app.start(request), QStringLiteral("fee_rose"));
        // The sender can't smuggle one in beside the price that was shown.
        request[QStringLiteral("limits")] = QVariantMap { { QStringLiteral("mint"), QStringLiteral("9") } };
        QCOMPARE(app.start(request), QStringLiteral("fee_rose"));
        QCOMPARE(chain().accepted.size(), 0);
        // And a trial that doesn't say what it can cost is no estimate.
        chain().gasPrice = 0;
        QCOMPARE(app.backend->estimateFee(app.question("deposit", 10, 0)).value(QStringLiteral("error")).toString(),
                 QStringLiteral("account_read_failed"));
    }

    // The lez_core that Logos published signs nothing. Said at the estimate, before any proof.
    void aWalletModuleThatCannotSignIsSaidAtTheEstimate()
    {
        const QString own = savings();
        const QString why = QStringLiteral("wallet_cannot_sign");
        const auto error = [](const QVariantMap& result) { return result.value(QStringLiteral("error")).toString(); };
        chain().funds[QStringLiteral("payer")] = { false, 500, -1, -1 };
        App app(*logos);
        // The program's own refusal stays what it is, and so does a network that is away.
        chain().trialReverts = true;
        QVERIFY(app.backend->estimateFee(app.question("deposit", 10, 0)).value(QStringLiteral("wouldRevert")).toBool());
        chain().trialReverts = false;
        chain().trialFails = true;
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QStringLiteral("private_estimate_failed"));
        chain().trialFails = false;
        chain().cannotSign = true;
        QCOMPARE(error(app.backend->estimateFee(app.question("deposit", 10, 0))), why);
        const QVariantMap request = app.agreedPrivately("open", 300, 0, own);
        QCOMPARE(error(app.backend->estimateFee(request)), why);
        QCOMPARE(app.start(request), why);
        QCOMPARE(chain().proofs, 0);
        QCOMPARE(chain().accepted.size(), 0);
    }

    // An ordinary public account stays one: looking at a move, or one that fails, keeps nothing
    // of it apart.
    void movingFromAPublicAccountDoesNotTakeItOutOfUse()
    {
        savings();
        chain().funds[QStringLiteral("payer")] = { false, 500, 300, -1 };
        const QVariantMap request { { QStringLiteral("operation"), QStringLiteral("hide") }, { QStringLiteral("ownerId"), QStringLiteral("payer") },
                                    { QStringLiteral("assets"), QStringList { QStringLiteral("collateral") } },
                                    { QStringLiteral("fromPrivate"), true } };
        const auto payer = [](App& app) { return app.backend->property("feePayerId").toString(); };
        App app(*logos);
        QTRY_COMPARE(payer(app), QStringLiteral("payer"));
        const int accounts = walletAccountsCreated;
        const QVariantMap priced = app.priced(request);
        QCOMPARE(walletAccountsCreated, accounts);
        QVERIFY(app.noNotes());
        chain().refuseNext = QStringLiteral("private_trial_failed");
        QCOMPARE(app.start(priced), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 20000);
        // Where the collateral goes, and where fees come back to. Nothing for stablecoins.
        QCOMPARE(walletAccountsCreated, accounts + 2);
        app.backend->refreshProtocol();
        QCOMPARE(payer(app), QStringLiteral("payer"));
        QCOMPARE(app.start(app.priced(request)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 20000);
        QCOMPARE(walletAccountsCreated, accounts + 2);
        // The module puts its note away right after the app says that it is done.
        QTRY_VERIFY(app.noNotes());
        QCOMPARE(payer(app), QStringLiteral("payer"));
    }

    // Trying a move out takes a private account to move to. Without one it is made once.
    void tenLooksAtAMoveMakeOneAccount()
    {
        chain().funds[QStringLiteral("payer")] = { false, 500, 300, -1 };
        // The wallet lists an account it has just made with nothing on it.
        chain().beforeFunds = [this] {
            for (int made = 1; made <= walletAccountsCreated; ++made)
                chain().funds[QStringLiteral("fresh%1").arg(made)].hidden = true;
        };
        App app(*logos);
        const int accounts = walletAccountsCreated;
        for (int look = 0; look < 10; ++look) {
            const QVariantMap answer = app.backend->estimateFee({ { QStringLiteral("operation"), QStringLiteral("hide") },
                { QStringLiteral("ownerId"), QStringLiteral("payer") }, { QStringLiteral("assets"), QStringList { QStringLiteral("collateral") } },
                { QStringLiteral("fromPrivate"), true } });
            QCOMPARE(answer.value(QStringLiteral("status")).toString(), QStringLiteral("ok"));
        }
        QCOMPARE(walletAccountsCreated, accounts + 1);
    }

    // It has had money from private accounts. Public collateral would tie the two together.
    void anOpeningFromPrivateAccountsIsNotFinishedFromPublicOnes()
    {
        const QString own = savings();
        App app(*logos);
        chain().beforeSend = [this] {
            if (chain().accepted.size() == 1) chain().refuseNext = QStringLiteral("wallet_submission_failed");
        };
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 20000);
        chain().beforeSend = nullptr;
        QCOMPARE(chain().accepted.size(), 1);
        QVariantMap request = app.question("open", 300, 0);
        request[QStringLiteral("ownerId")] = own;
        request[QStringLiteral("shown")] = app.backend->previewOperation(request).value(QStringLiteral("preview")).toMap();
        QCOMPARE(app.start(request), QStringLiteral("opening_is_private"));
        QCOMPARE(chain().accepted.size(), 1);
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 20000);
    }

    // The node that was asked doesn't know of the last step yet. Believed, it would be done twice.
    void aStepIsNotDoneAgainOnAnOldRead()
    {
        const QString own = savings();
        walletOthers[QStringLiteral("more")] = false;
        chain().funds[QStringLiteral("more")] = { true, 0, 500, -1 };
        App app(*logos);
        const QVariantMap request = app.agreedPrivately("open", 900, 0, own);
        chain().beforeSend = [this] { if (chain().accepted.size() == 2) chain().goStale(5); };
        QCOMPARE(app.start(request), QString());
        QTRY_VERIFY_WITH_TIMEOUT(app.state() != QStringLiteral("running"), 30000);
        QCOMPARE(app.error(), QString());
        QCOMPARE(chain().accepted.size(), 5);
        QCOMPARE(chain().staleReads, 0);
        QCOMPARE(chain().positions[own].collateral, 900);
        QCOMPARE(chain().funds[own].collateral, 0);
        QCOMPARE(total(&FakeChain::Funds::collateral, true), 300);
    }

    void aPositionWithoutItsStablecoinsCanStaySo()
    {
        const QString own = savings();
        App app(*logos);
        chain().beforeSend = [this] {
            if (!chain().accepted.isEmpty() && chain().accepted.last().step == QStringLiteral("open"))
                chain().refuseNext = QStringLiteral("wallet_submission_failed");
        };
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 100, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 30000);
        chain().beforeSend = nullptr;
        app.backend->refreshProtocol();
        const auto begun = [&] { return app.backend->privateFunds().value(QStringLiteral("unfinished")).toList(); };
        QTRY_COMPARE(begun().size(), 1);
        QVERIFY(begun().first().toMap().value(QStringLiteral("hasPosition")).toBool());
        QVERIFY(app.backend->dismissUnfinished(own));
        QTRY_VERIFY(begun().isEmpty());
        // Still known for what it is.
        QCOMPARE(app.backend->privateFunds().value(QStringLiteral("owners")).toStringList(), QStringList { own });
    }

    // The module takes each request's id once. Pressing again must not meet an id it has seen.
    void aRefusedPrivateStepCanBePressedAgain()
    {
        const QString own = savings();
        App app(*logos);
        chain().refuseNext = QStringLiteral("private_trial_failed");
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 20000);
        QCOMPARE(app.error(), QStringLiteral("private_trial_failed"));
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 20000);
        QCOMPARE(chain().positions[own].collateral, 300);
        const QStringList ids = chain().submissionIds;
        QVERIFY(ids.size() > 2 && !ids.contains(QString()));
        QCOMPARE(QSet<QString>(ids.cbegin(), ids.cend()).size(), ids.size());
    }

    // Finding 7: the last transaction is in every read, but the position looks the same.
    void aTransactionThatChangesNothingDoesNotLockThePage()
    {
        App app(*logos);
        app.start(app.agreed("deposit", 0, 0));
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 9000);
        QTRY_COMPARE(app.backend->behindOwnerId(), QString());
    }

    void readsThatStayOldStopLockingThePage()
    {
        App app(*logos);
        chain().freezeReads();
        app.start(app.agreed("mint", 0, 50));
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 9000);
        QCOMPARE(app.backend->behindOwnerId(), ME);
        QTRY_VERIFY(app.backend->property("behindExpired").toBool());
        chain().readsAreOld = false;
        app.backend->refreshProtocol();
        QCOMPARE(app.backend->behindOwnerId(), QString());
        QVERIFY(!app.backend->property("behindExpired").toBool());
    }

    // Finding 8.
    void holdingsThatCannotBeReadAreNotAnEmptyWallet()
    {
        chain().holdingsUnread = true;
        App app(*logos);
        QVERIFY(!app.backend->property("holdingsError").toString().isEmpty());
        chain().holdingsUnread = false;
        app.backend->refreshProtocol();
        QCOMPARE(app.backend->property("holdingsError").toString(), QString());
        QCOMPARE(app.backend->stablecoinHoldings().size(), 1);
        // One bad read later keeps what is known.
        chain().holdingsUnread = true;
        app.backend->refreshProtocol();
        QCOMPARE(app.backend->stablecoinHoldings().size(), 1);
        QVERIFY(!app.backend->property("holdingsError").toString().isEmpty());
    }

    // The wallet that deployed the program owns the program's address, which holds 0 stablecoins.
    void theProgramsOwnAddressIsNobodysTokenAccount()
    {
        chain().hasStablecoin = false;
        chain().emptyStablecoin = { QStringLiteral("program") };
        App app(*logos);
        QCOMPARE(app.backend->stablecoinHoldings().size(), 0);
        QCOMPARE(app.backend->property("holdingsError").toString(), QString());
        // So an opening isn't asked about it, and makes an account of its own for what it mints.
        chain().emptyStablecoin = { QStringLiteral("program"), QStringLiteral("mine") };
        app.backend->refreshProtocol();
        QCOMPARE(app.backend->stablecoinHoldings().size(), 1);
        QCOMPARE(app.backend->stablecoinHoldings().first().toMap().value(QStringLiteral("id")).toString(), QStringLiteral("mine"));
    }

    // A failed read of the protocol alone changes nothing about the token accounts.
    void anUnreadProtocolKeepsTheTokenAccounts()
    {
        App app(*logos);
        QCOMPARE(app.backend->stablecoinHoldings().size(), 1);
        chain().protocolDown = true;
        app.backend->refreshProtocol();
        QVERIFY(!app.backend->property("protocolError").toString().isEmpty());
        QCOMPARE(app.backend->stablecoinHoldings().size(), 1);
    }

    // Seen live after an outage: the list was empty and called complete.
    void anOutageIsNotAnEmptyWallet()
    {
        App app(*logos);
        chain().sequencerDown = true;
        chain().unreadHoldings = 99;
        app.backend->refreshProtocol();
        QCOMPARE(app.backend->stablecoinHoldings().size(), 1);
        QCOMPARE(app.backend->collateralHoldings().size(), 1);
        QVERIFY(!app.backend->property("holdingsError").toString().isEmpty());
        chain().sequencerDown = false;
        chain().unreadHoldings = 0;
        app.backend->refreshProtocol();
        QCOMPARE(app.backend->property("holdingsError").toString(), QString());
        // Down for that one list only.
        chain().unreadHoldings = 1;
        app.backend->refreshProtocol();
        QCOMPARE(app.backend->stablecoinHoldings().size(), 1);
        QVERIFY(!app.backend->property("holdingsError").toString().isEmpty());
        // Really gone, as on a network that was reset.
        chain().hasStablecoin = false;
        app.backend->refreshProtocol();
        QCOMPARE(app.backend->stablecoinHoldings().size(), 0);
        QCOMPARE(app.backend->property("holdingsError").toString(), QString());
    }

    // A module that hangs takes 20 seconds for each call, and the app's notes wait behind it.
    void aSilentModuleIsNotAskedOnceMore()
    {
        App app(*logos);
        chain().protocolDown = true;
        chain().unreadHoldings = 99;
        const int before = chain().holdingQuestions;
        app.backend->refreshProtocol();
        QCOMPARE(chain().holdingQuestions, before);
        QCOMPARE(app.backend->stablecoinHoldings().size(), 1);
        QVERIFY(!app.backend->property("holdingsError").toString().isEmpty());
    }

    // The same when the app starts during it: no second account for the stablecoin.
    void aMintAfterAnOutageMakesNoSecondAccount()
    {
        chain().unreadHoldings = 1;
        App app(*logos);
        QVariantMap request = app.question("mint", 0, 50);
        request.remove(QStringLiteral("userStablecoinHoldingId"));
        request[QStringLiteral("shown")]
            = app.backend->previewOperation(request).value(QStringLiteral("preview")).toMap();
        QCOMPARE(app.start(request), QStringLiteral("holding_found"));
        QTest::qWait(50);
        QCOMPARE(chain().accepted.size(), 0);
    }

    // Fifth review, 3: the connection comes and goes, so the reads of the token accounts fail
    // and everything around them works.
    void aFlappingConnectionMakesNoSecondAccount()
    {
        chain().unreadHoldings = 99;
        App app(*logos);
        QVariantMap request = app.question("mint", 0, 50);
        request.remove(QStringLiteral("userStablecoinHoldingId"));
        request[QStringLiteral("shown")]
            = app.backend->previewOperation(request).value(QStringLiteral("preview")).toMap();
        for (int press = 0; press < 3; ++press)
            QCOMPARE(app.start(request), QStringLiteral("holdings_unread"));
        QTest::qWait(300);
        QCOMPARE(chain().accepted.size(), 0);
        chain().unreadHoldings = 0;
        QCOMPARE(app.start(request), QStringLiteral("holding_found"));
    }

    // Fifth review, 4: the timer's refresh is on its way when the transaction lands, and comes
    // back after the one that follows it.
    void anOlderRefreshDoesNotReplaceANewerOne()
    {
        chain().includeAtOnce = false;
        App app(*logos);
        QCOMPARE(app.start(app.agreed("mint", 0, 50)), QString());
        QTRY_VERIFY(app.backend->flow().value(QStringLiteral("canStopWaiting")).toBool());
        chain().duringPositions = [&] {
            chain().includePending();
            QTRY_COMPARE(app.state(), QStringLiteral("done"));
        };
        app.backend->refreshProtocol();
        QCOMPARE(app.state(), QStringLiteral("done"));
        const QVariantMap standing = app.backend->property("positions").toList().value(0).toMap()
                                         .value(QStringLiteral("standing")).toMap();
        QCOMPARE(standing.value(QStringLiteral("normalizedDebtAmount")).toString(), QStringLiteral("150"));
        QCOMPARE(app.backend->behindOwnerId(), QString());
        QVERIFY(app.backend->positionsLoaded());
        // The same for the token accounts.
        chain().duringHoldings = [&] {
            chain().hasStablecoin = false;
            app.backend->refreshProtocol();
        };
        app.backend->refreshProtocol();
        QCOMPARE(app.backend->stablecoinHoldings().size(), 0);
    }

    // Fifth review, 8: the shared wallet picks another payer when a balance wasn't read.
    void anUnreadPayerIsNotReplaced_data()
    {
        QTest::addColumn<bool>("chosen");
        QTest::newRow("chosen by the user") << true;
        QTest::newRow("shown so far") << false;
    }
    void anUnreadPayerIsNotReplaced()
    {
        QFETCH(bool, chosen);
        walletMeFunded = true;
        App app(*logos);
        QCOMPARE(app.backend->feePayerId(), QStringLiteral("payer"));
        if (chosen)
            QVERIFY(app.backend->setFeePayer(QStringLiteral("payer")));
        walletPayerUnread = true;
        app.backend->refreshBalances();
        QCOMPARE(app.backend->feePayerId(), QStringLiteral("payer"));
        QCOMPARE(app.start(app.agreed("deposit", 10, 0)), QStringLiteral("fee_payer_unread"));
        QCOMPARE(app.backend->estimateFee(app.question("deposit", 10, 0)).value(QStringLiteral("error")).toString(),
                 QStringLiteral("fee_payer_unread"));
        // Read again: it pays as before.
        walletPayerUnread = false;
        app.backend->refreshBalances();
        QCOMPARE(app.start(app.agreed("deposit", 10, 0)), QString());
        QTRY_COMPARE(app.state(), QStringLiteral("done"));
        QCOMPARE(chain().nonces.value(QStringLiteral("payer")), 4);
        // The user can still say that another one pays.
        walletPayerUnread = true;
        app.backend->refreshBalances();
        QVERIFY(app.backend->setFeePayer(ME));
        QCOMPARE(app.backend->feePayerId(), ME);
        QCOMPARE(app.start(app.agreed("deposit", 10, 0)), QString());
        QTRY_COMPARE(app.state(), QStringLiteral("done"));
    }

    // Sixth review, 3: the balances are read while the app checks what the user pressed.
    void thePayerIsTheOneShownAtTheClick_data()
    {
        QTest::addColumn<bool>("unread");
        QTest::addColumn<QString>("says");
        QTest::newRow("its balance can't be read any more") << true << QStringLiteral("fee_payer_unread");
        QTest::newRow("another account has more now") << false << QStringLiteral("fee_payer_changed");
    }
    void thePayerIsTheOneShownAtTheClick()
    {
        QFETCH(bool, unread);
        QFETCH(QString, says);
        App app(*logos);
        QCOMPARE(app.backend->feePayerId(), QStringLiteral("payer"));
        const QVariantMap request = app.agreed("deposit", 10, 0);
        chain().onPreview = [&] {
            (unread ? walletPayerUnread : walletMeRich) = true;
            app.backend->refreshBalances();
            chain().onPreview = nullptr;
            return logos->stablecoin_module.previewOperation(request);
        };
        QCOMPARE(app.start(request), says);
        QTest::qWait(50);
        QCOMPARE(chain().accepted.size(), 0);
        QVERIFY(notes().isEmpty());
        // Shown and agreed to.
        walletPayerUnread = false;
        app.backend->refreshBalances();
        QCOMPARE(app.backend->feePayerId(), unread ? QStringLiteral("payer") : ME);
        QCOMPARE(app.start(app.agreed("deposit", 10, 0)), QString());
        QTRY_COMPARE(app.state(), QStringLiteral("done"));
    }

    // Sixth review, 4: an account that can never be read, beside those the app needs.
    void anUnreadAccountDoesNotBlockTheOthers_data()
    {
        QTest::addColumn<QString>("operation");
        for (const char* operation : { "deposit", "withdraw", "repay", "mint", "close" })
            QTest::newRow(operation) << QString::fromLatin1(operation);
    }
    void anUnreadAccountDoesNotBlockTheOthers()
    {
        QFETCH(QString, operation);
        chain().unreadTokenAccounts = { QStringLiteral("broken") };
        App app(*logos);
        QCOMPARE(app.backend->property("holdingsError").toString(), QStringLiteral("holdings_incomplete"));
        QCOMPARE(app.backend->collateralHoldings().size(), 1);
        QCOMPARE(app.backend->stablecoinHoldings().size(), 1);
        const bool collateral = operation == QStringLiteral("deposit") || operation == QStringLiteral("withdraw");
        QCOMPARE(app.start(operation == QStringLiteral("close") ? app.agreedClose(100)
                     : app.agreed(operation.toLatin1().constData(), collateral ? 10 : 0, collateral ? 0 : 10)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 9000);
        for (const FakeChain::Sent& sent : chain().accepted)
            QVERIFY(sent.step != QStringLiteral("holding"));
    }

    // The same account can be the one for the stablecoin: then none is made.
    void anIncompleteListMakesNoSecondAccount()
    {
        chain().hasStablecoin = false;
        chain().unreadTokenAccounts = { QStringLiteral("broken") };
        App app(*logos);
        QVariantMap request = app.question("mint", 0, 50);
        request.remove(QStringLiteral("userStablecoinHoldingId"));
        request[QStringLiteral("shown")]
            = app.backend->previewOperation(request).value(QStringLiteral("preview")).toMap();
        QCOMPARE(app.start(request), QStringLiteral("holdings_unread"));
        QTest::qWait(50);
        QCOMPARE(chain().accepted.size(), 0);
        // One that was read is used, whatever else is missing.
        chain().hasStablecoin = true;
        QCOMPARE(app.start(request), QStringLiteral("holding_found"));
        // It can't be read now, and is still there. An account that can be read goes first.
        chain().unreadTokenAccounts = { QStringLiteral("stableHolding"), QStringLiteral("collateralHolding") };
        app.backend->refreshProtocol();
        QCOMPARE(app.backend->stablecoinHoldings().size(), 1);
        QCOMPARE(app.backend->collateralHoldings().size(), 1);
        // Complete, and without it: it is gone.
        chain().hasStablecoin = false;
        chain().unreadTokenAccounts.clear();
        app.backend->refreshProtocol();
        QCOMPARE(app.backend->stablecoinHoldings().size(), 0);
        QCOMPARE(app.backend->property("holdingsError").toString(), QString());
    }

    // Sixth review, 5: the receipt is there, and the reads are still from before the opening.
    void aPositionThatIsNotShownYetIsNotCalledGone()
    {
        chain().positions.remove(ME);
        App app(*logos);
        const QVariantMap request = app.agreed("open", 300, 100);
        chain().freezeReads();
        QCOMPARE(app.start(request), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 9000);
        QCOMPARE(app.error(), QStringLiteral("position_unseen"));
        QCOMPARE(chain().accepted.size(), 1);
        QVERIFY(notes().isEmpty());
        chain().readsAreOld = false;
        app.backend->refreshProtocol();
        QCOMPARE(app.start(app.agreed("mint", 0, 100)), QString());
        QTRY_COMPARE(app.state(), QStringLiteral("done"));
        QCOMPARE(chain().positions[ME].debt, 100);
    }

    // Finding 14.
    void aReceiptNobodyCanGiveIsSaidAtOnce()
    {
        chain().includeAtOnce = false;
        chain().receiptsUnavailable = true;
        App app(*logos);
        app.start(app.agreed("mint", 0, 50));
        QTRY_COMPARE_WITH_TIMEOUT(app.error(), QStringLiteral("receipt_unavailable"), 9000);
        chain().includePending();
        QTRY_COMPARE_WITH_TIMEOUT(app.error(), QStringLiteral("outcome_unreadable"), 5000);
    }

    void anEstimateDoesNotTouchARunningAction()
    {
        chain().includeAtOnce = false;
        App app(*logos);
        app.start(app.agreed("mint", 0, 50));
        app.backend->estimateFee(app.question("withdraw", 10, 0));
        QTRY_COMPARE(chain().accepted.size(), 1);
        QCOMPARE(chain().accepted.first().step, QStringLiteral("mint"));
        QCOMPARE(chain().accepted.first().amount, 50);
    }

    // ---- the private way ---

    void aPrivatePositionOpensAndClosesAndEverythingComesBack()
    {
        const QString own = savings();
        App app(*logos);
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 100, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 30000);
        QCOMPARE(chain().positions[own].collateral, 300);
        QCOMPARE(chain().positions[own].debt, 100);
        QCOMPARE(total(&FakeChain::Funds::collateral, true), 400);
        QCOMPARE(total(&FakeChain::Funds::stablecoin, true), 150);
        // Every step was signed by the position's own account, none by the wallet's payer.
        for (const FakeChain::Sent& sent : std::as_const(chain().accepted)) QCOMPARE(sent.owner, own);
        QTRY_COMPARE(app.note(own).value(QStringLiteral("goal")).toString(), QString());

        QCOMPARE(app.start(app.agreedPrivately("close", 0, 100, own)), QString());
        QTRY_VERIFY_WITH_TIMEOUT(app.state() != QStringLiteral("running"), 40000);
        QVERIFY2(app.error().isEmpty(), QJsonDocument::fromVariant(app.backend->flow()).toJson(QJsonDocument::Compact).constData());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 40000);
        QVERIFY(!chain().positions.contains(own));
        QCOMPARE(total(&FakeChain::Funds::collateral, true), 700);
        QCOMPARE(total(&FakeChain::Funds::stablecoin, true), 50);
        QCOMPARE(total(&FakeChain::Funds::collateral, false), 0);
        QCOMPARE(total(&FakeChain::Funds::stablecoin, false), 0);
        QVERIFY(total(&FakeChain::Funds::native, false) <= FakeChain::FEE);
        QVERIFY(chain().proofs > 0);
        QCOMPARE(chain().unlimited, 0);
    }

    // The application was gone in the middle of a proof. Nothing had been sent, and what had
    // been done before isn't done again.
    void anOpeningCutShortDuringAProofGoesOnWithoutPayingTwice()
    {
        const QString own = savings();
        {
            App app(*logos);
            // The wallet's process ended with the app, before it had sent the third step.
            chain().beforeSend = [this] {
                if (chain().accepted.size() == 2) chain().refuseNext = QStringLiteral("submission_unknown");
            };
            QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
            QTRY_COMPARE(app.state(), QStringLiteral("unknown"));
            chain().beforeSend = nullptr;
            QCOMPARE(chain().accepted.size(), 2);
        }
        const int after = int(chain().accepted.size());
        const int funded = chain().funds[own].native;
        App again(*logos);
        QTRY_COMPARE(again.state(), QStringLiteral("unknown"));
        QCOMPARE(again.start(again.agreedPrivately("open", 300, 0, own)), QStringLiteral("operation_unresolved"));
        QTRY_VERIFY(again.backend->flow().value(QStringLiteral("canStopWaiting")).toBool());
        again.backend->stopWaiting();
        QCOMPARE(again.note(own).value(QStringLiteral("goal")).toString(), QStringLiteral("open"));
        QCOMPARE(again.start(again.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(again.state(), QStringLiteral("done"), 20000);
        QCOMPARE(chain().positions[own].collateral, 300);
        QCOMPARE(total(&FakeChain::Funds::collateral, true), 400);
        QCOMPARE(chain().accepted.size(), after + 2);
        QVERIFY(chain().funds[own].native < funded);
    }

    // Only the app was closed: the module goes on, and tells the next one what came of it.
    void aProofThatGoesOnWithoutTheAppIsFoundAgain()
    {
        const QString own = savings();
        {
            App app(*logos);
            chain().refuseNext = QStringLiteral("submission_unknown");
            QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
            QTRY_COMPARE(app.state(), QStringLiteral("unknown"));
        }
        QVERIFY(!chain().submissionId.isEmpty());
        chain().submission = { { QStringLiteral("state"), QStringLiteral("working") } };
        App again(*logos);
        QTRY_COMPARE(again.error(), QStringLiteral("still_working"));
        QVERIFY(!again.backend->flow().value(QStringLiteral("canStopWaiting")).toBool());
        QCOMPARE(again.start(again.agreedPrivately("open", 300, 0, own)), QStringLiteral("operation_unresolved"));
        // It wasn't sent, and the reason is known.
        chain().submission = { { QStringLiteral("state"), QStringLiteral("ended") },
                               { QStringLiteral("result"), QVariantMap { { QStringLiteral("status"), QStringLiteral("error") },
                                                                         { QStringLiteral("error"), QStringLiteral("fee_payer_short") } } } };
        QTRY_COMPARE(again.state(), QStringLiteral("failed"));
        QCOMPARE(again.error(), QStringLiteral("fee_payer_short"));
        QCOMPARE(chain().accepted.size(), 0);
        QCOMPARE(again.start(again.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(again.state(), QStringLiteral("done"), 20000);
        QCOMPARE(total(&FakeChain::Funds::collateral, true), 400);
    }

    // The answer is lost, and the app closed. Opened again it asks the module and has the transaction.
    void aProofWhoseAnswerWasLostIsTakenUp()
    {
        const QString own = savings();
        {
            App app(*logos);
            chain().duringProof = [this] { logos->stablecoin_module.silent = true; };
            QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
            QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("unknown"), 10000);
        }
        QCOMPARE(chain().accepted.size(), 1);
        logos->stablecoin_module.silent = false;
        App again(*logos);
        QTRY_COMPARE_WITH_TIMEOUT(again.error(), QStringLiteral("interrupted"), 20000);
        QCOMPARE(again.start(again.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(again.state(), QStringLiteral("done"), 20000);
        // The fees given first weren't given twice.
        QCOMPARE(chain().accepted.size(), 4);
        QCOMPARE(total(&FakeChain::Funds::collateral, true), 400);
    }

    // The module knows a transaction, and this app has no note of it. The person is told before it is
    // given up, both have the same nonce, and whichever goes through is named.
    void oneThatThisAppHasNoNoteOfIsGivenUpOnlyWhenAgreed_data()
    {
        QTest::addColumn<bool>("first");
        QTest::newRow("the first one lands") << true;
        QTest::newRow("the second one lands") << false;
    }
    void oneThatThisAppHasNoNoteOfIsGivenUpOnlyWhenAgreed()
    {
        QFETCH(bool, first);
        const QString own = savings();
        chain().includeAtOnce = false;
        {
            App app(*logos);
            QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
            QTRY_COMPARE(app.state(), QStringLiteral("unknown"));
        }
        QCOMPARE(chain().accepted.size(), 1);
        const FakeChain::Sent earlier = chain().pending.takeFirst();
        QVERIFY(QFile::remove(notesFile()));
        App app(*logos);
        auto* flow = app.backend->findChild<OperationFlow*>();
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QStringLiteral("earlier_elsewhere"));
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QStringLiteral("earlier_elsewhere"));
        flow->limitMilliseconds = 1;
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QStringLiteral("earlier_give_up"));
        QCOMPARE(chain().accepted.size(), 1);
        flow->limitMilliseconds = 60000;
        QTest::qWait(5);
        flow->limitMilliseconds = 1;
        const QVariantMap again = app.agreedPrivately("open", 300, 0, own);
        QCOMPARE(app.start(again), QString());
        flow->limitMilliseconds = 60000;
        QTRY_COMPARE(chain().accepted.size(), 2);
        // The same nonce, so only one of them can go through.
        QCOMPARE(chain().accepted.at(1).nonce, earlier.nonce);
        QCOMPARE(chain().accepted.at(1).owner, earlier.owner);
        chain().includeAtOnce = true;
        if (first) {
            chain().pending.clear();
            chain().apply(earlier);
            QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 20000);
            QCOMPARE(app.error(), QStringLiteral("earlier_went_first"));
            QCOMPARE(app.backend->flow().value(QStringLiteral("reason")).toString(), earlier.id);
            // What is left goes on from what the earlier one did, and its fees aren't given again.
            QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        } else {
            chain().includePending();
        }
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 20000);
        int funded = 0;
        for (const auto& [id, outcome] : chain().receipts.asKeyValueRange()) funded += id == earlier.id || id == chain().accepted.at(1).id ? outcome == QStringLiteral("applied") : 0;
        QCOMPARE(funded, 1);
        QCOMPARE(total(&FakeChain::Funds::collateral, true), 400);
    }

    // The module's process was started again during the proof and has forgotten it: nobody knows,
    // and it isn't sent a second time.
    void aModuleThatForgotTheProofLeavesItOpen()
    {
        const QString own = savings();
        App app(*logos);
        chain().duringProof = [this] { logos->stablecoin_module.forgets = true; };
        chain().includeAtOnce = false;
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE(app.state(), QStringLiteral("unknown"));
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QStringLiteral("operation_unresolved"));
        QCOMPARE(chain().accepted.size(), 1);
    }

    // The note says which accounts belong together. What can't be noted isn't begun.
    void nothingIsSentWhileAnotherCopyHoldsTheNotes()
    {
        const QString own = savings();
        App app(*logos);
        const QVariantMap request = app.agreedPrivately("open", 300, 0, own);
        const int other = ::open((logos->stablecoin_module.book().path() + ".lock").c_str(), O_RDWR | O_CREAT, 0600);
        QVERIFY(other >= 0 && ::flock(other, LOCK_EX | LOCK_NB) == 0);
        QCOMPARE(app.start(request), QStringLiteral("records_busy"));
        QCOMPARE(chain().accepted.size(), 0);
        QVERIFY(app.note(own).isEmpty());
        ::close(other);
        QCOMPARE(app.start(request), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 20000);
    }

    // Sent, but the answer never came. It goes through, once.
    void aProvenTransactionWithoutAnAnswerIsNotSentAgain()
    {
        const QString own = savings();
        chain().includeAtOnce = false;
        App app(*logos);
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE(chain().accepted.size(), 1);
        chain().includePending();
        QTRY_COMPARE(chain().accepted.size(), 2);
        chain().lostAnswer = QStringLiteral("submission_unknown");
        chain().includePending();
        QTRY_COMPARE(app.state(), QStringLiteral("unknown"));
        QCOMPARE(chain().accepted.size(), 3);
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QStringLiteral("operation_unresolved"));
        chain().includePending();
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 5000);
        chain().includeAtOnce = true;
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 20000);
        QCOMPARE(chain().accepted.size(), 4);
        QCOMPARE(chain().positions[own].collateral, 300);
        QCOMPARE(total(&FakeChain::Funds::collateral, true), 400);
    }

    // Two that were made for the same place: the network takes one.
    void givenUpOnAndSentAgainOnlyOneGoesThrough()
    {
        const QString own = savings();
        chain().includeAtOnce = false;
        App app(*logos);
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE(chain().accepted.size(), 1);
        QTRY_VERIFY(app.backend->flow().value(QStringLiteral("canStopWaiting")).toBool());
        app.backend->stopWaiting();
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_VERIFY(app.state() == QStringLiteral("unknown") || app.state() == QStringLiteral("failed"));
        QCOMPARE(chain().accepted.size(), 1);
        const int saved = chain().funds[QStringLiteral("saved")].native;
        chain().includePending();
        QVERIFY(chain().funds[QStringLiteral("saved")].native < saved);
        QCOMPARE(chain().nonces[own], 1);
    }

    // The wallet's other account is busy elsewhere; that says nothing about this one.
    void theWalletsPayerDoesNotSettleAPrivateTransaction()
    {
        const QString own = savings();
        chain().includeAtOnce = false;
        chain().receiptsUnavailable = true;
        App app(*logos);
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE(chain().accepted.size(), 1);
        chain().nonces[QStringLiteral("payer")] += 3;
        QTest::qWait(1500);
        QVERIFY(app.state() == QStringLiteral("running") || app.state() == QStringLiteral("unknown"));
        // Its own nonce does.
        ++chain().nonces[own];
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 5000);
        QCOMPARE(chain().accepted.size(), 1);
    }

    // The settings are gone, as on a new computer. The position is found by what is on the
    // chain, and closing still ends in private accounts.
    void withoutItsNoteAPositionStillClosesPrivately()
    {
        const QString own = savings();
        chain().positions[own] = { 300, 40 };
        chain().funds[own] = { false, 200, 0, -1 };
        App app(*logos);
        // Nothing says that it is private, only that it may be.
        QTRY_COMPARE(app.names("unknown"), QStringList { own });
        QCOMPARE(app.names("owners"), QStringList());
        QCOMPARE(app.start(app.agreedPrivately("close", 0, 40, own)), QString());
        QTRY_VERIFY_WITH_TIMEOUT(app.state() != QStringLiteral("running"), 40000);
        QVERIFY2(app.error().isEmpty(), QJsonDocument::fromVariant(app.backend->flow()).toJson(QJsonDocument::Compact).constData());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 40000);
        QCOMPARE(total(&FakeChain::Funds::collateral, true), 1000);
        QCOMPARE(total(&FakeChain::Funds::stablecoin, true), 10);
        QCOMPARE(total(&FakeChain::Funds::collateral, false), 0);
    }

    // An account that holds collateral and nothing to pay with. The wallet's public payer would
    // be named beside it, so a private account pays, or nothing is sent.
    void movingToPrivateIsNotPaidByAnotherPublicAccount()
    {
        const QString own = savings();
        chain().funds[own] = { false, 0, 300, -1 };
        chain().funds[QStringLiteral("payer")] = { false, 500, -1, -1 };
        const QVariantMap request { { QStringLiteral("operation"), QStringLiteral("hide") }, { QStringLiteral("ownerId"), own },
                                    { QStringLiteral("assets"), QStringList { QStringLiteral("collateral") } },
                                    { QStringLiteral("fromPrivate"), true } };
        App app(*logos);
        chain().funds[QStringLiteral("saved")].native = 0;
        QCOMPARE(app.start(request), QStringLiteral("private_native_none"));
        QCOMPARE(chain().accepted.size(), 0);
        chain().funds[QStringLiteral("saved")].native = 1000;
        // Without a price nobody agreed to one.
        QCOMPARE(app.start(request), QStringLiteral("fee_rose"));
        QCOMPARE(chain().accepted.size(), 0);
        QCOMPARE(app.start(app.priced(request)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 30000);
        QCOMPARE(total(&FakeChain::Funds::collateral, true), 1000);
        QCOMPARE(chain().funds[own].collateral, 0);
        QCOMPARE(chain().funds[QStringLiteral("payer")].native, 500);
        QVERIFY(chain().funds[QStringLiteral("saved")].native < 1000);
    }

    void whatIsShortIsSaidAndNothingIsSent()
    {
        const QString own = savings();
        App app(*logos);
        QCOMPARE(app.start(app.agreedPrivately("open", 900, 0, own)), QStringLiteral("private_collateral_short"));
        chain().funds[QStringLiteral("saved")].native = 15;
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QStringLiteral("private_native_short"));
        chain().funds[QStringLiteral("saved")].native = 0;
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QStringLiteral("private_native_none"));
        QCOMPARE(chain().accepted.size(), 0);
    }

    // The owner was given money for the steps to come. A private account with too little of its
    // own doesn't stand in the way of that.
    void aPoorPrivateAccountDoesNotStopAPositionThatCanPayForItself()
    {
        const QString own = savings();
        chain().positions[own] = { 300, 40 };
        chain().funds[own] = { false, 200, 0, -1 };
        chain().funds[QStringLiteral("saved")].native = 4;
        App app(*logos);
        QCOMPARE(app.start(app.agreedPrivately("close", 0, 40, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 40000);
        QVERIFY(!chain().positions.contains(own));
    }

    // Collateral on the owner itself is a sign of a position from private accounts, and no proof:
    // another app can have made it. The person hears what the public way shows, and decides.
    void aPositionThatMayBePrivateIsUsedInPublicOnlyWhenAskedFor()
    {
        App app(*logos);
        // The page has read it as a public one before.
        const QVariantMap request = app.agreed("mint", 0, 50);
        chain().funds[ME].collateral = 0;
        chain().unreadFunds << ME;
        QCOMPARE(app.start(request), QStringLiteral("account_read_failed"));
        chain().unreadFunds.clear();
        QVariantMap answer = app.backend->startOperation(request);
        QCOMPARE(answer.value(QStringLiteral("error")).toString(), QStringLiteral("may_be_private"));
        QCOMPARE(answer.value(QStringLiteral("accounts")).toStringList(), QStringList { ME });
        QCOMPARE(chain().accepted.size(), 0);
        app.backend->refreshProtocol();
        QTRY_COMPARE(app.names("unknown"), QStringList { ME });
        QVariantMap told = request;
        told[QStringLiteral("knownPublic")] = QStringList { ME };
        QCOMPARE(app.start(told), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 9000);
        // Once is enough, also for the next run.
        App next(*logos);
        QTRY_COMPARE(next.names("unknown"), QStringList());
        QCOMPARE(next.start(next.agreed("mint", 0, 50)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(next.state(), QStringLiteral("done"), 9000);
    }

    // One that is known to be private isn't, whatever the person says.
    void aPositionFromPrivateAccountsIsNeverTouchedFromPublicOnes()
    {
        const QString own = savings();
        App app(*logos);
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 20000);
        QTRY_COMPARE(app.names("owners"), QStringList { own });
        const int sent = chain().accepted.size();
        QVariantMap request = app.agreed("deposit", 50, 0);
        request[QStringLiteral("ownerId")] = own;
        request[QStringLiteral("knownPublic")] = QStringList { own };
        QCOMPARE(app.start(request), QStringLiteral("position_is_private"));
        QCOMPARE(chain().accepted.size(), sent);
    }

    // Closing forgets the note. Everybody can still read who the two accounts were.
    void whatAClosedPositionUsedStaysOutOfEverythingPublic()
    {
        const QString own = savings();
        App app(*logos);
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 40, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 30000);
        QCOMPARE(app.start(app.agreedPrivately("close", 0, 40, own)), QString());
        QString till;
        QTRY_VERIFY_WITH_TIMEOUT(!(till = app.note(own).value(QStringLiteral("till")).toString()).isEmpty() || app.state() == QStringLiteral("done"), 40000);
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 60000);
        QVERIFY(!till.isEmpty());
        // The app says done first, and the module puts its note away right after.
        QTRY_VERIFY(app.note(own).isEmpty());
        // The till is the wallet's only account for stablecoins now.
        chain().hasStablecoin = false;
        chain().emptyStablecoin = { till };
        App next(*logos);
        QVERIFY(next.backend->stablecoinHoldings().isEmpty());
        QVariantMap request = next.agreed("mint", 0, 50);
        for (const QString& id : { till, own }) {
            request[QStringLiteral("userStablecoinHoldingId")] = id;
            request[QStringLiteral("knownPublic")] = QStringList { id };
            QCOMPARE(next.start(request), QStringLiteral("holding_is_private"));
        }
    }

    // After a restore the app has no list of them. An empty token account is how they end.
    void anEmptyAccountNobodyKnowsIsUsedOnlyWhenAskedFor()
    {
        chain().hasStablecoin = false;
        chain().emptyStablecoin = { QStringLiteral("old") };
        chain().funds[QStringLiteral("old")] = { false, 0, -1, 0 };
        App app(*logos);
        QVariantMap request = app.agreed("mint", 0, 50);
        request[QStringLiteral("userStablecoinHoldingId")] = QStringLiteral("old");
        const QVariantMap answer = app.backend->startOperation(request);
        QCOMPARE(answer.value(QStringLiteral("error")).toString(), QStringLiteral("may_be_private"));
        QCOMPARE(answer.value(QStringLiteral("accounts")).toStringList(), QStringList { QStringLiteral("old") });
        QCOMPARE(chain().accepted.size(), 0);
        request[QStringLiteral("knownPublic")] = QStringList { QStringLiteral("old") };
        QCOMPARE(app.start(request), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 9000);
    }

    // The note belongs to the wallet that was restored, and not to whichever opens next.
    void aRestoreMarksItsOwnWalletOnly()
    {
        const QString words = QStringLiteral("abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon about");
        QTemporaryDir other;
        const QByteArray before = qgetenv("LEE_WALLET_HOME_DIR");
        qputenv("LEE_WALLET_HOME_DIR", other.filePath(QStringLiteral("wallet")).toLocal8Bit());
        const auto reset = qScopeGuard([&before] {
            qputenv("LEE_WALLET_HOME_DIR", before);
            walletRestoreEnd = WalletFailure::CapabilityUnavailable;
        });
        const auto marks = [] {
            QSettings saved(QStringLiteral("Logos"), QStringLiteral("StablecoinUI"));
            saved.beginGroup(QStringLiteral("restored"));
            return saved.childKeys();
        };
        const QStringList was = marks();
        const auto restore = [&](WalletFailure end) {
            walletRestoreEnd = end;
            StablecoinUiBackend backend;
            backend.setModules(logos.get());
            backend.onContextReady();
            backend.restoreWallet(QStringLiteral("secret"), words);
        };
        // Nothing came of it, or there is a wallet that wasn't touched.
        for (const WalletFailure end : { WalletFailure::CapabilityUnavailable, WalletFailure::WalletExists }) {
            restore(end);
            QCOMPARE(marks(), was);
        }
        restore(WalletFailure::ReopenNeeded);
        QStringList now = marks();
        for (const QString& key : was)
            now.removeAll(key);
        QCOMPARE(now.size(), 1);
        QFile made(other.filePath(QStringLiteral("wallet/storage.json")));
        QVERIFY(made.open(QIODevice::WriteOnly));
        QCOMPARE(now.first(), QString::fromLatin1(QCryptographicHash::hash(
            QFileInfo(made.fileName()).canonicalFilePath().toUtf8(), QCryptographicHash::Sha256).toHex()));
    }

    // In a wallet that came from its phrase no account is known, whatever it holds.
    void afterARestoreEveryAccountIsAskedAboutOnce()
    {
        cameFromItsPhrase();
        App app(*logos);
        QVariantMap request = app.agreed("deposit", 50, 0);
        const QVariantMap answer = app.backend->startOperation(request);
        QCOMPARE(answer.value(QStringLiteral("error")).toString(), QStringLiteral("may_be_private"));
        const QStringList asked = answer.value(QStringLiteral("accounts")).toStringList();
        QVERIFY(asked.contains(QStringLiteral("payer")) && asked.contains(ME) && asked.contains(QStringLiteral("collateralHolding")));
        request[QStringLiteral("knownPublic")] = asked;
        QCOMPARE(app.start(request), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 9000);
        QCOMPARE(app.start(app.agreed("deposit", 50, 0)), QString());
    }

    // What is done from private accounts shows nothing of the public ones, so it's no answer.
    void aPrivateActionAnswersNothingAboutPublicAccounts()
    {
        const QString own = savings();
        cameFromItsPhrase();
        App app(*logos);
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 20000);
        QCOMPARE(app.start(app.agreed("deposit", 50, 0)), QStringLiteral("may_be_private"));
    }

    // A new computer has no folder for settings yet.
    void theFirstPositionNeedsNoFolder()
    {
        QVERIFY(QFileInfo(QSettings(QStringLiteral("Logos"), QStringLiteral("StablecoinUI")).fileName()).absoluteDir().removeRecursively());
        const QString own = savings();
        App app(*logos);
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 20000);
    }

    // Stopped waiting for, and then it landed.
    void aMintThatLandedLateIsNotCalledMissing()
    {
        const QString own = savings();
        App app(*logos);
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 100, own)), QString());
        chain().beforeSend = [this] {
            if (!chain().accepted.isEmpty() && chain().accepted.last().step == QStringLiteral("prepare")
                && chain().accepted.size() > 4) {
                chain().includeAtOnce = false;
                chain().lostAnswer = QStringLiteral("submission_unknown");
            }
        };
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("unknown"), 40000);
        QCOMPARE(chain().accepted.last().step, QStringLiteral("mint"));
        chain().beforeSend = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(app.backend->flow().value(QStringLiteral("canStopWaiting")).toBool(), 9000);
        app.backend->stopWaiting();
        chain().includePending();
        chain().includeAtOnce = true;
        QCOMPARE(chain().positions[own].debt, 100);
        app.backend->refreshProtocol();
        QTRY_VERIFY(app.backend->privateFunds().value(QStringLiteral("unfinished")).toList().isEmpty());
    }

    // The account made for stablecoins starts the wallet's session anew in the middle of the click.
    void anAccountThatWasUsedOnceIsNotOfferedAgain()
    {
        savings();
        QString owner;
        {
            App app(*logos);
            owner = app.backend->prepareOwner();
            QCOMPARE(app.backend->prepareOwner(), owner);
            QCOMPARE(app.start(app.agreedPrivately("open", 300, 100, owner)), QString());
            QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 30000);
        }
        {
            QSettings saved(QStringLiteral("Logos"), QStringLiteral("StablecoinUI"));
            QString unused;
            for (const QString& key : saved.allKeys()) {
                if (key.startsWith(QStringLiteral("unused/"))) {
                    QCOMPARE(saved.value(key).toString(), QString());
                    unused = key;
                }
            }
            // As an older version left it: offered, emptied since, and in no note. It has signed.
            QVERIFY(!unused.isEmpty());
            saved.clear();
            saved.setValue(unused, owner);
        }
        chain().positions.remove(owner);
        chain().funds[owner] = {};
        App app(*logos);
        QVERIFY(app.backend->prepareOwner() != owner);
    }

    // The price at the click was agreed to, and a quarter on top. Not whatever it becomes later.
    void aQuarterMoreBetweenStepsIsTheSamePrice()
    {
        const QString own = savings();
        App app(*logos);
        chain().fee = 4;
        const QVariantMap request = app.agreedPrivately("open", 300, 0, own);
        chain().beforeSend = [this] { if (chain().accepted.size() == 1) chain().fee = 5; };
        QCOMPARE(app.start(request), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 30000);
    }

    void aPriceThatRisesBetweenStepsIsAskedAboutAgain()
    {
        const QString own = savings();
        App app(*logos);
        chain().fee = 4;
        const QVariantMap request = app.agreedPrivately("open", 300, 0, own);
        chain().beforeSend = [this] { if (chain().accepted.size() == 1) chain().fee = 6; };
        QCOMPARE(app.start(request), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 30000);
        QCOMPARE(app.error(), QStringLiteral("fees_went_up"));
        // The account had enough. It wasn't asked for that.
        QVERIFY(chain().funds[own].native > 40);
        const int sent = chain().accepted.size();
        QCOMPARE(chain().proofs, 1);
        chain().beforeSend = nullptr;
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 30000);
        QCOMPARE(chain().positions[own].collateral, 300);
        QVERIFY(chain().accepted.size() > sent);
    }

    // The last look and the proof are two questions. The module holds the limit in between.
    void aPriceThatRisesRightBeforeTheProofIsRefusedByTheModule()
    {
        const QString own = savings();
        App app(*logos);
        const QVariantMap request = app.agreedPrivately("open", 300, 0, own);
        chain().feeAtTheProof = 9;
        QCOMPARE(app.start(request), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 30000);
        QCOMPARE(app.error(), QStringLiteral("fees_went_up"));
        QCOMPARE(chain().maximumFee, 13);
        QCOMPARE(chain().proofs, 0);
        QCOMPARE(chain().accepted.size(), 0);
    }

    // Two proofs, and the ratio that was enough at the click isn't before the second.
    void aWithdrawalIsCheckedAgainAfterTheFirstProof()
    {
        const QString own = savings();
        chain().positions[own] = { 300, 100 };
        chain().funds[own] = { false, 200, 0, -1 };
        App app(*logos);
        const QVariantMap request = app.agreedPrivately("withdraw", 100, 0, own);
        chain().beforeSend = [this] { chain().minimumRatio = 250; };
        QCOMPARE(app.start(request), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 30000);
        QCOMPARE(app.error(), QStringLiteral("position_undercollateralized"));
        QCOMPARE(chain().accepted.size(), 1);
        QCOMPARE(chain().positions[own].collateral, 300);
    }

    // Nobody knows if it was liquidated: not installed, set to another stablecoin, or not all read.
    void anEmptyPositionIsNotClosedSilentlyWhileLiquidationsAreUnknown_data()
    {
        QTest::addColumn<QString>("how");
        for (const char* how : { "missing", "other", "scanning", "failed" }) QTest::newRow(how) << QString::fromLatin1(how);
    }
    void anEmptyPositionIsNotClosedSilentlyWhileLiquidationsAreUnknown()
    {
        QFETCH(QString, how);
        const QString own = savings();
        chain().positions[own] = { 0, 0 };
        chain().funds[own] = { false, 200, 0, -1 };
        auto& module = logos->liquidation_module;
        module.installed = how != QStringLiteral("missing");
        if (how == QStringLiteral("other")) module.stablecoin = how;
        if (how == QStringLiteral("scanning")) module.coverage = how;
        if (how == QStringLiteral("failed")) module.onOwn = [] { return QVariantMap(); };
        App app(*logos);
        QVariantMap request = app.agreedPrivately("close", 0, 0, own);
        QCOMPARE(app.start(request), QStringLiteral("liquidations_unread"));
        QCOMPARE(chain().accepted.size(), 0);
        request[QStringLiteral("withoutLiquidations")] = true;
        QCOMPARE(app.start(request), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 40000);
        QVERIFY(!chain().positions.contains(own));
        QCOMPARE(chain().funds[own].native, 0);

        // Its auction shows up later, and a private account pays for the claim.
        module.installed = true;
        module.stablecoin = QStringLiteral("program");
        module.coverage = QStringLiteral("complete");
        module.onOwn = nullptr;
        module.rows = { FakeLiquidationModule::auction(own, 90) };
        App next(*logos);
        QTRY_COMPARE(next.auctions().size(), 1);
        const QVariantMap claim = next.claim(own);
        QCOMPARE(claim.value(QStringLiteral("collateralAmount")).toString(), QStringLiteral("90"));
        QCOMPARE(claim.value(QStringLiteral("toId")).toString(), own);
        const int before = chain().accepted.size();
        QCOMPARE(next.start(claim), QString());
        QTRY_COMPARE_WITH_TIMEOUT(next.state(), QStringLiteral("done"), 20000);
        QCOMPARE(chain().accepted.size(), before + 2);
        QCOMPARE(logos->liquidation_module.lastClaim.value(QStringLiteral("feePayerId")).toString(), own);
        QCOMPARE(chain().funds[own].collateral, 90);
        QCOMPARE(next.start(next.claim(own)), QStringLiteral("nothing_to_claim"));
        QCOMPARE(next.start(next.priced({ { QStringLiteral("operation"), QStringLiteral("hide") }, { QStringLiteral("ownerId"), own },
                             { QStringLiteral("fromPrivate"), true } })), QString());
        QTRY_COMPARE_WITH_TIMEOUT(next.state(), QStringLiteral("done"), 40000);
        QCOMPARE(chain().funds[own].collateral, 0);
        QCOMPARE(total(&FakeChain::Funds::collateral, true), 790);
    }

    // What the field says is what moves, or the person hears why not.
    void theAmountThatMovesIsSaid()
    {
        savings();
        chain().funds[QStringLiteral("payer")] = { false, 15, -1, -1 };
        App app(*logos);
        QVariantMap request { { QStringLiteral("operation"), QStringLiteral("hide") }, { QStringLiteral("ownerId"), QStringLiteral("payer") },
                              { QStringLiteral("assets"), QStringList { QStringLiteral("native") } }, { QStringLiteral("fromPrivate"), true },
                              { QStringLiteral("nativeAmount"), QStringLiteral("15") } };
        QCOMPARE(app.backend->estimateFee(request).value(QStringLiteral("moves")).toString(), QStringLiteral("15"));
        request[QStringLiteral("nativeAmount")] = QStringLiteral("16");
        QCOMPARE(app.backend->estimateFee(request).value(QStringLiteral("error")).toString(), QStringLiteral("more_than_there_is"));
        request[QStringLiteral("nativeAmount")] = QStringLiteral("12");
        QCOMPARE(app.start(app.priced(request)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 20000);
        QCOMPARE(chain().funds[QStringLiteral("payer")].native, 3);
    }

    void itsAccountsPayForNothingElse()
    {
        chain().positions[QStringLiteral("payer")] = { 300, 40 };
        chain().funds[QStringLiteral("payer")] = { false, 200, 0, -1 };
        {
            // Nobody knows what it is: then the person is asked.
            App app(*logos);
            QCOMPARE(app.start(app.agreed("mint", 0, 50)), QStringLiteral("may_be_private"));
            QCOMPARE(logos->stablecoin_module.book().keep("former", { "payer" }), std::string());
        }
        App app(*logos);
        // The only account with money is the one of a position from private accounts.
        QTRY_COMPARE(app.backend->property("feePayerId").toString(), QString());
        QCOMPARE(app.start(app.agreed("mint", 0, 50)), QStringLiteral("fee_payer_required"));
        QCOMPARE(chain().accepted.size(), 0);
        QVariantMap request = app.agreed("deposit", 50, 0);
        QCOMPARE(app.backend->privateFunds().value(QStringLiteral("owners")).toStringList(), QStringList { QStringLiteral("payer") });
    }

    void aFeeThatRoseIsShownBeforeAnythingIsSent()
    {
        const QString own = savings();
        App app(*logos);
        QVariantMap request = app.agreedPrivately("open", 300, 0, own);
        const QVariantMap estimate = app.backend->estimateFee(request);
        QVERIFY(estimate.value(QStringLiteral("setAside")).toInt() > 0);
        const auto with = [&](const char* key, const QString& value) {
            QVariantMap fee;
            for (const char* name : { "estimatedFee", "setAside", "transactions" }) fee[QLatin1String(name)] = estimate.value(QLatin1String(name));
            if (key) fee[QLatin1String(key)] = value;
            QVariantMap asked = request;
            asked[QStringLiteral("agreedFee")] = fee;
            return asked;
        };
        QCOMPARE(app.start(with("estimatedFee", QStringLiteral("3"))), QStringLiteral("fee_rose"));
        QCOMPARE(app.start(with("setAside", QStringLiteral("20"))), QStringLiteral("fee_rose"));
        QCOMPARE(app.start(with("transactions", QStringLiteral("3"))), QStringLiteral("fee_rose"));
        QCOMPARE(chain().accepted.size(), 0);
        QCOMPARE(app.start(with(nullptr, {})), QString());
    }

    // More money for a step that is already running takes the person's word again.
    void feesThatRiseInBetweenStopItBeforeTheNextStep()
    {
        const QString own = savings();
        chain().beforeSend = [this, own] {
            if (chain().accepted.size() == 1) chain().funds[own].native = 15;
        };
        App app(*logos);
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 30000);
        QCOMPARE(app.error(), QStringLiteral("fees_went_up"));
        const int sent = chain().accepted.size();
        chain().beforeSend = nullptr;
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 30000);
        QCOMPARE(chain().positions[own].collateral, 300);
        // It went on: what had gone through wasn't sent again.
        QCOMPARE(chain().accepted[sent].step, QStringLiteral("transfer"));
        QCOMPARE(chain().accepted[sent].amount > 15, true);
    }

    // Found out by trying, when nothing can have been sent. So it isn't an unknown outcome.
    void aFeeThePrivateAccountCannotPayIsNotALostTransaction()
    {
        const QString own = savings();
        App app(*logos);
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        chain().trialFails = true;
        QTRY_COMPARE(app.state(), QStringLiteral("failed"));
        QCOMPARE(app.error(), QStringLiteral("private_trial_failed"));
        QCOMPARE(chain().accepted.size(), 0);
        QCOMPARE(chain().proofs, 0);
        chain().trialFails = false;
        QCOMPARE(app.start(app.agreedPrivately("open", 300, 0, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 20000);
        QCOMPARE(chain().positions[own].collateral, 300);
    }

    void stablecoinsLeftOnATillAreShownAndCanGoBack()
    {
        const QString own = savings();
        chain().beforeSend = [this] {
            // The repayment itself is refused, after the stablecoins were brought there.
            if (!chain().accepted.isEmpty() && chain().accepted.last().step == QStringLiteral("transfer")
                && chain().accepted.last().amount == 40)
                chain().refuseNext = QStringLiteral("wallet_submission_failed");
        };
        chain().positions[own] = { 300, 40 };
        chain().funds[own] = { false, 200, 0, -1 };
        App app(*logos);
        QCOMPARE(app.start(app.agreedPrivately("repay", 0, 40, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("failed"), 20000);
        chain().beforeSend = nullptr;
        QCOMPARE(total(&FakeChain::Funds::stablecoin, false), 40);
        app.backend->refreshProtocol();
        QTRY_COMPARE(app.backend->privateFunds().value(QStringLiteral("waitingCoins")).toMap().value(own).toString(), QStringLiteral("40"));
        QCOMPARE(app.start(app.priced({ { QStringLiteral("operation"), QStringLiteral("hide") }, { QStringLiteral("ownerId"), own },
                             { QStringLiteral("assets"), QStringList { QStringLiteral("stablecoin") } },
                             { QStringLiteral("fromPrivate"), true } })), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 20000);
        QCOMPARE(total(&FakeChain::Funds::stablecoin, false), 0);
        QCOMPARE(total(&FakeChain::Funds::stablecoin, true), 50);
        QCOMPARE(chain().positions[own].debt, 40);
    }

    // Somebody else sends the owner one unit of collateral at every step.
    void dustSentDuringAClosingDoesNotStopIt()
    {
        const QString own = savings();
        chain().positions[own] = { 300, 40 };
        chain().funds[own] = { false, 200, 0, -1 };
        App app(*logos);
        const QVariantMap request = app.agreedPrivately("close", 0, 40, own);
        QCOMPARE(app.start(request), QString());
        chain().beforeSend = [this, own] { ++chain().funds[own].collateral; };
        QTRY_VERIFY_WITH_TIMEOUT(app.state() != QStringLiteral("running"), 40000);
        QVERIFY2(app.error().isEmpty(), qPrintable(app.error()));
        QVERIFY(!chain().positions.contains(own));
        QCOMPARE(total(&FakeChain::Funds::collateral, true), 1000);
        QVERIFY(chain().funds[own].collateral > 0);
    }

    void withoutTheAuctionModuleThatIsSaidAndItIsNotAskedForEver()
    {
        logos->liquidation_module.installed = false;
        App app(*logos);
        QCOMPARE(app.found("state"), QStringLiteral("missing"));
        for (int i = 0; i < 6; ++i) app.backend->refreshProtocol();
        QCOMPARE(logos->liquidation_module.asked, 3);
        QCOMPARE(app.found("state"), QStringLiteral("missing"));
        // Everything else goes on.
        QCOMPARE(app.start(app.agreed("mint", 0, 50)), QString());
    }

    // The chain itself says so. The module needn't be there, and isn't asked.
    void aStablecoinWithoutLiquidationsNeverTookAPosition()
    {
        chain().liquidates = false;
        logos->liquidation_module.installed = false;
        App app(*logos);
        QCOMPARE(app.found("state"), QStringLiteral("never"));
        QCOMPARE(logos->liquidation_module.asked, 0);
    }

    void auctionsOfAnotherStablecoinAreNotTheseOnes()
    {
        logos->liquidation_module.rows = { FakeLiquidationModule::auction(ME, 90) };
        logos->liquidation_module.stablecoin = QStringLiteral("another");
        App app(*logos);
        QCOMPARE(app.found("state"), QStringLiteral("none"));
        QVERIFY(app.auctions().isEmpty());
        logos->liquidation_module.configured = false;
        app.backend->refreshProtocol();
        QCOMPARE(app.found("state"), QStringLiteral("none"));
    }

    void onlyOwnAuctionsAreShownAndABadAnswerTakesNoneAway()
    {
        logos->liquidation_module.rows = { FakeLiquidationModule::auction(ME, 90), FakeLiquidationModule::auction(QStringLiteral("stranger"), 5) };
        App app(*logos);
        QCOMPARE(app.found("state"), QStringLiteral("ready"));
        QCOMPARE(app.auctions().size(), 1);
        QVERIFY(logos->liquidation_module.askedFor.contains(ME));
        for (const QVariantMap& bad : { QVariantMap(), FakeLiquidationModule::failed("sequencer_bad_reply") }) {
            logos->liquidation_module.onOwn = [bad] { return bad; };
            app.backend->refreshProtocol();
            QCOMPARE(app.found("state"), QStringLiteral("failed"));
            QCOMPARE(app.auctions().size(), 1);
        }
        // An answer without what it found isn't a complete one without any.
        logos->liquidation_module.onOwn = [] { return FakeLiquidationModule::ok(); };
        app.backend->refreshProtocol();
        QVERIFY(app.found("coverage") != QStringLiteral("complete"));
        app.backend->disconnectWallet();
        QVERIFY(app.backend->liquidations().isEmpty());
    }

    void claimsOnceAndASecondOneIsRefusedBeforeItIsSent()
    {
        chain().positions[ME] = { 0, 0 };
        logos->liquidation_module.rows = { FakeLiquidationModule::auction(ME, 90) };
        App app(*logos);
        const QVariantMap request = app.claim(ME);
        const QString to = app.backend->collateralHoldings().value(0).toMap().value(QStringLiteral("id")).toString();
        QCOMPARE(request.value(QStringLiteral("toId")).toString(), to);
        QCOMPARE(request.value(QStringLiteral("collateralAmount")).toString(), QStringLiteral("90"));
        QCOMPARE(app.start(request), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 9000);
        QCOMPARE(chain().accepted.size(), 1);
        const QVariantMap agreed = logos->liquidation_module.lastClaim.value(QStringLiteral("agreed")).toMap();
        QCOMPARE(agreed.value(QStringLiteral("collateral")).toString(), QStringLiteral("90"));
        QCOMPARE(agreed.value(QStringLiteral("maximumFee")).toString(), QStringLiteral("9"));
        QTRY_COMPARE(app.auctions().value(0).toMap().value(QStringLiteral("status")).toString(), QStringLiteral("finished"));
        QCOMPARE(app.backend->previewClaim(request).value(QStringLiteral("error")).toString(), QStringLiteral("nothing_to_claim"));
        QCOMPARE(app.start(request), QStringLiteral("nothing_to_claim"));
        QCOMPARE(chain().accepted.size(), 1);
    }

    void aClaimThatIsNotWhatWasShownIsNotSent()
    {
        chain().positions[ME] = { 0, 0 };
        auto& module = logos->liquidation_module;
        module.rows = { FakeLiquidationModule::auction(ME, 90) };
        App app(*logos);
        const QVariantMap request = app.claim(ME);
        QCOMPARE(request.value(QStringLiteral("payerId")).toString(), app.backend->property("feePayerId").toString());
        QVariantMap otherPayer = request;
        otherPayer[QStringLiteral("payerId")] = QStringLiteral("another");
        QCOMPARE(app.start(otherPayer), QStringLiteral("claim_payer_changed"));
        // None was shown, as when the position's own account gets the fee first.
        otherPayer[QStringLiteral("payerId")] = QString();
        QCOMPARE(app.start(otherPayer), QStringLiteral("claim_payer_changed"));
        module.rows = { FakeLiquidationModule::auction(ME, 80) };
        QCOMPARE(app.start(request), QStringLiteral("claim_changed"));
        module.rows = { FakeLiquidationModule::auction(ME, 90) };
        module.maximumFee = 12;
        QCOMPARE(app.start(request), QStringLiteral("fee_rose"));
        module.maximumFee = 9;
        module.rows = { FakeLiquidationModule::auction(ME, 90, "open") };
        QCOMPARE(app.start(request), QStringLiteral("auction_running"));
        // One that names another owner would be signed by another account.
        module.onPreview = [] {
            return FakeLiquidationModule::ok({ { QStringLiteral("accepted"), true }, { QStringLiteral("collateral"), QStringLiteral("90") },
                                               { QStringLiteral("ownerId"), QStringLiteral("stranger") } });
        };
        QCOMPARE(app.start(request), QStringLiteral("claim_changed"));
        module.onPreview = [] { return QVariantMap(); };
        QCOMPARE(app.start(request), QStringLiteral("account_read_failed"));
        module.installed = false;
        QCOMPARE(app.start(request), QStringLiteral("liquidations_missing"));
        QCOMPARE(chain().accepted.size(), 0);
    }

    // The module's answer got lost, or is one it doesn't document as coming before sending.
    void aClaimWithoutAnAnswerIsNotSentAgain()
    {
        for (const QVariantMap& lost : { QVariantMap(), FakeLiquidationModule::failed("backend_error"),
                                         FakeLiquidationModule::failed("submission_unknown") }) {
            init();
            chain().positions[ME] = { 0, 0 };
            chain().includeAtOnce = false;
            auto& module = logos->liquidation_module;
            module.rows = { FakeLiquidationModule::auction(ME, 90) };
            App app(*logos);
            const QVariantMap request = app.claim(ME);
            int tried = 0;
            module.onClaim = [&] { ++tried; return lost; };
            QCOMPARE(app.start(request), QString());
            QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("unknown"), 9000);
            QCOMPARE(app.start(request), QStringLiteral("operation_unresolved"));
            QCOMPARE(tried, 1);
        }
    }

    // For a position from private accounts the claim names no other account, and afterwards
    // closing takes everything back. Nothing stays behind.
    void whatALiquidationLeftComesBackToPrivateAccounts()
    {
        const QString own = savings();
        chain().positions[own] = { 0, 0 };
        chain().funds[own] = { false, 200, 0, -1 };
        logos->liquidation_module.rows = { FakeLiquidationModule::auction(own, 90) };
        App app(*logos);
        QTRY_COMPARE(app.auctions().size(), 1);
        // Closing first would take the fees away that the claim is paid with.
        QCOMPARE(app.start(app.agreedPrivately("close", 0, 0, own)), QStringLiteral("claim_first"));
        const QVariantMap request = app.claim(own);
        QCOMPARE(request.value(QStringLiteral("toId")).toString(), own);
        QCOMPARE(app.start(request), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 9000);
        QCOMPARE(logos->liquidation_module.lastClaim.value(QStringLiteral("feePayerId")).toString(), own);
        QCOMPARE(chain().funds[own].collateral, 90);
        QTRY_COMPARE(app.auctions().value(0).toMap().value(QStringLiteral("status")).toString(), QStringLiteral("finished"));
        QCOMPARE(app.start(app.claim(own)), QStringLiteral("nothing_to_claim"));
        QCOMPARE(app.start(app.agreedPrivately("close", 0, 0, own)), QString());
        QTRY_COMPARE_WITH_TIMEOUT(app.state(), QStringLiteral("done"), 40000);
        QVERIFY(!chain().positions.contains(own));
        QCOMPARE(chain().funds[own].collateral, 0);
        QCOMPARE(chain().funds[own].native, 0);
        QCOMPARE(total(&FakeChain::Funds::collateral, true), 790);
    }

    void blocksAreLookedThroughOnlyWhenAskedAndStoppingWorks()
    {
        auto& module = logos->liquidation_module;
        module.coverage = QStringLiteral("not_scanned");
        App app(*logos);
        QCOMPARE(app.found("state"), QStringLiteral("ready"));
        app.backend->refreshProtocol();
        QTest::qWait(100);
        QCOMPARE(module.synced, 0);
        app.backend->lookForLiquidations(true);
        app.backend->lookForLiquidations(false);
        QTest::qWait(200);
        QCOMPARE(module.synced, 0);
        app.backend->lookForLiquidations(true);
        QTRY_COMPARE(app.found("coverage"), QStringLiteral("complete"));
        QCOMPARE(module.synced, 3);
        QCOMPARE(app.backend->liquidations().value(QStringLiteral("looking")).toBool(), false);
    }

    void lockingTheWalletTakesItsActionOffTheScreenAndOpeningBringsItBack()
    {
        chain().includeAtOnce = false;
        App app(*logos);
        app.start(app.agreed("mint", 0, 50));
        QTRY_COMPARE(chain().accepted.size(), 1);
        app.backend->disconnectWallet();
        QCOMPARE(app.state(), QString());
        app.backend->openExisting();
        QTRY_COMPARE(app.state(), QStringLiteral("unknown"));
        QCOMPARE(chain().accepted.size(), 1);
    }
};

int main(int argc, char** argv)
{
    // Settings and wallet in a folder of their own, never the user's.
    QTemporaryDir home;
    qputenv("XDG_CONFIG_HOME", home.path().toUtf8());
    qputenv("HOME", home.path().toUtf8());
    qputenv("LEE_WALLET_HOME_DIR", home.path().toUtf8());
    for (const char* name : { "storage.json", "wallet_config.json" }) {
        QFile file(home.filePath(QLatin1String(name)));
        if (!file.open(QIODevice::WriteOnly) || file.write("{}") != 2)
            return 1;
    }
    QCoreApplication app(argc, argv);
    StablecoinUiBackendTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "StablecoinUiBackendTest.moc"
