// The planner moved into stablecoin_module. Until the app calls it there, both must give the
// same answers: the whole plan, every error and every shortBy, and the accounts to make.
// On the same cases, drawn by chance from a printed seed: PRIVATE_PATH_SEED, PRIVATE_PATH_CASES.
#include "PrivatePath.h"
#include "private_path.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

#include <random>

namespace moved = stablecoin_module::private_path;
using moved::Json;

namespace {

Json converted(const QVariant& value)
{
    const QByteArray text = QJsonDocument(QJsonObject { { "v", QJsonValue::fromVariant(value) } }).toJson(QJsonDocument::Compact);
    return Json::parse(text.toStdString()).at("v");
}

Json strings(const QStringList& list) { return converted(QVariant(list)); }

template <class Plan, class Text, class Request>
Json written(const Plan& plan, Text text, Request request)
{
    Json steps = Json::array();
    for (const auto& step : plan.steps)
        steps.push_back({ { "name", text(step.name) }, { "method", text(step.method) }, { "proof", step.proof },
                          { "most", text(step.most) }, { "request", request(step.request) } });
    return { { "steps", steps }, { "error", text(plan.error) }, { "shortBy", text(plan.shortBy) }, { "fees", text(plan.fees) },
             { "leaves", text(plan.leaves) }, { "stays", text(plan.stays) }, { "proofs", plan.proofs() } };
}

struct Dice {
    std::mt19937_64 engine;
    int upTo(int most) { return int(engine() % quint64(most + 1)); }
    template <class T> T of(std::initializer_list<T> list) { return *(list.begin() + upTo(int(list.size()) - 1)); }

    // None, a few, what a journey holds, more than a double can count, up to the largest there
    // is and one beyond it; and now and then no amount at all.
    QString amount()
    {
        switch (upTo(11)) {
        case 0: return "0";
        case 1: case 2: return QString::number(upTo(40));
        case 3: case 4: case 5: return QString::number(upTo(100'000'000));
        case 6: return QString::number(qulonglong(engine() >> 1));
        case 7: return of<QString>({ "9007199254740993", "18446744073709551615", "18446744073709551616" });
        case 8: return QString::number(qulonglong(engine())) + QString::number(qulonglong(engine() % 1'000'000'000)).rightJustified(9, '0');
        case 9: return of<QString>({ "340282366920938463463374607431768211455", "340282366920938463463374607431768211456", "170141183460469231731687303715884105728" });
        case 10: return of<QString>({ "", "-1", "1.5", "0x10", "007", " 5", "five", "1e3" });
        default: return QString::number(8'000'000 + upTo(20'000'000));
        }
    }
    // Far more than any network asks. Past 30 digits the arithmetic of both runs over, and then
    // neither has an answer.
    QString fee() { return of<QString>({ "", "0", "1", "five", "999999999999999999", QString::number(qulonglong(engine() >> 2)) }); }
    QVariant held() { return upTo(2) == 0 ? QVariant() : QVariant(amount()); }
    QVariantMap row(const QString& id)
    {
        QVariantMap row { { "accountId", id }, { "native", amount() }, { "collateral", held() }, { "stablecoin", held() } };
        if (upTo(3) > 0) row["canHold"] = upTo(1) == 1;
        if (upTo(30) == 0) row.remove(of<QString>({ "native", "collateral", "stablecoin", "accountId" }));
        return row;
    }
};

} // namespace

class PrivatePathSameTest : public QObject {
    Q_OBJECT

private slots:
    void bothPlannersGiveTheSame()
    {
        bool given = false;
        quint64 seed = qEnvironmentVariable("PRIVATE_PATH_SEED").toULongLong(&given);
        if (!given) seed = std::random_device {}();
        const int cases = qEnvironmentVariableIsSet("PRIVATE_PATH_CASES") ? qEnvironmentVariableIntValue("PRIVATE_PATH_CASES") : 10'000;
        qInfo() << "seed" << seed << "cases" << cases;
        Dice dice { std::mt19937_64(seed) };
        QMap<QString, int> errors;
        int planned = 0, longest = 0;
        QSet<QString> names;
        for (int number = 0; number < cases; ++number) {
            PrivatePath::Chain chain;
            moved::Chain same;
            chain.hasPosition = same.hasPosition = dice.upTo(2) > 0;
            chain.collateral = dice.amount(), chain.debt = dice.amount();
            const auto give = [&](const QString& id, bool hidden) {
                const QVariantMap row = dice.row(id);
                chain.funds[id] = row;
                same.funds[id.toStdString()] = converted(row);
                if (hidden) {
                    chain.savings << row;
                    same.savings.push_back(converted(row));
                }
            };
            for (const char* id : { "owner", "till" }) if (dice.upTo(9) > 0) give(id, false);
            for (const char* id : { "coins", "back", "change" }) if (dice.upTo(3) > 0) give(id, true);
            for (int more = dice.upTo(4); more > 0; --more) give(QStringLiteral("saved%1").arg(more), true);
            // Most cases have a price a network asks; some have none, or one nobody could pay.
            const int price = dice.upTo(9);
            QVariantMap request { { "operation", dice.of<QString>({ "open", "deposit", "withdraw", "mint", "repay", "close", "hide", "claim", "other" }) },
                { "ownerId", "owner" }, { "collateralAmount", dice.amount() }, { "stablecoinAmount", dice.amount() },
                { "feeEach", price == 0 ? dice.fee() : price < 5 ? QString::number(dice.upTo(30)) : QString::number(8'000'000 + dice.upTo(900'000)) },
                { "estimatedFee", dice.upTo(3) == 0 ? dice.fee() : QString::number(price < 5 ? dice.upTo(20) : 5'000'000 + dice.upTo(400'000)) } };
            if (dice.upTo(5) > 0) request["maximumBurn"] = dice.amount();
            if (dice.upTo(2) == 0) request["nativeAmount"] = dice.amount();
            if (dice.upTo(2) == 0) request["assets"] = dice.of<QStringList>({ { "native" }, { "collateral" }, { "stablecoin", "native" }, { "collateral", "stablecoin" }, {} });
            if (dice.upTo(3) == 0) request["looseCollateral"] = dice.upTo(1) == 1;
            if (dice.upTo(4) == 0) request["payer"] = dice.of<QString>({ "saved1", "saved2", "change", "nobody", "" });
            // Somebody types how much of the native token to move: the choice with the most ways out.
            if (dice.upTo(4) == 0) {
                request["operation"] = "hide";
                request["assets"] = QStringList { "native" };
                request["nativeAmount"] = dice.upTo(1) == 0 ? QString::number(dice.upTo(60)) : dice.amount();
                // Nearly all there is, with no private account that could pay.
                if (dice.upTo(2) == 0) {
                    request["nativeAmount"] = PrivatePath::difference(chain.funds["owner"].value("native").toString(), QString::number(dice.upTo(price < 5 ? 30 : 9'000'000)));
                    chain.savings.clear();
                    same.savings = Json::array();
                }
            }
            // Balances right at what the planner compares them with, one more or one less: the fee and
            // its tenth, and the three sums a new owner may get.
            if (const quint64 each = request["feeEach"].toString().toULongLong(); each > 0 && each < 10'000'000 && dice.upTo(2) == 0) {
                const quint64 likely = request["estimatedFee"].toString().toULongLong(), base = likely == 0 ? each : likely;
                const quint64 need = (base + base / 20) * quint64(dice.upTo(24)) / 2 + each;
                const quint64 near = dice.of<quint64>({ each, each + each / 10, need, need + each / 10 + each, need + each / 10 + each * 3 + each + each / 10 + each,
                                                        need + each / 10 + each * 9 + each + each / 10 + each, each * 2 });
                const QString exact = QString::number(near + quint64(dice.upTo(2)) - 1);
                const QString id = dice.upTo(2) == 0 ? "owner" : "saved1";
                if (id == "owner" && chain.funds.contains(id)) {
                    chain.funds[id]["native"] = exact;
                    same.funds["owner"]["native"] = exact.toStdString();
                } else if (id == "saved1") {
                    const QVariantMap row { { "accountId", "saved1" }, { "native", exact } };
                    chain.savings = { row };
                    same.savings = Json::array({ converted(row) });
                }
            }
            // A claim without a known fee and without private money: the old one reads past the end of
            // an empty list. The app never asks it that.
            if (request["operation"] == "claim" && PrivatePath::isZero(request["feeEach"].toString())) request["feeEach"] = "10";
            QVariantMap accounts { { "till", "till" }, { "coins", "coins" }, { "back", "back" }, { "change", "change" } };
            if (dice.upTo(20) == 0) accounts.remove(dice.of<QString>({ "till", "coins", "back", "change" }));
            if (dice.upTo(3) > 0) request["accounts"] = accounts;
            same.collateral = chain.collateral.toStdString(), same.debt = chain.debt.toStdString();

            const PrivatePath::Plan before = PrivatePath::plan(request, accounts, chain);
            const moved::Plan after = moved::plan(converted(request), converted(accounts), same);
            const Json old = written(before, [](const QString& text) { return text.toStdString(); }, [](const QVariantMap& map) { return converted(map); });
            const Json now = written(after, [](const std::string& text) { return text; }, [](const Json& map) { return map; });
            if (old != now)
                QFAIL(qPrintable(QStringLiteral("seed %1, case %2: %3\nbefore %4\nafter  %5").arg(seed).arg(number)
                    .arg(QString::fromStdString(converted(request).dump()), QString::fromStdString(old.dump()), QString::fromStdString(now.dump()))));
            if (strings(PrivatePath::accountsFor(request, chain)) != Json(moved::accountsFor(converted(request), same)))
                QFAIL(qPrintable(QStringLiteral("seed %1, case %2: the accounts to make differ").arg(seed).arg(number)));
            const QString a = dice.amount(), b = dice.amount();
            QCOMPARE(QString::fromStdString(moved::sum(a.toStdString(), b.toStdString())), PrivatePath::sum(a, b));
            QCOMPARE(QString::fromStdString(moved::difference(a.toStdString(), b.toStdString())), PrivatePath::difference(a, b));
            QCOMPARE(QString::fromStdString(moved::times(a.toStdString(), number % 7)), PrivatePath::times(a, number % 7));
            QCOMPARE(moved::isZero(a.toStdString()), PrivatePath::isZero(a));
            ++errors[before.error];
            planned += before.error.isEmpty() && !before.steps.isEmpty();
            longest = qMax(longest, int(before.steps.size()));
            for (const QString& name : before.names()) names << name;
        }
        qInfo() << errors << "plans with steps" << planned << "longest" << longest << "kinds of step" << names.size();
        // The cases must have reached every error and every kind of step, or they prove little.
        if (cases >= 10'000)
            for (const char* error : { "", "private_collateral_short", "private_stablecoin_short", "private_native_short", "owner_in_use", "not_worth_moving", "more_than_there_is", "a_fee_stays" })
                QVERIFY2(errors.value(error) > 20, error);
    }
};

QTEST_GUILESS_MAIN(PrivatePathSameTest)
#include "PrivatePathSameTest.moc"
