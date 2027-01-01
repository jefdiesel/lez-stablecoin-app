#include "PrivatePath.h"

#include <algorithm>
#include <utility>

namespace {

using Amount = unsigned __int128;
constexpr Amount LARGEST = ~Amount(0);
// Transactions a new owner is given fees for beyond those of the opening: closing takes up
// to nine. What isn't used comes back.
constexpr int SPARE = 9;

Amount amount(const QString& text)
{
    Amount value = 0;
    for (const QChar digit : text) {
        const int number = digit.unicode() - '0';
        if (number < 0 || number > 9 || value > (LARGEST - Amount(number)) / 10)
            return 0;
        value = value * 10 + Amount(number);
    }
    return value;
}

QString text(Amount value)
{
    QString digits;
    do {
        digits.prepend(QLatin1Char('0' + int(value % 10)));
        value /= 10;
    } while (value != 0);
    return digits;
}

QString text(const QVariantMap& map, const QString& key) { return map.value(key).toString(); }

const QString NATIVE = QStringLiteral("native");
const QString COLLATERAL = QStringLiteral("collateral");
const QString STABLECOIN = QStringLiteral("stablecoin");

// Works out one plan.
struct Planner {
    const QVariantMap& request;
    const QVariantMap& accounts;
    const PrivatePath::Chain& chain;
    QString owner;
    // The owner, unless the request names a private account.
    QString payer;
    Amount feeEach;
    PrivatePath::Plan plan;

    QVariantMap row(const QString& id) const { return chain.funds.value(id); }
    Amount held(const QString& id, const QString& asset) const { return amount(text(row(id), asset)); }
    bool canTake(const QString& id, const QString& asset) const { return !row(id).value(asset).isNull(); }
    QString account(const QString& which) const { return text(accounts, which); }

    void fail(const QString& error, Amount missing = 0)
    {
        if (!plan.error.isEmpty())
            return;
        plan.error = error;
        plan.shortBy = missing == 0 ? QString() : text(missing);
    }
    void add(const QString& name, const QString& method, QVariantMap args, bool proof)
    {
        args[QStringLiteral("ownerId")] = owner;
        args[QStringLiteral("signerId")] = owner;
        if (!args.contains(QStringLiteral("feePayerId")))
            args[QStringLiteral("feePayerId")] = payer;
        plan.steps << PrivatePath::Step { name, method, args, proof };
    }
    void holding(const QString& name, const QString& id, const QString& asset, bool proof)
    {
        if (!canTake(id, asset) && !plan.names().contains(name))
            add(name, QStringLiteral("prepareHolding"),
                { { QStringLiteral("asset"), asset }, { QStringLiteral("accountId"), id } }, proof);
    }
    void transfer(const QString& name, const QString& asset, const QString& from, const QString& to, Amount much,
                  const QVariantMap& more = {})
    {
        QVariantMap args { { QStringLiteral("asset"), asset }, { QStringLiteral("fromId"), from },
                           { QStringLiteral("toId"), to }, { QStringLiteral("amount"), text(much) } };
        args.insert(more);
        add(name, QStringLiteral("transferFunds"), args, true);
    }
    QList<QVariantMap> largestFirst(const QString& asset) const
    {
        QList<QVariantMap> found;
        for (const QVariantMap& saved : chain.savings)
            if (amount(text(saved, asset)) > 0)
                found << saved;
        std::stable_sort(found.begin(), found.end(), [&](const QVariantMap& a, const QVariantMap& b) {
            return amount(text(a, asset)) > amount(text(b, asset));
        });
        return found;
    }
    // Private savings to a public account of the position until it holds `wanted`.
    void gather(const QString& name, const QString& asset, const QString& to, Amount wanted, const QString& error)
    {
        Amount have = held(to, asset);
        for (const QVariantMap& saved : largestFirst(asset)) {
            if (have >= wanted)
                return;
            const Amount part = std::min(amount(text(saved, asset)), wanted - have);
            transfer(name, asset, text(saved, QStringLiteral("accountId")), to, part);
            have += part;
        }
        if (have < wanted)
            fail(error, wanted - have);
    }
    void position(const QString& name, const QString& method, QVariantMap args, bool proof = false)
    {
        add(name, method, args, proof);
    }
    void supply(Amount wanted)
    {
        if (!canTake(owner, COLLATERAL) && !row(owner).value(QStringLiteral("canHold"), true).toBool())
            fail(QStringLiteral("owner_in_use"));
        holding(QStringLiteral("keep"), owner, COLLATERAL, false);
        gather(QStringLiteral("supply"), COLLATERAL, owner, wanted, QStringLiteral("private_collateral_short"));
    }
    void mint(const QString& much)
    {
        const QString to = account(PrivatePath::COINS);
        holding(QStringLiteral("purse"), to, STABLECOIN, true);
        position(QStringLiteral("mint"), QStringLiteral("generateDebt"),
                 { { QStringLiteral("amount"), much }, { QStringLiteral("userStablecoinHoldingId"), to } }, true);
    }
    void repay(Amount much, const QString& method, const QVariantMap& more)
    {
        const QString till = account(PrivatePath::TILL);
        holding(PrivatePath::TILL, till, STABLECOIN, false);
        gather(QStringLiteral("settle"), STABLECOIN, till, much, QStringLiteral("private_stablecoin_short"));
        QVariantMap args { { QStringLiteral("userStablecoinHoldingId"), till } };
        args.insert(more);
        position(QStringLiteral("repay"), method, args);
    }
    void withdraw(const QString& much)
    {
        const QString to = account(PrivatePath::BACK);
        holding(PrivatePath::BACK, to, COLLATERAL, true);
        position(QStringLiteral("withdraw"), QStringLiteral("withdrawCollateral"),
                 { { QStringLiteral("amount"), much }, { QStringLiteral("userCollateralHoldingId"), to } }, true);
    }
    // What a private account must hold to pay for the last step: a little more than for the
    // others, since one account more takes part.
    Amount lastFee() const { return feeEach + feeEach / 10; }
    // What public accounts of the position still hold goes to private ones.
    void hideRest(bool repaying)
    {
        const QStringList only = request.value(QStringLiteral("assets")).toStringList();
        const auto asked = [&](const QString& asset) { return only.isEmpty() || only.contains(asset); };
        const QString back = account(PrivatePath::BACK), coins = account(PrivatePath::COINS);
        if (const Amount left = held(owner, COLLATERAL); left > 0 && asked(COLLATERAL) && request.value(QStringLiteral("looseCollateral"), true).toBool()) {
            holding(PrivatePath::BACK, back, COLLATERAL, true);
            transfer(QStringLiteral("unlock"), COLLATERAL, owner, back, left);
        }
        if (const Amount left = held(owner, STABLECOIN); left > 0 && asked(STABLECOIN)) {
            holding(QStringLiteral("purse"), coins, STABLECOIN, true);
            transfer(QStringLiteral("hidecoins"), STABLECOIN, owner, coins, left);
        }
        // A full repayment takes a little more than the debt, so that the fee can't outgrow it.
        const QString till = account(PrivatePath::TILL);
        if (const Amount left = held(till, STABLECOIN); (left > 0 || repaying) && asked(STABLECOIN)) {
            holding(QStringLiteral("purse"), coins, STABLECOIN, true);
            transfer(QStringLiteral("sweep"), STABLECOIN, till, coins, left);
        }
        const Amount spare = held(owner, NATIVE);
        if (spare == 0 || feeEach == 0 || !asked(NATIVE))
            return;
        const QString change = account(PrivatePath::CHANGE), wanted = text(request, QStringLiteral("nativeAmount"));
        const Amount likely = amount(text(request, QStringLiteral("estimatedFee")));
        // A private account pays for the last one, so the owner can send all it has. Its name
        // appears nowhere. Were the owner to pay, what the network sets aside beyond the fee
        // would be left there, and that is less than it costs to move.
        QString other;
        for (const QVariantMap& saved : largestFirst(NATIVE))
            if (const QString id = text(saved, QStringLiteral("accountId")); id != change && amount(text(saved, NATIVE)) >= lastFee()) {
                other = id;
                break;
            }
        // Somebody who names an amount gets that one moved, or hears why not.
        const bool named = !wanted.isEmpty(), alone = plan.steps.isEmpty() && only == QStringList { NATIVE };
        const Amount much = named ? amount(wanted) : spare;
        const bool pays = payer == owner && spare > feeEach * 2;
        if (named && (much == 0 || much > spare)) {
            if (alone)
                fail(much == 0 ? QStringLiteral("not_worth_moving") : QStringLiteral("more_than_there_is"));
        } else if (!other.isEmpty() && (named ? !pays || much > spare - feeEach : spare > (likely == 0 ? feeEach : likely))) {
            transfer(QStringLiteral("refund"), NATIVE, owner, change, much, { { QStringLiteral("feePayerId"), other } });
        // Otherwise what stays pays for sending the rest.
        } else if (pays && (!named || much <= spare - feeEach)) {
            transfer(QStringLiteral("refund"), NATIVE, owner, change, named ? much : spare - feeEach);
        } else if (alone) {
            if (pays)
                fail(QStringLiteral("a_fee_stays"), spare - feeEach);
            else
                fail(QStringLiteral("not_worth_moving"));
        }
    }
    // What a step is likely to take, in halves of a plain proven transfer. Measured on a local
    // chain; see DECISIONS.md.
    static Amount halvesOf(const PrivatePath::Step& step)
    {
        return !step.proof ? 1 : step.name == QStringLiteral("mint") || step.name == QStringLiteral("withdraw") ? 3 : 2;
    }
    // What the person is told about the money before it moves.
    void count()
    {
        const Amount likely = amount(text(request, QStringLiteral("estimatedFee")));
        const Amount each = likely == 0 ? feeEach : likely;
        Amount fees = 0, leaves = 0, comes = 0, goes = 0;
        for (const PrivatePath::Step& step : std::as_const(plan.steps)) {
            const Amount fee = each * halvesOf(step) / 2;
            fees += fee;
            (text(step.request, QStringLiteral("feePayerId")) == owner ? goes : leaves) += fee;
            if (step.name == QStringLiteral("fund"))
                comes += amount(text(step.request, QStringLiteral("amount")));
        }
        plan.fees = text(fees);
        plan.leaves = text(leaves + comes);
        const QString operation = text(request, QStringLiteral("operation"));
        const Amount has = held(owner, NATIVE) + comes;
        if (operation != QStringLiteral("close") && operation != QStringLiteral("hide"))
            plan.stays = text(has > goes ? has - goes : 0);
    }
    void fund()
    {
        // What they are likely to take, and what the network sets aside beyond that for the last one.
        Amount halves = 0;
        for (const PrivatePath::Step& step : std::as_const(plan.steps))
            halves += text(step.request, QStringLiteral("feePayerId")) != payer ? 0 : halvesOf(step);
        // Private accounts pay for all of them, each checked when its step was made.
        if (halves == 0)
            return;
        const Amount likely = amount(text(request, QStringLiteral("estimatedFee")));
        const Amount each = likely == 0 ? feeEach : likely;
        // Steps that name more accounts take up to 2.5 % more than the transfer measured. Without
        // room for that, an action begun with just enough stopped after its first payments.
        const Amount need = (each + each / 20) * halves / 2 + feeEach;
        Amount have = held(payer, NATIVE);
        if (payer != owner)
            for (const QVariantMap& saved : chain.savings)
                if (text(saved, QStringLiteral("accountId")) == payer)
                    have = amount(text(saved, NATIVE));
        if (plan.steps.isEmpty() || have >= need || !plan.error.isEmpty())
            return;
        if (payer != owner) {
            fail(QStringLiteral("private_native_short"), need - have);
            return;
        }
        // More than the next look asks for: by then the account pays itself, for which the network
        // sets aside a little more than for a private one, and the price may have risen.
        const Amount enough = need + feeEach / 10;
        const Amount best = enough + feeEach * Amount(SPARE);
        const QList<QVariantMap> savings = largestFirst(NATIVE);
        const Amount saved = savings.isEmpty() ? 0 : amount(text(savings.first(), NATIVE));
        // The payer needs its own fee on top, and keeps another for the last step if it can. The
        // amount is public, so it is one of three and never the payer's balance less something.
        const Amount most = saved > feeEach ? saved - feeEach : 0;
        // After a closing there is no later. It gets what it needs, and what isn't used comes back.
        const bool ends = text(request, QStringLiteral("operation")) == QStringLiteral("close");
        const Amount much = !ends && best + lastFee() <= most ? best
            : enough + feeEach * 3 - have + lastFee() <= most ? enough + feeEach * 3 - have : enough - have;
        if (much > most) {
            fail(QStringLiteral("private_native_short"), much - most);
            return;
        }
        const QList<PrivatePath::Step> rest = std::exchange(plan.steps, {});
        const QString source = text(savings.first(), QStringLiteral("accountId"));
        transfer(QStringLiteral("fund"), NATIVE, source, payer, much,
                 { { QStringLiteral("feePayerId"), source } });
        plan.steps << rest;
        // What is left of it in the end. The account held too little to plan that before.
        if (ends && !plan.names().contains(QStringLiteral("refund")))
            transfer(QStringLiteral("refund"), NATIVE, owner, account(PrivatePath::CHANGE), feeEach);
    }

    // Its fee is a fraction of what is set aside for one proof, so that is always enough.
    void claim()
    {
        const QList<QVariantMap> savings = largestFirst(NATIVE);
        const Amount saved = savings.isEmpty() ? 0 : amount(text(savings.first(), NATIVE));
        const Amount need = feeEach * 2;
        if (saved < need) {
            fail(QStringLiteral("private_native_short"), need - saved);
            return;
        }
        const QString source = text(savings.first(), QStringLiteral("accountId"));
        transfer(QStringLiteral("fund"), NATIVE, source, owner, feeEach, { { QStringLiteral("feePayerId"), source } });
    }
    // The quarter that a click allows, and a tenth for steps that take more than the transfer
    // measured.
    void limit()
    {
        for (PrivatePath::Step& step : plan.steps)
            step.most = text(feeEach * halvesOf(step) / 2 * 11 / 10 * 5 / 4);
    }

    void run()
    {
        const QString operation = text(request, QStringLiteral("operation"));
        const QString collateral = text(request, QStringLiteral("collateralAmount"));
        const QString stablecoins = text(request, QStringLiteral("stablecoinAmount"));
        const bool owes = chain.hasPosition && amount(chain.debt) > 0;
        const bool locked = chain.hasPosition && amount(chain.collateral) > 0;
        const auto withOwner = [&](const char* key) {
            return QVariantMap { { QLatin1String(key), collateral }, { QStringLiteral("userCollateralHoldingId"), owner } };
        };
        if (operation == QStringLiteral("open")) {
            if (!chain.hasPosition) {
                supply(amount(collateral));
                position(operation, QStringLiteral("openPosition"), withOwner("initialCollateralAmount"));
            }
            if (amount(stablecoins) > 0 && !owes)
                mint(stablecoins);
        } else if (operation == QStringLiteral("deposit")) {
            supply(amount(collateral));
            position(operation, QStringLiteral("depositCollateral"), withOwner("amount"));
        } else if (operation == QStringLiteral("withdraw")) {
            withdraw(collateral);
        } else if (operation == QStringLiteral("mint")) {
            mint(stablecoins);
        } else if (operation == QStringLiteral("repay")) {
            repay(amount(stablecoins), QStringLiteral("repayDebt"), { { QStringLiteral("amount"), stablecoins } });
        } else if (operation == QStringLiteral("close")) {
            const auto next = [&](const char* step) {
                return QVariantMap { { QStringLiteral("expectedStep"), QLatin1String(step) },
                                     { QStringLiteral("maximumBurn"), request.value(QStringLiteral("maximumBurn")) } };
            };
            if (owes)
                repay(amount(text(request, QStringLiteral("maximumBurn"))), QStringLiteral("repayAndCloseStep"), next("repay"));
            if (locked)
                withdraw(chain.collateral);
            if (chain.hasPosition)
                position(operation, QStringLiteral("repayAndCloseStep"), next("close"));
            hideRest(owes);
        } else if (operation == QStringLiteral("hide")) {
            hideRest(false);
        } else if (operation == QStringLiteral("claim")) {
            claim();
            return;
        }
        fund();
    }
};

} // namespace

namespace PrivatePath {

QString sum(const QString& a, const QString& b) { return text(amount(a) + amount(b)); }
QString difference(const QString& a, const QString& b)
{
    return amount(a) > amount(b) ? text(amount(a) - amount(b)) : QStringLiteral("0");
}
QString times(const QString& a, int factor) { return text(amount(a) * Amount(factor)); }
bool isZero(const QString& value) { return amount(value) == 0; }

QStringList Plan::names() const
{
    QStringList found;
    for (const Step& step : steps)
        found << step.name;
    return found;
}

int Plan::proofs() const
{
    return int(std::count_if(steps.begin(), steps.end(), [](const Step& step) { return step.proof; }));
}

QStringList accountsFor(const QVariantMap& request, const Chain& chain)
{
    const QString operation = text(request, QStringLiteral("operation"));
    const QVariantMap owner = chain.funds.value(text(request, QStringLiteral("ownerId")));
    const QVariantMap till = chain.funds.value(text(request.value(QStringLiteral("accounts")).toMap(), TILL));
    const bool owes = chain.hasPosition && amount(chain.debt) > 0;
    const bool locked = chain.hasPosition && amount(chain.collateral) > 0;
    if (operation == QStringLiteral("open"))
        return amount(text(request, QStringLiteral("stablecoinAmount"))) > 0 ? QStringList { COINS } : QStringList();
    if (operation == QStringLiteral("mint"))
        return { COINS };
    if (operation == QStringLiteral("withdraw"))
        return { BACK };
    if (operation == QStringLiteral("repay"))
        return { TILL };
    const bool closes = operation == QStringLiteral("close");
    if (!closes && operation != QStringLiteral("hide"))
        return {};
    // Only what will be used: an account that never is makes a gap for a restore.
    QStringList found { CHANGE };
    if (closes && owes)
        found << TILL;
    if ((closes && locked) || amount(text(owner, COLLATERAL)) > 0)
        found << BACK;
    if ((closes && owes) || amount(text(owner, STABLECOIN)) > 0 || amount(text(till, STABLECOIN)) > 0)
        found << COINS;
    return found;
}

Plan plan(const QVariantMap& request, const QVariantMap& accounts, const Chain& chain)
{
    const QString owner = text(request, QStringLiteral("ownerId"));
    const QString payer = text(request, QStringLiteral("payer"));
    Planner planner { request, accounts, chain, owner, payer.isEmpty() ? owner : payer,
                      amount(text(request, QStringLiteral("feeEach"))), {} };
    planner.run();
    if (planner.plan.error.isEmpty())
        planner.count();
    planner.limit();
    return planner.plan;
}

} // namespace PrivatePath
