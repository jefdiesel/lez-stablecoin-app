#include "StablecoinUiBackend.h"

#include "LogosWalletProvider.h"
#include "OperationFlow.h"
#include "WalletController.h"
#include "logos_sdk.h"

#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

// The real backend, wallet controller and settings on a small fake chain. Every case is
// about money: what is sent, how often, and what the user is told about it.
extern QString walletSequencerAddress;
extern int walletAccountsCreated;

namespace {

// The notes about sent transactions, as they are on the device.
QMap<QString, QString> notes()
{
    QSettings store(QStringLiteral("Logos"), QStringLiteral("StablecoinUI"));
    store.sync();
    QMap<QString, QString> found;
    for (const QString& key : store.allKeys())
        if (key.contains(QStringLiteral("transactions/")))
            found[key] = store.value(key).toString();
    return found;
}

const QString ME = QStringLiteral("me");

struct App {
    explicit App(LogosModules& modules) { start(modules); }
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
    int earlier() const { return int(backend->property("earlierTransactions").toList().size()); }
    QString recordsError() const { return backend->property("recordsError").toString(); }
    QString start(const QVariantMap& request)
    {
        const QVariantMap result = backend->startOperation(request);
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

private slots:
    void init()
    {
        QSettings(QStringLiteral("Logos"), QStringLiteral("StablecoinUI")).clear();
        logos = std::make_unique<LogosModules>();
        walletSequencerAddress = QStringLiteral("http://127.0.0.1:1");
        walletAccountsCreated = 0;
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
        QCOMPARE(app.start(request), QStringLiteral("earlier_transaction"));
        QCOMPARE(chain().accepted.size(), 1);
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

    void damagedNotesBlockUntilTheUserDecidesAndAreKept_data()
    {
        QTest::addColumn<QString>("text");
        QTest::newRow("cut off") << QStringLiteral("{\"open\":{\"kind\":");
        QTest::newRow("empty") << QString();
        QTest::newRow("no steps") << QStringLiteral("{\"open\":{\"kind\":\"mint\",\"ownerId\":\"me\"}}");
    }
    void damagedNotesBlockUntilTheUserDecidesAndAreKept()
    {
        QFETCH(QString, text);
        chain().includeAtOnce = false;
        {
            App app(*logos);
            app.start(app.agreed("mint", 0, 50));
            QTRY_COMPARE(chain().accepted.size(), 1);
            QTest::qWait(50);
        }
        QSettings(QStringLiteral("Logos"), QStringLiteral("StablecoinUI")).setValue(notes().firstKey(), text);
        chain().includePending();
        App again(*logos);
        QCOMPARE(again.start(again.agreed("mint", 0, 50)), QStringLiteral("records_damaged"));
        QCOMPARE(chain().accepted.size(), 1);
        QCOMPARE(notes().first(), text);
        QVERIFY(QMetaObject::invokeMethod(again.backend.get(), "setRecordsAside"));
        QCOMPARE(again.recordsError(), QString());
        QCOMPARE(notes().size(), 1);
        QVERIFY(notes().firstKey().startsWith(QStringLiteral("damaged-")));
        QCOMPARE(notes().first(), text);
        QCOMPARE(again.start(again.agreed("mint", 0, 10)), QString());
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
        chain().includePending();
        again.backend->refreshProtocol();
        QCOMPARE(again.earlier(), 0);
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
        logos->token_module.readable = false;
        App app(*logos);
        QVERIFY(!app.backend->property("holdingsError").toString().isEmpty());
        logos->token_module.readable = true;
        app.backend->refreshProtocol();
        QCOMPARE(app.backend->property("holdingsError").toString(), QString());
        QCOMPARE(app.backend->stablecoinHoldings().size(), 1);
        // One bad read later keeps what is known.
        logos->token_module.readable = false;
        app.backend->refreshProtocol();
        QCOMPARE(app.backend->stablecoinHoldings().size(), 1);
        QVERIFY(!app.backend->property("holdingsError").toString().isEmpty());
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
