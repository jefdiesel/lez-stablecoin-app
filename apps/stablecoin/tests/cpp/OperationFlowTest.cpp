#include "OperationFlow.h"
#include "PositionMark.h"

#include <QSignalSpy>
#include <QtTest>

namespace {

QVariantMap ok(const QString& id)
{
    return { { QStringLiteral("status"), QStringLiteral("ok") }, { QStringLiteral("transactionId"), id } };
}

QVariantMap receipt(const QString& status, const QString& fee = QStringLiteral("7"))
{
    return { { QStringLiteral("status"), QStringLiteral("ok") },
             { QStringLiteral("transactionStatus"), status },
             { QStringLiteral("feePaid"), fee } };
}

QString stepStatus(const OperationFlow& flow, int index)
{
    return flow.value().value(QStringLiteral("steps")).toList().at(index).toMap()
        .value(QStringLiteral("status")).toString();
}

QString state(const OperationFlow& flow)
{
    return flow.value().value(QStringLiteral("state")).toString();
}

// A flow whose signers' nonces the test moves, and whose record it can look at.
struct Signers {
    int nonce = 7;
    bool readable = true;
    bool writable = true;
    // One higher at every read, while blocks pass.
    int block = 1;
    bool blocksPass = true;
    QVariantMap record;
};

OperationFlow::Calls calls(std::function<QVariantMap(const QString&)> submit,
                           std::function<QVariantMap(const QString&)> receipt, Signers* signers = nullptr)
{
    static Signers still;
    if (!signers)
        signers = &still;
    return { [signers](const QVariantMap&) {
                if (signers->blocksPass)
                    ++signers->block;
                return QVariantMap { { QStringLiteral("status"), signers->readable ? QStringLiteral("ok") : QStringLiteral("error") },
                                     { QStringLiteral("nonces"), QVariantMap { { QStringLiteral("owner"), QString::number(signers->nonce) } } },
                                     { QStringLiteral("block"), signers->block } };
             },
             [signers](const QVariantMap&, const QVariantMap& record) {
                 if (signers->writable)
                     signers->record = record;
                 return signers->writable ? QString() : QStringLiteral("not_recorded");
             },
             [submit](const QString& step, QVariantMap&) { return submit(step); },
             std::move(receipt) };
}

QString error(const OperationFlow& flow)
{
    return flow.value().value(QStringLiteral("error")).toString();
}

QVariantMap unknownResult(const QString&)
{
    return { { QStringLiteral("status"), QStringLiteral("error") },
             { QStringLiteral("error"), QStringLiteral("submission_unknown") } };
}

} // namespace

class OperationFlowTest : public QObject {
    Q_OBJECT

private slots:
    void sendsTheNextStepOnlyAfterTheLastWasApplied()
    {
        QStringList sent;
        QString first = QStringLiteral("pending");
        OperationFlow flow(calls([&](const QString& step) { sent << step; return ok(step); },
                             [&](const QString& id) { return receipt(id == QStringLiteral("open") ? first : QStringLiteral("applied")); } ));
        flow.pollMilliseconds = 5;
        flow.start(QStringLiteral("open"), QStringLiteral("owner"), { QStringLiteral("open"), QStringLiteral("mint") });
        QTest::qWait(60);
        QCOMPARE(sent, QStringList { QStringLiteral("open") });
        QCOMPARE(stepStatus(flow, 0), QStringLiteral("pending"));
        QCOMPARE(stepStatus(flow, 1), QStringLiteral("waiting"));
        first = QStringLiteral("applied");
        QTRY_COMPARE(state(flow), QStringLiteral("done"));
        QCOMPARE(sent, (QStringList { QStringLiteral("open"), QStringLiteral("mint") }));
        QCOMPARE(stepStatus(flow, 1), QStringLiteral("done"));
    }

    // The view must not say "done" beside positions read before the transaction.
    void theChainIsReadAgainBeforeTheOutcomeShows()
    {
        for (const QString& outcome : { QStringLiteral("applied"), QStringLiteral("reverted") }) {
            OperationFlow flow(calls([](const QString& step) { return ok(step); },
                                 [&](const QString&) { return receipt(outcome); } ));
            flow.pollMilliseconds = 5;
            QStringList order;
            connect(&flow, &OperationFlow::settled, this, [&] { order << QStringLiteral("read"); });
            connect(&flow, &OperationFlow::changed, this, [&] { order << state(flow); });
            flow.start(QStringLiteral("open"), QStringLiteral("owner"), { QStringLiteral("open") });
            QTRY_VERIFY(!order.isEmpty() && order.last() != QStringLiteral("running"));
            QCOMPARE(order.count(QStringLiteral("read")), 1);
            QCOMPARE(order.at(order.size() - 2), QStringLiteral("read"));
        }
    }

    // Another client's transaction lands between the first read of the nonces and the send:
    // ours is signed at 8. A read at 8 doesn't include it, although it is past 7.
    void aReadMustBePastTheNonceItWaitedAt()
    {
        Signers signers;
        QString outcome = QStringLiteral("pending");
        QVariantMap past;
        OperationFlow flow(calls([&](const QString& step) { ++signers.nonce; return ok(step); },
                                 [&](const QString&) { return receipt(outcome); }, &signers));
        flow.pollMilliseconds = 5;
        connect(&flow, &OperationFlow::settled, this, [&](const QString&, const QVariantMap& nonces) { past = nonces; });
        flow.start(QStringLiteral("mint"), QStringLiteral("owner"), { QStringLiteral("mint") });
        QTRY_COMPARE(stepStatus(flow, 0), QStringLiteral("pending"));
        QTest::qWait(30);
        outcome = QStringLiteral("applied");
        QTRY_COMPARE(state(flow), QStringLiteral("done"));
        QCOMPARE(past.value(QStringLiteral("owner")).toString(), QStringLiteral("8"));
    }

    void aReadIsBehindUntilItsNonceIsPastTheTransaction()
    {
        const QString before = QStringLiteral("9");
        QVERIFY(isBehind(before, QStringLiteral("9")));
        QVERIFY(isBehind(before, QStringLiteral("8")));
        // Compared as numbers, not as text.
        QVERIFY(!isBehind(before, QStringLiteral("10")));
        // An account that couldn't be read says nothing.
        QVERIFY(isBehind(before, QString()));
    }

    void aRevertedTransactionStopsTheRest()
    {
        QStringList sent;
        OperationFlow flow(calls([&](const QString& step) { sent << step; return ok(step); },
                             [](const QString&) { return receipt(QStringLiteral("reverted")); } ));
        flow.pollMilliseconds = 5;
        flow.start(QStringLiteral("close"), QStringLiteral("owner"), { QStringLiteral("repay"), QStringLiteral("withdraw") });
        QTRY_COMPARE(state(flow), QStringLiteral("failed"));
        QCOMPARE(sent, QStringList { QStringLiteral("repay") });
        QCOMPARE(flow.value().value(QStringLiteral("error")).toString(), QStringLiteral("transaction_reverted"));
        QCOMPARE(stepStatus(flow, 0), QStringLiteral("failed"));
        QCOMPARE(stepStatus(flow, 1), QStringLiteral("waiting"));
    }

    void aRefusalKeepsItsReason()
    {
        OperationFlow flow(calls([](const QString&) {
                                return QVariantMap { { QStringLiteral("status"), QStringLiteral("error") },
                                                     { QStringLiteral("error"), QStringLiteral("wallet_submission_failed") },
                                                     { QStringLiteral("reason"), QStringLiteral("why") } };
                            },
                            [](const QString&) { return QVariantMap(); } ));
        flow.start(QStringLiteral("mint"), QStringLiteral("owner"), { QStringLiteral("mint") });
        QTRY_COMPARE(state(flow), QStringLiteral("failed"));
        QCOMPARE(flow.value().value(QStringLiteral("reason")).toString(), QStringLiteral("why"));
    }

    // An unanswered receipt says nothing about the transaction: never send it again, and
    // never call it failed.
    void waitsWithoutResendingAndThenSaysItDoesNotKnow()
    {
        int sent = 0;
        bool answers = false;
        OperationFlow flow(calls([&](const QString& step) { ++sent; return ok(step); },
                                 [&](const QString&) { return answers ? receipt(QStringLiteral("applied")) : QVariantMap(); }));
        flow.pollMilliseconds = 5;
        flow.patienceMilliseconds = 40;
        flow.start(QStringLiteral("mint"), QStringLiteral("owner"), { QStringLiteral("mint") });
        QTRY_COMPARE(state(flow), QStringLiteral("unknown"));
        QCOMPARE(error(flow), QStringLiteral("inclusion_timeout"));
        flow.start(QStringLiteral("mint"), QStringLiteral("owner"), { QStringLiteral("mint") });
        flow.clear();
        QTest::qWait(60);
        QCOMPARE(state(flow), QStringLiteral("unknown"));
        QCOMPARE(sent, 1);
        answers = true;
        QTRY_COMPARE(state(flow), QStringLiteral("done"));
    }

    void theRecordIsWrittenBeforeTheTransactionIsSent()
    {
        Signers signers;
        QVariantMap atSend;
        QString outcome = QStringLiteral("pending");
        OperationFlow flow(calls([&](const QString& step) { atSend = signers.record; return ok(step); },
                                 [&](const QString&) { return receipt(outcome); }, &signers));
        flow.pollMilliseconds = 5;
        flow.start(QStringLiteral("mint"), QStringLiteral("owner"), { QStringLiteral("mint") });
        QTRY_VERIFY(!atSend.isEmpty());
        QCOMPARE(atSend.value(QStringLiteral("before")).toMap().value(QStringLiteral("owner")).toString(), QStringLiteral("7"));
        QTRY_COMPARE(signers.record.value(QStringLiteral("transactionId")).toString(), QStringLiteral("mint"));
        outcome = QStringLiteral("applied");
        QTRY_COMPARE(state(flow), QStringLiteral("done"));
        QVERIFY(signers.record.isEmpty());
    }

    void withoutARecordOrANonceNothingIsSent()
    {
        for (const bool readable : { true, false }) {
            Signers signers;
            signers.readable = readable;
            signers.writable = false;
            int sent = 0;
            OperationFlow flow(calls([&](const QString& step) { ++sent; return ok(step); },
                                     [](const QString&) { return QVariantMap(); }, &signers));
            flow.start(QStringLiteral("mint"), QStringLiteral("owner"), { QStringLiteral("mint") });
            QTRY_COMPARE(state(flow), QStringLiteral("failed"));
            QCOMPARE(error(flow), readable ? QStringLiteral("not_recorded") : QStringLiteral("account_read_failed"));
            QCOMPARE(sent, 0);
        }
    }

    void aLostAnswerEndsOnlyWhenTheNonceMoved()
    {
        Signers signers;
        OperationFlow flow(calls(unknownResult, [](const QString&) { return QVariantMap(); }, &signers));
        flow.pollMilliseconds = 5;
        flow.start(QStringLiteral("mint"), QStringLiteral("owner"), { QStringLiteral("mint") });
        QTRY_COMPARE(state(flow), QStringLiteral("unknown"));
        signers.readable = false;
        ++signers.nonce;
        QTest::qWait(80);
        QCOMPARE(state(flow), QStringLiteral("unknown"));
        signers.readable = true;
        QTRY_COMPARE(state(flow), QStringLiteral("failed"));
        QCOMPARE(error(flow), QStringLiteral("outcome_unreadable"));
    }

    // Its receipt decides, even if the nonce was seen to move first.
    void aLateReceiptBeatsTheNonce()
    {
        Signers signers;
        int asked = 0;
        OperationFlow flow(calls([&](const QString& step) { ++signers.nonce; return ok(step); },
                                 [&](const QString&) { return receipt(++asked > 1 ? QStringLiteral("applied") : QStringLiteral("pending")); },
                                 &signers));
        flow.pollMilliseconds = 5;
        flow.start(QStringLiteral("mint"), QStringLiteral("owner"), { QStringLiteral("mint") });
        QTRY_COMPARE(state(flow), QStringLiteral("done"));
    }

    // It says nothing about the transaction: the note stays, and so does the wait.
    void aLowerNonceIsAnotherChainAndKeepsTheRecord()
    {
        Signers signers;
        OperationFlow flow(calls(unknownResult, [](const QString&) { return QVariantMap(); }, &signers));
        flow.pollMilliseconds = 5;
        flow.start(QStringLiteral("mint"), QStringLiteral("owner"), { QStringLiteral("mint") });
        QTRY_COMPARE(state(flow), QStringLiteral("unknown"));
        signers.nonce = 2;
        signers.blocksPass = false;
        QTest::qWait(120);
        QVERIFY(error(flow) != QStringLiteral("other_chain"));
        signers.blocksPass = true;
        QTRY_COMPARE(error(flow), QStringLiteral("other_chain"));
        QCOMPARE(state(flow), QStringLiteral("unknown"));
        QVERIFY(!signers.record.isEmpty());
        signers.nonce = 7;
        QTRY_VERIFY(error(flow) != QStringLiteral("other_chain"));
        signers.nonce = 8;
        QTRY_COMPARE(error(flow), QStringLiteral("outcome_unreadable"));
        QVERIFY(signers.record.isEmpty());
    }

    // The app died between sending and reading the nonces again.
    void aRecordWithoutLaterNoncesTakesTheFirstItReads()
    {
        Signers signers;
        {
            OperationFlow flow(calls([&](const QString& step) { signers.readable = false; return ok(step); },
                                     [](const QString&) { return receipt(QStringLiteral("pending")); }, &signers));
            flow.start(QStringLiteral("mint"), QStringLiteral("owner"), { QStringLiteral("mint") });
            QTRY_VERIFY(!signers.record.value(QStringLiteral("transactionId")).toString().isEmpty());
            QVERIFY(signers.record.value(QStringLiteral("nonces")).toMap().isEmpty());
        }
        signers.readable = true;
        signers.nonce = 8;
        OperationFlow flow(calls(unknownResult, [](const QString&) { return receipt(QStringLiteral("pending")); }, &signers));
        flow.pollMilliseconds = 5;
        flow.restore(signers.record);
        QTest::qWait(300);
        QCOMPARE(state(flow), QStringLiteral("unknown"));
        QVERIFY(flow.value().value(QStringLiteral("mayBeIncluded")).toBool());
        signers.nonce = 9;
        QTRY_COMPARE(error(flow), QStringLiteral("transaction_replaced"));
    }

    // Whoever comes back later decides about the rest.
    void aRestoredActionNeverSendsItsNextStep()
    {
        Signers signers;
        {
            OperationFlow flow(calls([](const QString& step) { return ok(step); },
                                     [](const QString&) { return receipt(QStringLiteral("pending")); }, &signers));
            flow.start(QStringLiteral("open"), QStringLiteral("owner"), { QStringLiteral("open"), QStringLiteral("mint") });
            QTRY_VERIFY(!signers.record.value(QStringLiteral("transactionId")).toString().isEmpty());
        }
        int sent = 0;
        OperationFlow flow(calls([&](const QString& step) { ++sent; return ok(step); },
                                 [](const QString&) { return receipt(QStringLiteral("applied")); }, &signers));
        flow.pollMilliseconds = 5;
        flow.restore(signers.record);
        QCOMPARE(state(flow), QStringLiteral("unknown"));
        QTRY_COMPARE(state(flow), QStringLiteral("failed"));
        QCOMPARE(error(flow), QStringLiteral("interrupted"));
        QCOMPARE(stepStatus(flow, 0), QStringLiteral("done"));
        QCOMPARE(sent, 0);
    }

    void waitingCanBeStoppedOnlyAfterAWhile()
    {
        Signers signers;
        OperationFlow flow(calls(unknownResult, [](const QString&) { return QVariantMap(); }, &signers));
        flow.pollMilliseconds = 5;
        flow.patienceMilliseconds = 150;
        flow.start(QStringLiteral("mint"), QStringLiteral("owner"), { QStringLiteral("mint") });
        QTRY_COMPARE(state(flow), QStringLiteral("unknown"));
        QVERIFY(flow.stopWaiting().isEmpty());
        QTRY_VERIFY(flow.value().value(QStringLiteral("canStopWaiting")).toBool());
        QCOMPARE(flow.stopWaiting().value(QStringLiteral("nonces")).toMap().value(QStringLiteral("owner")).toString(), QStringLiteral("7"));
        QCOMPARE(state(flow), QString());
    }

    // A block that takes longer than the user must wait is not a failure, and doesn't end
    // an action halfway.
    void aSlowBlockEndsNothingAndIsSentOnce()
    {
        Signers signers;
        signers.blocksPass = false;
        QStringList sent;
        QString first = QStringLiteral("pending");
        OperationFlow flow(calls([&](const QString& step) { sent << step; return ok(step); },
                                 [&](const QString& id) { return receipt(id == QStringLiteral("repay") ? first : QStringLiteral("applied")); },
                                 &signers));
        flow.pollMilliseconds = 5;
        flow.patienceMilliseconds = 60;
        flow.start(QStringLiteral("close"), QStringLiteral("owner"), { QStringLiteral("repay"), QStringLiteral("withdraw") });
        QTRY_VERIFY(flow.value().value(QStringLiteral("canStopWaiting")).toBool());
        QTest::qWait(300);
        QCOMPARE(state(flow), QStringLiteral("running"));
        QCOMPARE(error(flow), QString());
        QCOMPARE(flow.value().value(QStringLiteral("blocks")).toString(), QStringLiteral("0"));
        flow.start(QStringLiteral("close"), QStringLiteral("owner"), { QStringLiteral("repay") });
        QCOMPARE(sent, QStringList { QStringLiteral("repay") });
        first = QStringLiteral("applied");
        QTRY_COMPARE(state(flow), QStringLiteral("done"));
        QCOMPARE(sent, (QStringList { QStringLiteral("repay"), QStringLiteral("withdraw") }));
    }

    // Blocks come, and it isn't in any of them: that is no slow network.
    void manyBlocksWithoutItMakeItUnknown()
    {
        Signers signers;
        OperationFlow flow(calls([](const QString& step) { return ok(step); },
                                 [](const QString&) { return receipt(QStringLiteral("pending")); }, &signers));
        flow.pollMilliseconds = 5;
        flow.patienceMilliseconds = 30;
        flow.start(QStringLiteral("mint"), QStringLiteral("owner"), { QStringLiteral("mint") });
        QTRY_COMPARE(state(flow), QStringLiteral("unknown"));
        QCOMPARE(error(flow), QStringLiteral("inclusion_timeout"));
        QVERIFY(flow.value().value(QStringLiteral("blocks")).toString().toInt() >= OperationFlow::BLOCKS_TO_WAIT);
    }

    // The network was silent for a while and then says that the step was applied.
    void anActionGoesOnAfterASilence()
    {
        QStringList sent;
        bool answers = false;
        OperationFlow flow(calls([&](const QString& step) { sent << step; return ok(step); },
                                 [&](const QString&) { return answers ? receipt(QStringLiteral("applied")) : QVariantMap(); }));
        flow.pollMilliseconds = 5;
        flow.patienceMilliseconds = 40;
        flow.start(QStringLiteral("close"), QStringLiteral("owner"), { QStringLiteral("repay"), QStringLiteral("withdraw") });
        QTRY_COMPARE(state(flow), QStringLiteral("unknown"));
        QVERIFY(flow.value().value(QStringLiteral("goesOn")).toBool());
        QCOMPARE(sent.size(), 1);
        answers = true;
        QTRY_COMPARE(state(flow), QStringLiteral("done"));
        QCOMPARE(error(flow), QString());
        QCOMPARE(sent, (QStringList { QStringLiteral("repay"), QStringLiteral("withdraw") }));
    }

    // The amounts weren't checked for that long, and the user may have left.
    void pastTheLimitTheNextStepIsNotSent()
    {
        Signers signers;
        signers.blocksPass = false;
        int sent = 0;
        QString outcome = QStringLiteral("pending");
        OperationFlow flow(calls([&](const QString& step) { ++sent; return ok(step); },
                                 [&](const QString&) { return receipt(outcome); }, &signers));
        flow.pollMilliseconds = 5;
        flow.patienceMilliseconds = 20;
        flow.limitMilliseconds = 80;
        flow.start(QStringLiteral("close"), QStringLiteral("owner"), { QStringLiteral("repay"), QStringLiteral("withdraw") });
        QTRY_COMPARE(state(flow), QStringLiteral("unknown"));
        QVERIFY(!flow.value().value(QStringLiteral("goesOn")).toBool());
        outcome = QStringLiteral("applied");
        QTRY_COMPARE(state(flow), QStringLiteral("failed"));
        QCOMPARE(error(flow), QStringLiteral("interrupted"));
        QCOMPARE(stepStatus(flow, 0), QStringLiteral("done"));
        QCOMPARE(sent, 1);
    }

    void aSlowActionCanBeStoppedAndSendsNothingMore()
    {
        Signers signers;
        signers.blocksPass = false;
        int sent = 0;
        QString outcome = QStringLiteral("pending");
        OperationFlow flow(calls([&](const QString& step) { ++sent; return ok(step); },
                                 [&](const QString&) { return receipt(outcome); }, &signers));
        flow.pollMilliseconds = 5;
        flow.patienceMilliseconds = 60;
        flow.start(QStringLiteral("close"), QStringLiteral("owner"), { QStringLiteral("repay"), QStringLiteral("withdraw") });
        QTRY_COMPARE(stepStatus(flow, 0), QStringLiteral("pending"));
        QVERIFY(flow.stopWaiting().isEmpty());
        QTRY_VERIFY(flow.value().value(QStringLiteral("canStopWaiting")).toBool());
        QCOMPARE(state(flow), QStringLiteral("running"));
        QCOMPARE(flow.stopWaiting().value(QStringLiteral("transactionId")).toString(), QStringLiteral("repay"));
        outcome = QStringLiteral("applied");
        QTest::qWait(60);
        QCOMPARE(state(flow), QString());
        QCOMPARE(sent, 1);
    }

    void refusesASecondActionWhileOneRuns()
    {
        OperationFlow flow(calls([](const QString& step) { return ok(step); },
                             [](const QString&) { return receipt(QStringLiteral("pending")); } ));
        flow.pollMilliseconds = 5;
        flow.start(QStringLiteral("mint"), QStringLiteral("a"), { QStringLiteral("mint") });
        flow.start(QStringLiteral("repay"), QStringLiteral("b"), { QStringLiteral("repay") });
        QCOMPARE(flow.value().value(QStringLiteral("kind")).toString(), QStringLiteral("mint"));
        flow.clear();
        QCOMPARE(state(flow), QStringLiteral("running"));
    }
};

QTEST_GUILESS_MAIN(OperationFlowTest)
#include "OperationFlowTest.moc"
