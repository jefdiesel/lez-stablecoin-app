#include "private_path.h"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace stablecoin_module::private_path {
namespace {

using Names = std::vector<std::string>;

using Amount = unsigned __int128;
constexpr Amount LARGEST = ~Amount(0);
// Transactions a new owner is given fees for beyond those of the opening: closing takes up
// to nine. What isn't used comes back.
constexpr int SPARE = 9;

Amount amount(const std::string& text)
{
    Amount value = 0;
    for (const char digit : text) {
        const int number = digit - '0';
        if (number < 0 || number > 9 || value > (LARGEST - Amount(number)) / 10)
            return 0;
        value = value * 10 + Amount(number);
    }
    return value;
}

std::string text(Amount value)
{
    std::string digits;
    do {
        digits.push_back(char('0' + int(value % 10)));
        value /= 10;
    } while (value != 0);
    std::reverse(digits.begin(), digits.end());
    return digits;
}

const Json& at(const Json& map, const std::string& key)
{
    static const Json NOTHING;
    const auto found = map.find(key);
    return found == map.end() ? NOTHING : *found;
}

// A whole number may come without quotes. Anything else that isn't text counts as none.
std::string text(const Json& map, const std::string& key)
{
    const Json& value = at(map, key);
    return value.is_string() ? value.get<std::string>() : value.is_number_integer() ? value.dump() : std::string();
}

bool flag(const Json& map, const std::string& key, bool otherwise)
{
    const Json& value = at(map, key);
    return value.is_boolean() ? value.get<bool>() : map.contains(key) ? false : otherwise;
}

bool contains(const Names& names, const std::string& name)
{
    return std::find(names.begin(), names.end(), name) != names.end();
}

const std::string NATIVE = "native";
const std::string COLLATERAL = "collateral";
const std::string STABLECOIN = "stablecoin";

// Works out one plan.
struct Planner {
    const Json& request;
    const Json& accounts;
    const Chain& chain;
    std::string owner;
    // The owner, unless the request names a private account.
    std::string payer;
    Amount feeEach;
    Plan plan;

    const Json& row(const std::string& id) const { return at(chain.funds, id); }
    Amount held(const std::string& id, const std::string& asset) const { return amount(text(row(id), asset)); }
    bool canTake(const std::string& id, const std::string& asset) const { return !at(row(id), asset).is_null(); }
    std::string account(const std::string& which) const { return text(accounts, which); }

    void fail(const std::string& error, Amount missing = 0)
    {
        if (!plan.error.empty())
            return;
        plan.error = error;
        plan.shortBy = missing == 0 ? std::string() : text(missing);
    }
    void add(const std::string& name, const std::string& method, Json args, bool proof)
    {
        args["ownerId"] = owner;
        args["signerId"] = owner;
        if (!args.contains("feePayerId"))
            args["feePayerId"] = payer;
        plan.steps.push_back(Step { name, method, std::move(args), proof, {} });
    }
    void holding(const std::string& name, const std::string& id, const std::string& asset, bool proof)
    {
        if (!canTake(id, asset) && !contains(plan.names(), name))
            add(name, "prepareHolding", { { "asset", asset }, { "accountId", id } }, proof);
    }
    void transfer(const std::string& name, const std::string& asset, const std::string& from, const std::string& to, Amount much,
                  const Json& more = Json::object())
    {
        Json args = { { "asset", asset }, { "fromId", from },
                           { "toId", to }, { "amount", text(much) } };
        args.update(more);
        add(name, "transferFunds", args, true);
    }
    std::vector<Json> largestFirst(const std::string& asset) const
    {
        std::vector<Json> found;
        for (const Json& saved : chain.savings)
            if (amount(text(saved, asset)) > 0)
                found.push_back(saved);
        std::stable_sort(found.begin(), found.end(), [&](const Json& a, const Json& b) {
            return amount(text(a, asset)) > amount(text(b, asset));
        });
        return found;
    }
    // Private savings to a public account of the position until it holds `wanted`.
    void gather(const std::string& name, const std::string& asset, const std::string& to, Amount wanted, const std::string& error)
    {
        Amount have = held(to, asset);
        for (const Json& saved : largestFirst(asset)) {
            if (have >= wanted)
                return;
            const Amount part = std::min(amount(text(saved, asset)), wanted - have);
            transfer(name, asset, text(saved, "accountId"), to, part);
            have += part;
        }
        if (have < wanted)
            fail(error, wanted - have);
    }
    void position(const std::string& name, const std::string& method, Json args, bool proof = false)
    {
        add(name, method, args, proof);
    }
    void supply(Amount wanted)
    {
        if (!canTake(owner, COLLATERAL) && !flag(row(owner), "canHold", true))
            fail("owner_in_use");
        holding("keep", owner, COLLATERAL, false);
        gather("supply", COLLATERAL, owner, wanted, "private_collateral_short");
    }
    void mint(const std::string& much)
    {
        const std::string to = account(COINS);
        holding("purse", to, STABLECOIN, true);
        position("mint", "generateDebt",
                 { { "amount", much }, { "userStablecoinHoldingId", to } }, true);
    }
    void repay(Amount much, const std::string& method, const Json& more)
    {
        const std::string till = account(TILL);
        holding(TILL, till, STABLECOIN, false);
        gather("settle", STABLECOIN, till, much, "private_stablecoin_short");
        Json args = { { "userStablecoinHoldingId", till } };
        args.update(more);
        position("repay", method, args);
    }
    void withdraw(const std::string& much)
    {
        const std::string to = account(BACK);
        holding(BACK, to, COLLATERAL, true);
        position("withdraw", "withdrawCollateral",
                 { { "amount", much }, { "userCollateralHoldingId", to } }, true);
    }
    // What a private account must hold to pay for the last step: a little more than for the
    // others, since one account more takes part.
    Amount lastFee() const { return feeEach + feeEach / 10; }
    // What public accounts of the position still hold goes to private ones.
    void hideRest(bool repaying)
    {
        Names only;
        for (const Json& asset : at(request, "assets"))
            only.push_back(asset.is_string() ? asset.get<std::string>() : std::string());
        const auto asked = [&](const std::string& asset) { return only.empty() || contains(only, asset); };
        const std::string back = account(BACK), coins = account(COINS);
        if (const Amount left = held(owner, COLLATERAL); left > 0 && asked(COLLATERAL) && flag(request, "looseCollateral", true)) {
            holding(BACK, back, COLLATERAL, true);
            transfer("unlock", COLLATERAL, owner, back, left);
        }
        if (const Amount left = held(owner, STABLECOIN); left > 0 && asked(STABLECOIN)) {
            holding("purse", coins, STABLECOIN, true);
            transfer("hidecoins", STABLECOIN, owner, coins, left);
        }
        // A full repayment takes a little more than the debt, so that the fee can't outgrow it.
        const std::string till = account(TILL);
        if (const Amount left = held(till, STABLECOIN); (left > 0 || repaying) && asked(STABLECOIN)) {
            holding("purse", coins, STABLECOIN, true);
            transfer("sweep", STABLECOIN, till, coins, left);
        }
        const Amount spare = held(owner, NATIVE);
        if (spare == 0 || feeEach == 0 || !asked(NATIVE))
            return;
        const std::string change = account(CHANGE), wanted = text(request, "nativeAmount");
        const Amount likely = amount(text(request, "estimatedFee"));
        // A private account pays for the last one, so the owner can send all it has. Its name
        // appears nowhere. Were the owner to pay, what the network sets aside beyond the fee
        // would be left there, and that is less than it costs to move.
        std::string other;
        for (const Json& saved : largestFirst(NATIVE))
            if (const std::string id = text(saved, "accountId"); id != change && amount(text(saved, NATIVE)) >= lastFee()) {
                other = id;
                break;
            }
        // Somebody who names an amount gets that one moved, or hears why not.
        const bool named = !wanted.empty(), alone = plan.steps.empty() && only == Names { NATIVE };
        const Amount much = named ? amount(wanted) : spare;
        const bool pays = payer == owner && spare > feeEach * 2;
        if (named && (much == 0 || much > spare)) {
            if (alone)
                fail(much == 0 ? "not_worth_moving" : "more_than_there_is");
        } else if (!other.empty() && (named ? !pays || much > spare - feeEach : spare > (likely == 0 ? feeEach : likely))) {
            transfer("refund", NATIVE, owner, change, much, { { "feePayerId", other } });
        // Otherwise what stays pays for sending the rest.
        } else if (pays && (!named || much <= spare - feeEach)) {
            transfer("refund", NATIVE, owner, change, named ? much : spare - feeEach);
        } else if (alone) {
            if (pays)
                fail("a_fee_stays", spare - feeEach);
            else
                fail("not_worth_moving");
        }
    }
    // What a step is likely to take. A proven one is measured against a plain proven transfer. The
    // others take gas that hardly changes, at today's price: the most each took on the public
    // testnet, see TESTNET.md and DECISIONS.md. Without a price they count as half a transfer.
    static Amount costOf(const Step& step, Amount transfer, Amount gasPrice)
    {
        if (step.proof)
            return step.name == "mint" || step.name == "withdraw" ? transfer * 3 / 2 : transfer;
        const Amount gas = step.method == "prepareHolding" ? 42'500 : step.name == "open" ? 164'800
            : step.name == "deposit" ? 73'700 : step.name == "repay" ? 290'000 : step.name == "close" ? 18'700 : 0;
        return gas == 0 || gasPrice == 0 || gasPrice > LARGEST / 1'000'000 ? transfer / 2 : gas * gasPrice;
    }
    Amount likelyOf(const Step& step) const
    {
        const Amount likely = amount(text(request, "estimatedFee"));
        return costOf(step, likely == 0 ? feeEach : likely, amount(text(request, "gasPrice")));
    }
    // What the person is told about the money before it moves.
    void count()
    {
        Amount fees = 0, leaves = 0, comes = 0, goes = 0;
        for (const Step& step : plan.steps) {
            const Amount fee = likelyOf(step);
            fees += fee;
            (text(step.request, "feePayerId") == owner ? goes : leaves) += fee;
            if (step.name == "fund")
                comes += amount(text(step.request, "amount"));
        }
        plan.fees = text(fees);
        plan.leaves = text(leaves + comes);
        const std::string operation = text(request, "operation");
        const Amount has = held(owner, NATIVE) + comes;
        // A closing empties the account in the end, unless nobody can pay for that.
        if ((operation != "close" && operation != "hide")
            || (operation == "close" && !plan.steps.empty() && !contains(plan.names(), "refund")))
            plan.stays = text(has > goes ? has - goes : 0);
    }
    // A closing names the way back of unused fees only if it can be paid in the end: by a private
    // account from what is `left` on it, or by the owner from what it then still `has`.
    void keepRefund(const std::vector<Amount>& left, Amount has, Amount takes)
    {
        const auto last = std::find_if(plan.steps.begin(), plan.steps.end(), [](const Step& step) { return step.name == "refund"; });
        if (last == plan.steps.end() || text(request, "operation") != "close")
            return;
        const bool other = std::any_of(left.begin(), left.end(), [&](Amount one) { return one >= lastFee(); });
        if (!other && has <= takes + feeEach * 2)
            plan.steps.erase(last);
    }
    void fund()
    {
        // What they are likely to take, and what the network sets aside beyond that for the last one.
        // Bringing the rest back is left out: it is only done with what there is. Else an action that
        // took most of the money from a private account would ask for more as soon as that one can't
        // pay for the last step any more.
        Amount likely = 0;
        for (const Step& step : plan.steps)
            likely += text(step.request, "feePayerId") != payer || (payer == owner && step.name == "refund") ? 0 : likelyOf(step);
        // Private accounts pay for all of them, each checked when its step was made.
        if (likely == 0)
            return;
        // Steps that name more accounts take up to 2.5 % more than the transfer measured. Without
        // room for that, an action begun with just enough stopped after its first payments.
        const Amount need = likely + likely / 20 + feeEach;
        Amount have = held(payer, NATIVE);
        if (payer != owner)
            for (const Json& saved : chain.savings)
                if (text(saved, "accountId") == payer)
                    have = amount(text(saved, NATIVE));
        if (plan.steps.empty() || !plan.error.empty())
            return;
        const auto savings = largestFirst(NATIVE);
        std::vector<Amount> left;
        for (const Json& saved : savings)
            left.push_back(amount(text(saved, NATIVE)));
        if (have >= need) {
            keepRefund(left, have, likely);
            return;
        }
        // What is moved for this arrives on an account of its own, which keeps the fee of sending it
        // on. Moving it can take one more from the private accounts.
        const Amount moving = feeEach * 2;
        if (payer != owner) {
            fail("private_native_short", need + moving);
            return;
        }
        // More than the next look asks for: by then the account pays itself, for which the network
        // sets aside a little more than for a private one, and the price may have risen.
        const Amount enough = need + feeEach / 10;
        const Amount best = enough + feeEach * Amount(SPARE);
        // After a closing there is no later. It gets what it needs, and what isn't used comes back.
        const bool ends = text(request, "operation") == "close";
        // From the largest one, and from the next ones too if that isn't enough. The plan is made
        // again after each, and then has to come to the same.
        std::vector<Step> first;
        for (std::size_t at = 0; at < savings.size(); ++at) {
            // The payer needs its own fee on top, and keeps another for the last step if it can. The
            // amount is public, so it is one of three and never the payer's balance less something,
            // unless one account isn't enough.
            const Amount most = left[at] > feeEach ? left[at] - feeEach : 0;
            if (most == 0)
                break;
            const Amount much = !ends && best + lastFee() <= most ? best
                : enough + feeEach * 3 - have + lastFee() <= most ? enough + feeEach * 3 - have
                : std::min(enough - have, most);
            const std::string source = text(savings[at], "accountId");
            // No more than this is taken for its fee.
            left[at] -= much + feeEach;
            transfer("fund", NATIVE, source, payer, much, { { "feePayerId", source } });
            first.push_back(std::move(plan.steps.back()));
            plan.steps.pop_back();
            have += much;
            if (have >= enough)
                break;
        }
        if (have < enough) {
            fail("private_native_short", enough - have + moving);
            return;
        }
        plan.steps.insert(plan.steps.begin(), first.begin(), first.end());
        // What is left of it in the end. The account held too little to plan that before.
        if (ends && !contains(plan.names(), "refund"))
            transfer("refund", NATIVE, owner, account(CHANGE), feeEach);
        keepRefund(left, have, likely);
    }

    // Its fee is a fraction of what is set aside for one proof, so that is always enough.
    void claim()
    {
        const std::vector<Json> savings = largestFirst(NATIVE);
        const Amount saved = savings.empty() ? 0 : amount(text(savings.front(), NATIVE));
        const Amount need = feeEach * 2;
        if (saved < need) {
            fail("private_native_short", need + feeEach);
            return;
        }
        const std::string source = text(savings.front(), "accountId");
        transfer("fund", NATIVE, source, owner, feeEach, { { "feePayerId", source } });
    }
    // The quarter that a click allows, and a tenth for steps that take more than the transfer
    // measured.
    void limit()
    {
        // At the price that was agreed to, when the action already runs. What is set aside for a
        // public step is a quarter more than it takes.
        const Amount agreed = amount(text(request, "limitEach")), price = amount(text(request, "limitPrice"));
        for (Step& step : plan.steps) {
            const Amount aside = costOf(step, agreed == 0 ? feeEach : agreed,
                                        (agreed == 0 ? amount(text(request, "gasPrice")) : price) * 5 / 4);
            step.most = text(aside * 11 / 10 * 5 / 4);
        }
    }

    void run()
    {
        const std::string operation = text(request, "operation");
        const std::string collateral = text(request, "collateralAmount");
        const std::string stablecoins = text(request, "stablecoinAmount");
        const bool owes = chain.hasPosition && amount(chain.debt) > 0;
        const bool locked = chain.hasPosition && amount(chain.collateral) > 0;
        const auto withOwner = [&](const char* key) {
            return Json { { key, collateral }, { "userCollateralHoldingId", owner } };
        };
        if (operation == "open") {
            if (!chain.hasPosition) {
                supply(amount(collateral));
                position(operation, "openPosition", withOwner("initialCollateralAmount"));
            }
            if (amount(stablecoins) > 0 && !owes)
                mint(stablecoins);
        } else if (operation == "deposit") {
            supply(amount(collateral));
            position(operation, "depositCollateral", withOwner("amount"));
        } else if (operation == "withdraw") {
            withdraw(collateral);
        } else if (operation == "mint") {
            mint(stablecoins);
        } else if (operation == "repay") {
            repay(amount(stablecoins), "repayDebt", { { "amount", stablecoins } });
        } else if (operation == "close") {
            const auto next = [&](const char* step) {
                return Json { { "expectedStep", step },
                                     { "maximumBurn", at(request, "maximumBurn") } };
            };
            if (owes)
                repay(amount(text(request, "maximumBurn")), "repayAndCloseStep", next("repay"));
            if (locked)
                withdraw(chain.collateral);
            if (chain.hasPosition)
                position(operation, "repayAndCloseStep", next("close"));
            hideRest(owes);
        } else if (operation == "hide") {
            hideRest(false);
        } else if (operation == "claim") {
            claim();
            return;
        }
        fund();
    }
};

}  // namespace

std::string sum(const std::string& a, const std::string& b) { return text(amount(a) + amount(b)); }
std::string difference(const std::string& a, const std::string& b)
{
    return amount(a) > amount(b) ? text(amount(a) - amount(b)) : "0";
}
std::string times(const std::string& a, int factor) { return text(amount(a) * Amount(factor)); }
bool isZero(const std::string& value) { return amount(value) == 0; }
bool isAmount(const std::string& value)
{
    // Anything that isn't one reads as 0.
    return !value.empty() && (amount(value) != 0 || value.find_first_not_of('0') == std::string::npos);
}

std::vector<std::string> Plan::names() const
{
    Names found;
    for (const Step& step : steps)
        found.push_back(step.name);
    return found;
}

int Plan::proofs() const
{
    return int(std::count_if(steps.begin(), steps.end(), [](const Step& step) { return step.proof; }));
}

std::vector<std::string> accountsFor(const Json& request, const Chain& chain)
{
    const std::string operation = text(request, "operation");
    const Json& owner = at(chain.funds, text(request, "ownerId"));
    const Json& till = at(chain.funds, text(at(request, "accounts"), TILL));
    const bool owes = chain.hasPosition && amount(chain.debt) > 0;
    const bool locked = chain.hasPosition && amount(chain.collateral) > 0;
    if (operation == "open")
        return amount(text(request, "stablecoinAmount")) > 0 ? Names { COINS } : Names();
    if (operation == "mint")
        return { COINS };
    if (operation == "withdraw")
        return { BACK };
    if (operation == "repay")
        return { TILL };
    const bool closes = operation == "close";
    if (!closes && operation != "hide")
        return {};
    // Only what will be used: an account that never is makes a gap for a restore.
    Names found { CHANGE };
    if (closes && owes)
        found.push_back(TILL);
    if ((closes && locked) || amount(text(owner, COLLATERAL)) > 0)
        found.push_back(BACK);
    if ((closes && owes) || amount(text(owner, STABLECOIN)) > 0 || amount(text(till, STABLECOIN)) > 0)
        found.push_back(COINS);
    return found;
}

Plan plan(const Json& request, const Json& accounts, const Chain& chain)
{
    const std::string owner = text(request, "ownerId");
    const std::string payer = text(request, "payer");
    Planner planner { request, accounts, chain, owner, payer.empty() ? owner : payer,
                      amount(text(request, "feeEach")), {} };
    planner.run();
    if (planner.plan.error.empty())
        planner.count();
    planner.limit();
    return planner.plan;
}

}  // namespace stablecoin_module::private_path
