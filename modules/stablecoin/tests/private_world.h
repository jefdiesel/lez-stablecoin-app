#pragma once

#include <logos_test.h>

#include <algorithm>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "private_path.h"

// A chain small enough to read, for the plan and for what carries it out. Every step is applied as
// the program would, and after each one the plan is made again from the chain alone.
namespace {

namespace PrivatePath = stablecoin_module::private_path;
using Json = nlohmann::json;
using Names = std::vector<std::string>;
using PrivatePath::Chain;
using PrivatePath::Plan;
using PrivatePath::Step;

const std::string OWNER = "owner";
const std::string FEE = "10";

std::string word(const Json& map, const char* key)
{
    const auto found = map.find(key);
    return found == map.end() || found->is_null() ? std::string() : found->get<std::string>();
}
[[maybe_unused]] long long number(const Json& map, const char* key) { const std::string much = word(map, key); return much.empty() ? 0 : std::stoll(much); }
// What the row says of an asset. Empty: it can't hold it, which is not the same as none.
const Json NONE;
bool in(const Names& names, const std::string& name) { return std::find(names.begin(), names.end(), name) != names.end(); }
std::string joined(const Names& names)
{
    std::string all;
    for (const std::string& name : names) all += (all.empty() ? "" : " ") + name;
    return all;
}

struct World {
    Chain chain;
    std::map<std::string, Json> all;
    Names privates;
    // What a step takes, by its name; 3 when it isn't here.
    std::map<std::string, std::string> costs;
    Json accounts = { { PrivatePath::TILL, "till" }, { PrivatePath::COINS, "coins" },
                           { PrivatePath::BACK, "back" }, { PrivatePath::CHANGE, "change" } };

    World()
    {
        for (const char* id : { "owner", "till" }) add(id, false);
        for (const char* id : { "coins", "back", "change" }) add(id, true);
    }
    void add(const std::string& id, bool hidden, const std::string& native = "0", const Json& collateral = NONE, const Json& stable = NONE)
    {
        all[id] = { { "accountId", id }, { "native", native }, { "collateral", collateral }, { "stablecoin", stable },
                    { "canHold", collateral.is_null() && stable.is_null() } };
        if (hidden && std::find(privates.begin(), privates.end(), id) == privates.end()) privates.push_back(id);
        refresh();
    }
    void refresh()
    {
        chain.funds = Json::object();
        chain.savings = Json::array();
        for (const auto& [id, row] : all) {
            chain.funds[id] = row;
            if (std::find(privates.begin(), privates.end(), id) != privates.end()) chain.savings.push_back(row);
        }
    }
    void move(const std::string& id, const std::string& asset, const std::string& much, bool in)
    {
        Json& row = all[id];
        LOGOS_ASSERT(!row[asset].is_null());
        const std::string have = word(row, asset.c_str());
        LOGOS_ASSERT(in || PrivatePath::isZero(PrivatePath::difference(much, have)));
        row[asset] = in ? PrivatePath::sum(have, much) : PrivatePath::difference(have, much);
    }
    void apply(const Step& step)
    {
        const Json& r = step.request;
        move(word(r, "feePayerId"), "native", costs.count(step.name) ? costs[step.name] : "3", false);
        // Its nonce tells whether the step went through: it signs all of them.
        LOGOS_ASSERT(word(r, "feePayerId") == OWNER || word(r, "signerId") == OWNER);
        if (step.method == "prepareHolding") {
            all[word(r, "accountId")][word(r, "asset")] = "0";
            all[word(r, "accountId")]["canHold"] = false;
        } else if (step.method == "transferFunds") {
            move(word(r, "fromId"), word(r, "asset"), word(r, "amount"), false);
            move(word(r, "toId"), word(r, "asset"), word(r, "amount"), true);
        } else if (step.method == "openPosition") {
            const std::string much = word(r, "initialCollateralAmount");
            move(OWNER, "collateral", much, false);
            chain.hasPosition = true;
            chain.collateral = much;
            chain.debt = "0";
        } else if (step.method == "depositCollateral") {
            move(OWNER, "collateral", word(r, "amount"), false);
            chain.collateral = PrivatePath::sum(chain.collateral, word(r, "amount"));
        } else if (step.method == "generateDebt") {
            move(word(r, "userStablecoinHoldingId"), "stablecoin", word(r, "amount"), true);
            chain.debt = PrivatePath::sum(chain.debt, word(r, "amount"));
        } else if (step.method == "withdrawCollateral") {
            move(word(r, "userCollateralHoldingId"), "collateral", word(r, "amount"), true);
            chain.collateral = PrivatePath::difference(chain.collateral, word(r, "amount"));
        } else if (step.method == "repayDebt") {
            move(word(r, "userStablecoinHoldingId"), "stablecoin", word(r, "amount"), false);
            chain.debt = PrivatePath::difference(chain.debt, word(r, "amount"));
        } else if (word(r, "expectedStep") == "repay") {
            move(word(r, "userStablecoinHoldingId"), "stablecoin", chain.debt, false);
            chain.debt = "0";
        } else if (word(r, "expectedStep") == "close") {
            LOGOS_ASSERT(chain.debt == "0" && chain.collateral == "0");
            chain.hasPosition = false;
        } else {
            LOGOS_ASSERT(!"a step the program doesn't have");
        }
        refresh();
    }
    // Runs it to the end; after each step what is left must be what was planned at the start.
    // `later` is what the network sets aside from the second step on, when it isn't the same.
    Names run(Json request, const std::string& later = {})
    {
        const Names planned = PrivatePath::plan(request, accounts, chain).names();
        Names left = planned;
        while (!left.empty()) {
            const Plan now = PrivatePath::plan(request, accounts, chain);
            if (now.names() != left || !now.error.empty()) {
                std::cout << "planned " << joined(left) << " now " << joined(now.names()) << " " << now.error << "\n";
                return { "DIFFERENT" };
            }
            apply(now.steps.front());
            left.erase(left.begin());
            if (!later.empty())
                request["feeEach"] = later;
        }
        return planned;
    }
};

Json ask(const char* operation, const char* collateral = "0", const char* stablecoins = "0")
{
    return { { "operation", operation }, { "ownerId", OWNER }, { "feeEach", FEE },
             { "collateralAmount", collateral }, { "stablecoinAmount", stablecoins }, { "maximumBurn", stablecoins } };
}

}  // namespace
