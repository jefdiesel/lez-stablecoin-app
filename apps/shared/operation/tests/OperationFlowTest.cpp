#include "OperationFlow.h"

#include "NonceOrder.h"
#include "OperationRecords.h"

#include <memory>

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

    // Nothing was sent yet, so no answer is a failure and not a transaction to wait for.
    void aStepIsCheckedBeforeItIsSent_data()
    {
        QTest::addColumn<QVariantMap>("answer");
        QTest::addColumn<QString>("error");
        QTest::newRow("holds") << QVariantMap { { QStringLiteral("status"), QStringLiteral("ok") } } << QString();
        QTest::newRow("no longer") << QVariantMap { { QStringLiteral("status"), QStringLiteral("error") },
                                                    { QStringLiteral("error"), QStringLiteral("too_late") } }
                                   << QStringLiteral("too_late");
        QTest::newRow("no answer") << QVariantMap() << QStringLiteral("check_unanswered");
    }
    void aStepIsCheckedBeforeItIsSent()
    {
        QFETCH(QVariantMap, answer);
        QFETCH(QString, error);
        QStringList sent;
        QStringList checked;
        Signers signers;
        auto given = calls([&](const QString& step) { sent << step; return ok(step); },
                           [&](const QString&) { return receipt(QStringLiteral("applied")); }, &signers);
        given.check = [&](const QString& step, const QVariantMap&) { checked << step; return answer; };
        OperationFlow flow(given);
        flow.pollMilliseconds = 5;
        flow.start(QStringLiteral("open"), QStringLiteral("owner"), { QStringLiteral("open"), QStringLiteral("mint") });
        QTRY_VERIFY(!flow.isRunning());
        // The first step was the caller's to check.
        QCOMPARE(checked, QStringList { QStringLiteral("mint") });
        QCOMPARE(sent.size(), error.isEmpty() ? 2 : 1);
        QCOMPARE(state(flow), error.isEmpty() ? QStringLiteral("done") : QStringLiteral("failed"));
        QCOMPARE(::error(flow), error);
        QVERIFY(signers.record.isEmpty());
    }
    void aStepWithNothingLeftToDoIsPassedOver()
    {
        QStringList sent;
        OperationFlow::Calls given = calls([&](const QString& step) { sent << step; return ok(QStringLiteral("tx")); },
                                           [](const QString&) { return receipt(QStringLiteral("applied")); });
        given.check = [](const QString& step, const QVariantMap&) {
            return QVariantMap { { QStringLiteral("status"), QStringLiteral("ok") }, { QStringLiteral("skip"), step == QStringLiteral("rest") } };
        };
        OperationFlow flow(given);
        flow.pollMilliseconds = 1;
        flow.start(QStringLiteral("close"), QStringLiteral("owner"),
                   { QStringLiteral("repay"), QStringLiteral("rest"), QStringLiteral("close") }, {});
        QTRY_COMPARE(state(flow), QStringLiteral("done"));
        QCOMPARE(sent, (QStringList { QStringLiteral("repay"), QStringLiteral("close") }));
        QCOMPARE(stepStatus(flow, 1), QStringLiteral("done"));
    }

    void noAnswerToTheSendStaysUnknown()
    {
        OperationFlow flow(calls([](const QString&) { return QVariantMap(); },
                                 [](const QString&) { return QVariantMap(); }));
        flow.start(QStringLiteral("mint"), QStringLiteral("owner"), { QStringLiteral("mint") });
        QTRY_COMPARE(state(flow), QStringLiteral("unknown"));
        QCOMPARE(error(flow), QStringLiteral("submission_unknown"));
    }

    // What the copies of an app keep together. The mark has to outlive the notes: either copy
    // can settle and drop them before the one that runs the action looks.
    void anActionStoppedElsewhereSendsNoMoreSteps()
    {
        const auto context = [](const QString& record) {
            return QVariantMap { { QStringLiteral("recordId"), record }, { QStringLiteral("actionId"), QStringLiteral("a") } };
        };
        const auto record = [&](const QString& id, int current) {
            return QVariantMap { { QStringLiteral("kind"), QStringLiteral("close") }, { QStringLiteral("ownerId"), QStringLiteral("o") },
                                 { QStringLiteral("context"), context(id) }, { QStringLiteral("current"), current },
                                 { QStringLiteral("before"), QVariantMap { { QStringLiteral("o"), QStringLiteral("1") } } },
                                 { QStringLiteral("steps"), QVariantList { 1, 2 } } };
        };
        using namespace OperationRecords;
        QVariantMap records;
        QCOMPARE(save(records, context(QStringLiteral("r1")), record(QStringLiteral("r1"), 0)), QString());
        giveUp(records, record(QStringLiteral("r1"), 0));
        QVERIFY(!records.contains(OPEN));
        // The wallet answers the copy that sent it only now.
        QVariantMap answered = record(QStringLiteral("r1"), 0);
        answered[QStringLiteral("transactionId")] = QStringLiteral("tx");
        QCOMPARE(save(records, context(QStringLiteral("r1")), answered), QStringLiteral("stopped_elsewhere"));
        QCOMPARE(records.value(GIVEN_UP).toList(), QVariantList { answered });
        QVERIFY(!records.contains(OPEN));
        // Settled: only the mark is left, and it still says no.
        QCOMPARE(save(records, context(QStringLiteral("r1")), {}), QString());
        forgetStopped(records);
        QCOMPARE(records.keys(), QStringList { STOPPED });
        QVERIFY(keepValid(records));
        QCOMPARE(save(records, context(QStringLiteral("r2")), record(QStringLiteral("r2"), 1)), QStringLiteral("stopped_elsewhere"));
        // Another action isn't held up.
        QVariantMap other = context(QStringLiteral("r3"));
        other[QStringLiteral("actionId")] = QStringLiteral("b");
        QCOMPARE(save(records, other, record(QStringLiteral("r3"), 0)), QString());
        // Old marks go. So does one after the last step: it would stop nothing.
        records = { { STOPPED, QVariantMap { { QStringLiteral("a"), QStringLiteral("1000") } } } };
        forgetStopped(records);
        QVERIFY(records.isEmpty());
        giveUp(records, record(QStringLiteral("r2"), 1));
        QCOMPARE(records.keys(), QStringList { GIVEN_UP });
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

    // Closed while its submission was still being made: whoever makes it may know.
    void aSubmissionAnEarlierRunStartedIsTakenUp()
    {
        Signers signers;
        QVariantMap answer { { QStringLiteral("state"), QStringLiteral("working") } };
        int sent = 0;
        const auto make = [&] {
            OperationFlow::Calls all = calls([&](const QString& step) { ++sent; return ok(step); },
                                             [](const QString&) { return receipt(QStringLiteral("applied")); }, &signers);
            all.resume = [&](const QVariantMap& context) {
                return context.value(QStringLiteral("job")).toString() == QStringLiteral("j1") ? answer : QVariantMap();
            };
            auto flow = std::make_unique<OperationFlow>(all);
            flow->pollMilliseconds = 5;
            flow->patienceMilliseconds = 0;
            return flow;
        };
        QVariantMap left { { QStringLiteral("kind"), QStringLiteral("mint") }, { QStringLiteral("ownerId"), QStringLiteral("owner") },
                           { QStringLiteral("context"), QVariantMap { { QStringLiteral("recordId"), QStringLiteral("r1") }, { QStringLiteral("job"), QStringLiteral("j1") } } },
                           { QStringLiteral("steps"), QVariantList { QVariantMap { { QStringLiteral("name"), QStringLiteral("mint") }, { QStringLiteral("status"), QStringLiteral("submitting") } } } },
                           { QStringLiteral("current"), 0 },
                           { QStringLiteral("before"), QVariantMap { { QStringLiteral("owner"), QStringLiteral("7") } } } };
        {
            const auto flow = make();
            flow->restore(left);
            QTRY_COMPARE(error(*flow), QStringLiteral("still_working"));
            QVERIFY(!flow->value().value(QStringLiteral("canStopWaiting")).toBool());
            // Then nobody knows any more: the nonces tell.
            answer = {};
            QTRY_COMPARE(error(*flow), QStringLiteral("restored"));
            QVERIFY(flow->value().value(QStringLiteral("canStopWaiting")).toBool());
            answer = { { QStringLiteral("transactionId"), QStringLiteral("aa") } };
            QTRY_COMPARE(state(*flow), QStringLiteral("done"));
        }
        {
            const auto flow = make();
            answer = { { QStringLiteral("error"), QStringLiteral("would_revert") } };
            flow->restore(left);
            QTRY_COMPARE(state(*flow), QStringLiteral("failed"));
            QCOMPARE(error(*flow), QStringLiteral("would_revert"));
            QVERIFY(signers.record.isEmpty());
        }
        QCOMPARE(sent, 0);
    }

    // Closed before anybody knew a transaction of it: blocks without a change say it never left.
    void blocksWithoutAChangeSayThatNothingLeft()
    {
        Signers signers;
        signers.blocksPass = false;
        const auto make = [&] {
            auto flow = std::make_unique<OperationFlow>(calls(ok, [](const QString&) { return receipt(QStringLiteral("unknown")); }, &signers));
            flow->pollMilliseconds = 2;
            return flow;
        };
        const auto untouched = [](const OperationFlow& flow) { return flow.value().value(QStringLiteral("untouched")).toBool(); };
        QVariantMap left { { QStringLiteral("kind"), QStringLiteral("bid") }, { QStringLiteral("ownerId"), QStringLiteral("owner") },
                           { QStringLiteral("context"), QVariantMap { { QStringLiteral("recordId"), QStringLiteral("r1") } } },
                           { QStringLiteral("steps"), QVariantList { QVariantMap { { QStringLiteral("name"), QStringLiteral("bid") }, { QStringLiteral("status"), QStringLiteral("submitting") } } } },
                           { QStringLiteral("current"), 0 },
                           { QStringLiteral("before"), QVariantMap { { QStringLiteral("owner"), QStringLiteral("7") } } } };
        {
            const auto flow = make();
            flow->restore(left);
            QTest::qWait(60);
            signers.block += OperationFlow::BLOCKS_TO_WAIT - 1;
            QTest::qWait(60);
            QVERIFY(!untouched(*flow));
            // A network that doesn't answer says nothing.
            signers.readable = false;
            signers.block += 5;
            QTest::qWait(60);
            QVERIFY(!untouched(*flow));
            signers.readable = true;
            QTRY_VERIFY(untouched(*flow));
            QCOMPARE(state(*flow), QStringLiteral("unknown"));
            QVERIFY(!signers.record.isEmpty());
            // It had left after all: the next read takes it back, before it counts as over.
            ++signers.nonce;
            QTRY_VERIFY(!untouched(*flow));
            QCOMPARE(state(*flow), QStringLiteral("unknown"));
            // So does a network that is behind.
            signers.nonce = 7;
            QTRY_VERIFY(untouched(*flow));
            signers.nonce = 6;
            QTRY_VERIFY(!untouched(*flow));
        }
        // Fast blocks don't say it while another process could still be making it.
        signers.nonce = 7;
        signers.blocksPass = true;
        {
            const auto flow = make();
            flow->limitMilliseconds = 2500;
            QVariantMap fresh = left;
            fresh[QStringLiteral("sentAt")] = QString::number(QDateTime::currentMSecsSinceEpoch());
            flow->restore(fresh);
            QTRY_VERIFY_WITH_TIMEOUT(flow->value().value(QStringLiteral("blocks")).toInt() > OperationFlow::BLOCKS_TO_WAIT, 2000);
            QVERIFY(!untouched(*flow));
            QTRY_VERIFY(untouched(*flow));
        }
        // Gone through while the app was closed.
        signers.nonce = 8;
        signers.blocksPass = true;
        {
            const auto flow = make();
            flow->restore(left);
            QTRY_VERIFY(flow->value().value(QStringLiteral("blocks")).toInt() > 2 * OperationFlow::BLOCKS_TO_WAIT);
            QVERIFY(!untouched(*flow));
            QVERIFY(flow->value().value(QStringLiteral("mayBeIncluded")).toBool());
        }
        // One that has a transaction did leave.
        signers.nonce = 7;
        left[QStringLiteral("transactionId")] = QStringLiteral("aa");
        const auto flow = make();
        flow->restore(left);
        QTRY_VERIFY(flow->value().value(QStringLiteral("blocks")).toInt() > 2 * OperationFlow::BLOCKS_TO_WAIT);
        QVERIFY(!untouched(*flow));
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

    // A laptop that slept: the first answers after it are missing, because its network isn't back yet.
    void timeAsleepIsNotTheSilenceOfTheNetwork()
    {
        int sent = 0, asked = 0;
        bool awake = false;
        OperationFlow flow(calls([&](const QString& step) { ++sent; return ok(step); }, [&](const QString&) {
            if (!awake)
                return receipt(QStringLiteral("pending"));
            return ++asked < 3 ? QVariantMap() : receipt(QStringLiteral("applied"));
        }));
        flow.pollMilliseconds = 5;
        flow.patienceMilliseconds = 400;
        QStringList seen;
        connect(&flow, &OperationFlow::changed, this, [&] { seen << state(flow); });
        flow.start(QStringLiteral("mint"), QStringLiteral("owner"), { QStringLiteral("mint") });
        QTest::qWait(20);
        QTest::qSleep(600);
        awake = true;
        QTRY_COMPARE(state(flow), QStringLiteral("done"));
        QVERIFY2(!seen.contains(QStringLiteral("unknown")), qPrintable(seen.join(QLatin1Char(' '))));
        QCOMPARE(sent, 1);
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
