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

} // namespace

class OperationFlowTest : public QObject {
    Q_OBJECT

private slots:
    void sendsTheNextStepOnlyAfterTheLastWasApplied()
    {
        QStringList sent;
        QString first = QStringLiteral("pending");
        OperationFlow flow({ [&](const QString& step) { sent << step; return ok(step); },
                             [&](const QString& id) { return receipt(id == QStringLiteral("open") ? first : QStringLiteral("applied")); } });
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
            OperationFlow flow({ [](const QString& step) { return ok(step); },
                                 [&](const QString&) { return receipt(outcome); } });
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

    void aReadThatDoesNotShowTheTransactionIsBehind()
    {
        const auto row = [](const char* collateral, const char* debt) {
            return QVariantMap { { QStringLiteral("ownerId"), QStringLiteral("me") },
                                 { QStringLiteral("standing"), QVariantMap { { QStringLiteral("collateralAmount"), QLatin1String(collateral) },
                                                                             { QStringLiteral("normalizedDebtAmount"), QLatin1String(debt) } } } };
        };
        const QString me = QStringLiteral("me");
        const QString none = positionMark({}, {}, me);
        const QString before = positionMark({ row("30", "10") }, {}, me);
        // After an open, still absent; after a mint, the same debt; after a close, still there.
        QVERIFY(isBehind(none, positionMark({}, {}, me)));
        QVERIFY(isBehind(before, positionMark({ row("30", "10") }, {}, me)));
        QVERIFY(!isBehind(none, before));
        QVERIFY(!isBehind(before, positionMark({ row("30", "11") }, {}, me)));
        QVERIFY(!isBehind(before, positionMark({ row("31", "10") }, {}, me)));
        QVERIFY(!isBehind(before, none));
        // An account that couldn't be read is not an account without a position.
        QVERIFY(isBehind(before, positionMark({}, { me }, me)));
        QVERIFY(!isBehind(before, positionMark({}, { QStringLiteral("other") }, me)));
    }

    void aRevertedTransactionStopsTheRest()
    {
        QStringList sent;
        OperationFlow flow({ [&](const QString& step) { sent << step; return ok(step); },
                             [](const QString&) { return receipt(QStringLiteral("reverted")); } });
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
        OperationFlow flow({ [](const QString&) {
                                return QVariantMap { { QStringLiteral("status"), QStringLiteral("error") },
                                                     { QStringLiteral("error"), QStringLiteral("wallet_submission_failed") },
                                                     { QStringLiteral("reason"), QStringLiteral("why") } };
                            },
                            [](const QString&) { return QVariantMap(); } });
        flow.start(QStringLiteral("mint"), QStringLiteral("owner"), { QStringLiteral("mint") });
        QTRY_COMPARE(state(flow), QStringLiteral("failed"));
        QCOMPARE(flow.value().value(QStringLiteral("reason")).toString(), QStringLiteral("why"));
    }

    // An unanswered receipt says nothing about the transaction: never send it again.
    void waitsWithoutResendingThenSaysItDoesNotKnow()
    {
        int sent = 0;
        OperationFlow flow({ [&](const QString& step) { ++sent; return ok(step); },
                             [](const QString&) {
                                 return QVariantMap { { QStringLiteral("status"), QStringLiteral("error") },
                                                      { QStringLiteral("error"), QStringLiteral("account_read_failed") } };
                             } });
        flow.pollMilliseconds = 5;
        flow.patienceMilliseconds = 40;
        flow.start(QStringLiteral("mint"), QStringLiteral("owner"), { QStringLiteral("mint") });
        QTRY_COMPARE(state(flow), QStringLiteral("failed"));
        QCOMPARE(flow.value().value(QStringLiteral("error")).toString(), QStringLiteral("inclusion_timeout"));
        QCOMPARE(sent, 1);
    }

    void refusesASecondActionWhileOneRuns()
    {
        OperationFlow flow({ [](const QString& step) { return ok(step); },
                             [](const QString&) { return receipt(QStringLiteral("pending")); } });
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
