#include "PrivatePath.h"

#include <QtTest>

// The plan against a chain small enough to read: every step is applied as the program would,
// and after each one the plan is made again from the chain alone.
namespace {

using PrivatePath::Chain;
using PrivatePath::Plan;
using PrivatePath::Step;

const QString OWNER = QStringLiteral("owner");
const QString FEE = QStringLiteral("10");

QString word(const QVariantMap& map, const char* key) { return map.value(QLatin1String(key)).toString(); }

struct World {
    Chain chain;
    QMap<QString, QVariantMap> all;
    QStringList privates;
    // What a step takes, by its name; 3 when it isn't here.
    QMap<QString, QString> costs;
    QVariantMap accounts { { PrivatePath::TILL, "till" }, { PrivatePath::COINS, "coins" },
                           { PrivatePath::BACK, "back" }, { PrivatePath::CHANGE, "change" } };

    World()
    {
        for (const char* id : { "owner", "till" }) add(QLatin1String(id), false);
        for (const char* id : { "coins", "back", "change" }) add(QLatin1String(id), true);
    }
    void add(const QString& id, bool hidden, const char* native = "0", const QVariant& collateral = {}, const QVariant& stable = {})
    {
        all[id] = { { "accountId", id }, { "native", native }, { "collateral", collateral }, { "stablecoin", stable },
                    { "canHold", collateral.isNull() && stable.isNull() } };
        if (hidden && !privates.contains(id)) privates << id;
        refresh();
    }
    void refresh()
    {
        chain.funds.clear();
        chain.savings.clear();
        for (auto row = all.cbegin(); row != all.cend(); ++row) {
            chain.funds[row.key()] = row.value();
            if (privates.contains(row.key())) chain.savings << row.value();
        }
    }
    void move(const QString& id, const QString& asset, const QString& much, bool in)
    {
        QVariantMap& row = all[id];
        QVERIFY2(!row.value(asset).isNull(), qPrintable(id + " can't hold " + asset));
        const QString have = row.value(asset).toString();
        QVERIFY2(in || PrivatePath::isZero(PrivatePath::difference(much, have)), qPrintable(id + " holds less " + asset));
        row[asset] = in ? PrivatePath::sum(have, much) : PrivatePath::difference(have, much);
    }
    void apply(const Step& step)
    {
        const QVariantMap& r = step.request;
        move(word(r, "feePayerId"), QStringLiteral("native"), costs.value(step.name, QStringLiteral("3")), false);
        // Its nonce tells whether the step went through: it signs all of them.
        QVERIFY(word(r, "feePayerId") == OWNER || word(r, "signerId") == OWNER);
        if (step.method == QStringLiteral("prepareHolding")) {
            all[word(r, "accountId")][word(r, "asset")] = "0";
            all[word(r, "accountId")]["canHold"] = false;
        } else if (step.method == QStringLiteral("transferFunds")) {
            move(word(r, "fromId"), word(r, "asset"), word(r, "amount"), false);
            move(word(r, "toId"), word(r, "asset"), word(r, "amount"), true);
        } else if (step.method == QStringLiteral("openPosition")) {
            const QString much = word(r, "initialCollateralAmount");
            move(OWNER, QStringLiteral("collateral"), much, false);
            chain.hasPosition = true;
            chain.collateral = much;
            chain.debt = "0";
        } else if (step.method == QStringLiteral("depositCollateral")) {
            move(OWNER, QStringLiteral("collateral"), word(r, "amount"), false);
            chain.collateral = PrivatePath::sum(chain.collateral, word(r, "amount"));
        } else if (step.method == QStringLiteral("generateDebt")) {
            move(word(r, "userStablecoinHoldingId"), QStringLiteral("stablecoin"), word(r, "amount"), true);
            chain.debt = PrivatePath::sum(chain.debt, word(r, "amount"));
        } else if (step.method == QStringLiteral("withdrawCollateral")) {
            move(word(r, "userCollateralHoldingId"), QStringLiteral("collateral"), word(r, "amount"), true);
            chain.collateral = PrivatePath::difference(chain.collateral, word(r, "amount"));
        } else if (step.method == QStringLiteral("repayDebt")) {
            move(word(r, "userStablecoinHoldingId"), QStringLiteral("stablecoin"), word(r, "amount"), false);
            chain.debt = PrivatePath::difference(chain.debt, word(r, "amount"));
        } else if (word(r, "expectedStep") == QStringLiteral("repay")) {
            move(word(r, "userStablecoinHoldingId"), QStringLiteral("stablecoin"), chain.debt, false);
            chain.debt = "0";
        } else if (word(r, "expectedStep") == QStringLiteral("close")) {
            QVERIFY(chain.debt == "0" && chain.collateral == "0");
            chain.hasPosition = false;
        } else {
            QFAIL("a step the program doesn't have");
        }
        refresh();
    }
    // Runs it to the end; after each step what is left must be what was planned at the start.
    // `later` is what the network sets aside from the second step on, when it isn't the same.
    QStringList run(QVariantMap request, const QString& later = {})
    {
        const QStringList planned = PrivatePath::plan(request, accounts, chain).names();
        QStringList left = planned;
        while (!left.isEmpty()) {
            const Plan now = PrivatePath::plan(request, accounts, chain);
            if (now.names() != left || !now.error.isEmpty()) {
                qWarning() << "planned" << left << "now" << now.names() << now.error;
                return { QStringLiteral("DIFFERENT") };
            }
            apply(now.steps.first());
            if (QTest::currentTestFailed()) return { QStringLiteral("FAILED") };
            left.removeFirst();
            if (!later.isEmpty())
                request["feeEach"] = later;
        }
        return planned;
    }
};

QVariantMap ask(const char* operation, const char* collateral = "0", const char* stablecoins = "0")
{
    return { { "operation", operation }, { "ownerId", OWNER }, { "feeEach", FEE },
             { "collateralAmount", collateral }, { "stablecoinAmount", stablecoins }, { "maximumBurn", stablecoins } };
}

} // namespace

class PrivatePathTest : public QObject {
    Q_OBJECT

private slots:
    void opensAndClosesWithEverythingBackInPrivate()
    {
        World world;
        world.add("savings", true, "1000", "500", {});
        QCOMPARE(world.run(ask("open", "300", "100")),
                 (QStringList { "fund", "keep", "supply", "open", "purse", "mint" }));
        QCOMPARE(world.all["coins"]["stablecoin"].toString(), QString("100"));
        // The fee is paid from other stablecoins.
        world.add("bought", true, "0", {}, "20");
        world.chain.debt = "105";
        QCOMPARE(world.run(ask("close", "0", "110")),
                 (QStringList { "till", "settle", "settle", "repay", "back", "withdraw", "close", "sweep", "refund" }));
        // Nothing is left on a public account.
        for (const char* id : { "owner", "till" })
            for (const char* asset : { "collateral", "stablecoin" })
                QVERIFY(PrivatePath::isZero(world.all[id][asset].toString()));
        QCOMPARE(world.all["owner"]["native"].toString(), QString("0"));
        QCOMPARE(world.all["back"]["collateral"].toString(), QString("300"));
    }

    void singleChangesPassThroughThePositionsOwnAccounts()
    {
        World world;
        world.add("savings", true, "1000", "500", {});
        QCOMPARE(world.run(ask("open", "300")), (QStringList { "fund", "keep", "supply", "open" }));
        QCOMPARE(world.run(ask("deposit", "50")), (QStringList { "supply", "deposit" }));
        world.run(ask("mint", "0", "100"));
        QCOMPARE(world.run(ask("mint", "0", "10")), QStringList { "mint" });
        QCOMPARE(world.run(ask("withdraw", "20")), (QStringList { "back", "withdraw" }));
        world.accounts[PrivatePath::TILL] = "till";
    }

    // The sources are named nowhere, the owner pays, and only new accounts take anything out.
    void takesFromTheLargestAndNeverPaysOutToSavings()
    {
        World world;
        world.add("small", true, "20", "100", {});
        world.add("large", true, "1000", "400", {});
        const Plan plan = PrivatePath::plan(ask("open", "450"), world.accounts, world.chain);
        QCOMPARE(plan.names(), (QStringList { "fund", "keep", "supply", "supply", "open" }));
        QCOMPARE(plan.steps[0].request["feePayerId"].toString(), QString("large"));
        QCOMPARE(plan.steps[2].request["amount"].toString(), QString("400"));
        QCOMPARE(plan.steps[3].request["amount"].toString(), QString("50"));
        for (int step = 1; step < 5; ++step)
            QCOMPARE(plan.steps[step].request["feePayerId"].toString(), OWNER);
    }

    void saysWhatIsMissingAndPlansNothingBehindIt()
    {
        World world;
        world.add("savings", true, "1000", "100", {});
        Plan plan = PrivatePath::plan(ask("open", "300"), world.accounts, world.chain);
        QCOMPARE(plan.error, QString("private_collateral_short"));
        QCOMPARE(plan.shortBy, QString("200"));
        world.add("savings", true, "12", "300", {});
        plan = PrivatePath::plan(ask("open", "300"), world.accounts, world.chain);
        QCOMPARE(plan.error, QString("private_native_short"));
    }

    // A position from public accounts keeps stablecoins on its owner, which then can't take
    // the collateral token.
    void aPositionOpenedPubliclyIsLeftToThePublicWay()
    {
        World world;
        world.add("savings", true, "1000", "100", {});
        world.add(OWNER, false, "1000", {}, "5");
        world.chain.hasPosition = true;
        world.chain.collateral = "10";
        QCOMPARE(PrivatePath::plan(ask("deposit", "5"), world.accounts, world.chain).error, QString("owner_in_use"));
    }

    // Closed, and the application was gone before the last steps.
    void whatIsLeftAfterAClosingIsStillBroughtBack()
    {
        World world;
        world.add(OWNER, false, "500", "0", {});
        world.add("till", false, "0", {}, "7");
        QCOMPARE(world.run(ask("close")), (QStringList { "purse", "sweep", "refund" }));
        QCOMPARE(PrivatePath::plan(ask("close"), world.accounts, world.chain).names(), QStringList());
    }

    void anOpeningGivenUpComesBack()
    {
        World world;
        world.add(OWNER, false, "500", "300", {});
        QCOMPARE(world.run(ask("hide")), (QStringList { "back", "unlock", "refund" }));
    }

    // The private account that pays for the last step must hold what the network sets aside.
    void withoutAPrivatePayerOneFeeStays()
    {
        World world;
        world.add(OWNER, false, "500", "0", {});
        world.add("savings", true, "10", {}, {});
        const Plan plan = PrivatePath::plan(ask("hide"), world.accounts, world.chain);
        QCOMPARE(plan.names(), QStringList { "refund" });
        QCOMPARE(plan.steps.first().request["feePayerId"].toString(), OWNER);
        QCOMPARE(plan.steps.first().request["amount"].toString(), QString("490"));
        world.add("savings", true, "11", {}, {});
        const Plan all = PrivatePath::plan(ask("hide"), world.accounts, world.chain);
        QCOMPARE(all.steps.first().request["feePayerId"].toString(), QString("savings"));
        QCOMPARE(all.steps.first().request["signerId"].toString(), OWNER);
        QCOMPARE(all.steps.first().request["amount"].toString(), QString("500"));
    }

    // A typed amount isn't cut down in silence, and a private account pays where it has to.
    void aTypedAmountMovesInFullOrNotAtAll()
    {
        World world;
        world.add(OWNER, false, "500", "0", {});
        const auto typed = [&](const char* much) {
            QVariantMap request = ask("hide");
            request["assets"] = QStringList { "native" };
            request["nativeAmount"] = much;
            return PrivatePath::plan(request, world.accounts, world.chain);
        };
        QCOMPARE(typed("490").steps.first().request["amount"].toString(), QString("490"));
        QCOMPARE(typed("491").error, QString("a_fee_stays"));
        QCOMPARE(typed("491").shortBy, QString("490"));
        QCOMPARE(typed("501").error, QString("more_than_there_is"));
        QCOMPARE(typed("0").error, QString("not_worth_moving"));
        world.add("savings", true, "11", {}, {});
        for (const char* much : { "491", "500" }) {
            const Plan plan = typed(much);
            QCOMPARE(plan.steps.first().request["amount"].toString(), QString(much));
            QCOMPARE(plan.steps.first().request["feePayerId"].toString(), QString("savings"));
        }
        // Between one fee and two it can't pay itself.
        world.add(OWNER, false, "15", "0", {});
        QCOMPARE(typed("12").steps.first().request["amount"].toString(), QString("12"));
        QCOMPARE(typed("12").steps.first().request["feePayerId"].toString(), QString("savings"));
    }

    // An account with nothing to pay with. Another public account isn't asked: the transaction
    // would name both.
    void aPrivateAccountPaysForOneThatCannot()
    {
        World world;
        world.add(OWNER, false, "0", "300", {});
        world.add("savings", true, "1000", {}, {});
        QVariantMap request = ask("hide");
        request["assets"] = QStringList { "collateral" };
        request["payer"] = "savings";
        for (const Step& step : PrivatePath::plan(request, world.accounts, world.chain).steps) {
            QCOMPARE(step.request["feePayerId"].toString(), QString("savings"));
            QCOMPARE(step.request["signerId"].toString(), OWNER);
        }
        world.add("savings", true, "9", {}, {});
        QCOMPARE(PrivatePath::plan(request, world.accounts, world.chain).error, QString("private_native_short"));
        world.add("savings", true, "1000", {}, {});
        QCOMPARE(world.run(request), (QStringList { "back", "unlock" }));
    }

    void lessThanItsOwnFeeIsLeftAndSaidSo()
    {
        World world;
        world.add("savings", true, "1000", {}, {});
        world.add(OWNER, false, "6", "0", {});
        QVariantMap request = ask("hide");
        request["assets"] = QStringList { "native" };
        request["estimatedFee"] = "6";
        QCOMPARE(PrivatePath::plan(request, world.accounts, world.chain).error, QString("not_worth_moving"));
        // A closing with that little left is simply done.
        QCOMPARE(PrivatePath::plan(ask("close"), world.accounts, world.chain).error, QString());
        world.add(OWNER, false, "7", "0", {});
        QCOMPARE(PrivatePath::plan(request, world.accounts, world.chain).names(), QStringList { "refund" });
    }

    // Moving one thing leaves the others alone, above all the fees of a position.
    void movesOnlyWhatWasAskedFor()
    {
        World world;
        world.add(OWNER, false, "500", "300", {});
        QVariantMap request = ask("hide");
        request["assets"] = QStringList { "collateral" };
        QCOMPARE(world.run(request), (QStringList { "back", "unlock" }));
        request["assets"] = QStringList { "native" };
        request["nativeAmount"] = "120";
        const Plan plan = PrivatePath::plan(request, world.accounts, world.chain);
        QCOMPARE(plan.names(), QStringList { "refund" });
        QCOMPARE(plan.steps.first().request["amount"].toString(), QString("120"));
    }

    // What steps took on a local chain. An action that may begin must not stop halfway for its
    // fees, however little the private account that pays them holds.
    void neverBeginsWhatItCannotPayToTheEnd()
    {
        const QMap<QString, QString> measured {
            { "fund", "5180288" }, { "keep", "337592" }, { "supply", "5275680" }, { "open", "1317664" },
            { "purse", "5308544" }, { "mint", "7157640" }, { "deposit", "589232" }, { "till", "340000" },
            { "settle", "5293696" }, { "repay", "2285000" }, { "back", "5308384" }, { "withdraw", "6792000" } };
        for (const char* operation : { "open", "deposit", "repay", "withdraw" }) {
            int began = 0;
            int refused = 0;
            for (int held = 5'000'000; held < 90'000'000; held += 50'000) {
                World world;
                world.costs = measured;
                world.add("savings", true, QByteArray::number(held).constData(), "500", {});
                world.add("bought", true, "0", {}, "200");
                const bool opens = QLatin1String(operation) == QLatin1String("open");
                if (!opens) {
                    world.add(OWNER, false, "0", "0", {});
                    world.chain.hasPosition = true;
                    world.chain.collateral = "400";
                    world.chain.debt = "150";
                }
                QVariantMap request = ask(operation, QLatin1String(operation) == QLatin1String("repay") ? "0" : "300",
                                          opens ? "100" : "0");
                if (QLatin1String(operation) == QLatin1String("repay"))
                    request["stablecoinAmount"] = "100";
                request["feeEach"] = "8348000";
                request["estimatedFee"] = "5180024";
                if (!PrivatePath::plan(request, world.accounts, world.chain).error.isEmpty()) {
                    ++refused;
                    continue;
                }
                ++began;
                const QStringList steps = world.run(request, "8434163");
                QVERIFY2(steps.size() > 1, qPrintable(QStringLiteral("%1 with %2: %3").arg(operation).arg(held).arg(steps.join(' '))));
            }
            QVERIFY(began > 0 && refused > 0);
        }
    }

    // An account with nothing for its closing gets it, and gives back what wasn't used.
    void aClosingThatNeedsFeesGivesTheRestBack()
    {
        for (const char* has : { "0", "1", "40", "200" }) {
            World world;
            world.add("savings", true, "1000", "0", "500");
            world.add(OWNER, false, has, "0", {});
            world.chain.hasPosition = true;
            world.chain.collateral = "300";
            world.chain.debt = "100";
            QVariantMap request = ask("close");
            request["maximumBurn"] = "110";
            const QStringList steps = world.run(request);
            QVERIFY2(steps.last() == "refund", qPrintable(steps.join(' ')));
            QVERIFY2(word(world.all[OWNER], "native").toInt() <= 3, qPrintable(word(world.all[OWNER], "native")));
        }
    }

    // What the person is told before it starts is what then happens, if the fees are as expected.
    void whatIsSaidAboutTheMoneyIsWhatHappens()
    {
        const QMap<QString, QString> usual { { "fund", "20" }, { "keep", "10" }, { "supply", "20" }, { "open", "10" },
            { "purse", "20" }, { "mint", "30" }, { "deposit", "10" }, { "back", "20" }, { "withdraw", "30" } };
        World world;
        world.costs = usual;
        world.add("savings", true, "100000", "900", {});
        const auto funds = [&] { return word(world.all["savings"], "native").toInt(); };
        const auto stays = [&] { return word(world.all[OWNER], "native").toInt(); };
        for (QVariantMap request : { ask("open", "300", "100"), ask("deposit", "100"), ask("withdraw", "50") }) {
            request["feeEach"] = "32";
            request["estimatedFee"] = "20";
            const Plan plan = PrivatePath::plan(request, world.accounts, world.chain);
            const int had = funds(), owned = stays();
            QVERIFY(world.run(request).size() > 1);
            QCOMPARE(plan.leaves.toInt(), had - funds());
            QCOMPARE(plan.stays.toInt(), stays());
            QCOMPARE(plan.fees.toInt(), had + owned - funds() - stays());
        }
        // Nothing is said to stay where everything is taken away.
        QCOMPARE(PrivatePath::plan(ask("close"), world.accounts, world.chain).stays, QString());
        // A plan that can't begin promises nothing.
        World poor;
        poor.add("savings", true, "1", "900", {});
        QCOMPARE(PrivatePath::plan(ask("open", "300"), poor.accounts, poor.chain).leaves, QString());
    }

    // The price of a fee rises while an action runs. Before each step the network's refusal, or the
    // module's, comes before anything is proven or sent if the payer can't cover what is set aside.
    // Then the action goes on from there at the new price, and everything comes back at the end.
    // Always the same 90 cases: nothing in them is drawn by chance.
    void aFeeThatRisesInBetweenStrandsNothing()
    {
        const QMap<QString, int> measured { { "fund", 5180288 }, { "keep", 337592 }, { "supply", 5275680 }, { "open", 1317664 },
            { "purse", 5308544 }, { "mint", 7157640 }, { "till", 340000 }, { "settle", 5293696 }, { "repay", 2285000 },
            { "back", 5308384 }, { "unlock", 5294000 }, { "withdraw", 6792000 }, { "close", 147000 }, { "sweep", 5293000 },
            { "hidecoins", 5294000 }, { "refund", 5181000 } };
        int stopped = 0, through = 0;
        QMap<QString, int> ends;
        for (const int percent : { 100, 110, 125, 150, 200, 400 })
            for (int rises = 1; rises < 6; ++rises) // before which step
                for (const int room : { 0, 20'000'000, 200'000'000 }) {
                    World world;
                    world.add("bought", true, "0", {}, "200");
                    QVariantMap request = ask("open", "300", "100");
                    request["feeEach"] = "8348000";
                    request["estimatedFee"] = "5180024";
                    // The least it can begin with, and more.
                    int held = 20'000'000;
                    for (;; held += 50'000) {
                        world.add("savings", true, QByteArray::number(held).constData(), "500", {});
                        if (PrivatePath::plan(request, world.accounts, world.chain).error.isEmpty()) break;
                    }
                    world.add("savings", true, QByteArray::number(held + room).constData(), "500", {});
                    qint64 put = held + room, paid = 0;
                    // As the app does it: the steps are fixed at the start, and each is sent only
                    // if it is still the next one.
                    const auto run = [&](QVariantMap asked, int& sent) {
                        QStringList planned = PrivatePath::plan(asked, world.accounts, world.chain).names();
                        while (true) {
                            const Plan now = PrivatePath::plan(asked, world.accounts, world.chain);
                            if (!now.error.isEmpty() || planned.isEmpty()) return now.error;
                            static const QStringList cleaning { "purse", "sweep", "refund" };
                            const QString step = planned.takeFirst();
                            if (now.names().value(0) != step) {
                                if (cleaning.contains(step) && !now.names().contains(step)
                                    && (now.steps.isEmpty() || cleaning.contains(now.names().first()))) continue;
                                return now.names().value(0) == "fund" ? QStringLiteral("fees_went_up") : QStringLiteral("DIFFERENT ") + step + " " + now.names().join(",");
                            }
                            const int price = sent >= rises ? percent : 100;
                            const Step& next = now.steps.first();
                            const qint64 has = word(world.all[word(next.request, "feePayerId")], "native").toLongLong();
                            const bool moves = word(next.request, "asset") == "native" && next.method == "transferFunds"
                                && word(next.request, "fromId") == word(next.request, "feePayerId");
                            if (has - (moves ? word(next.request, "amount").toLongLong() : 0) < (word(next.request, "feePayerId") == OWNER ? 8434163LL : 8348000LL) * price / 100)
                                return QStringLiteral("fee_payer_short");
                            const qint64 fee = qint64(measured.value(next.name)) * price / 100;
                            world.costs[next.name] = QString::number(fee);
                            world.apply(next);
                            paid += fee;
                            ++sent;
                            if (QTest::currentTestFailed()) return QStringLiteral("FAILED");
                        }
                    };
                    int step = 0;
                    QString why = run(request, step);
                    QVERIFY2(why.isEmpty() || why == "fee_payer_short" || why == "private_native_short" || why == "fees_went_up", qPrintable(why));
                    ++ends[why.isEmpty() ? why : QStringLiteral("%1 at %2 %").arg(why).arg(percent)];
                    why.isEmpty() ? ++through : ++stopped;
                    // At the new price, with more money if there isn't enough; first the opening,
                    // then the closing.
                    request["feeEach"] = QString::number(8434163LL * percent / 100);
                    request["estimatedFee"] = QString::number(5180024LL * percent / 100);
                    world.add("later", true, "400000000");
                    put += 400'000'000;
                    const QString afterwards = run(request, step);
                    QVERIFY2(afterwards.isEmpty(), qPrintable(afterwards));
                    QCOMPARE(world.chain.collateral, QString("300"));
                    QCOMPARE(world.chain.debt, QString("100"));
                    QVariantMap closing = request;
                    closing["operation"] = "close";
                    closing["collateralAmount"] = "0";
                    closing["maximumBurn"] = "100";
                    const QString closed = run(closing, step);
                    QVERIFY2(closed.isEmpty(), qPrintable(closed));
                    QVERIFY(!world.chain.hasPosition);
                    qint64 left = 0, back = 0, coins = 0;
                    for (const QString& id : std::as_const(world.privates)) {
                        left += word(world.all[id], "native").toLongLong();
                        back += word(world.all[id], "collateral").toLongLong();
                        coins += word(world.all[id], "stablecoin").toLongLong();
                    }
                    QCOMPARE(back, 500);
                    QCOMPARE(coins, 200);
                    // All but the fees, and nothing waits on the position's account.
                    const qint64 rest = word(world.all[OWNER], "native").toLongLong();
                    QCOMPARE(left + rest + paid, put);
                    QCOMPARE(rest, 0);
                }
        QVERIFY(stopped > 0 && through > 0);
        qInfo() << through << "went through," << stopped << "stopped before a step and went on" << ends;
    }

    // The amount is public. With the payer's balance in it, it would tell that balance.
    void whatThePositionGetsForFeesDoesNotFollowWhatThePayerHolds()
    {
        QSet<QString> seen;
        for (int held = 0; held < 400; ++held) {
            World world;
            world.add("savings", true, QByteArray::number(held).constData(), "500", {});
            const Plan plan = PrivatePath::plan(ask("open", "300"), world.accounts, world.chain);
            if (plan.error.isEmpty())
                seen << plan.steps.first().request["amount"].toString();
            else
                QCOMPARE(plan.error, QString("private_native_short"));
        }
        QCOMPARE(seen.size(), 3);
    }

    // An account that is made and never used is one a restore counts as the end.
    void makesOnlyTheAccountsItUses()
    {
        World world;
        world.add(OWNER, false, "500", "300", {});
        QCOMPARE(PrivatePath::accountsFor(ask("hide"), world.chain), (QStringList { PrivatePath::CHANGE, PrivatePath::BACK }));
        world.chain.hasPosition = true;
        world.chain.collateral = "300";
        world.chain.debt = "0";
        world.add(OWNER, false, "500", "0", {});
        QCOMPARE(PrivatePath::accountsFor(ask("close"), world.chain), (QStringList { PrivatePath::CHANGE, PrivatePath::BACK }));
        world.chain.debt = "5";
        QCOMPARE(PrivatePath::accountsFor(ask("close"), world.chain).size(), 4);
        // Stablecoins left on the account repayments go through.
        QVariantMap request = ask("hide");
        request["accounts"] = QVariantMap { { PrivatePath::TILL, "till" } };
        world.add(OWNER, false, "500", "0", {});
        world.add("till", false, "0", {}, "7");
        QCOMPARE(PrivatePath::accountsFor(request, world.chain), (QStringList { PrivatePath::CHANGE, PrivatePath::COINS }));
    }

    void amountsUpToTheLargest()
    {
        const QString largest = "340282366920938463463374607431768211455";
        QCOMPARE(PrivatePath::difference(largest, "1"), QString("340282366920938463463374607431768211454"));
        QCOMPARE(PrivatePath::sum("99999999999999999999", "1"), QString("100000000000000000000"));
        QVERIFY(PrivatePath::isZero("340282366920938463463374607431768211456"));
        QVERIFY(PrivatePath::isZero("-1"));
        QVERIFY(PrivatePath::isZero(""));
    }
};

QTEST_GUILESS_MAIN(PrivatePathTest)
#include "PrivatePathTest.moc"
