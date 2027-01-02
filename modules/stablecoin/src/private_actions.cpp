#include "private_actions.h"

#include <algorithm>
#include <utility>

namespace stablecoin_module::private_actions {
namespace {

namespace path = private_path;
namespace notes = private_notes;
using Names = std::vector<std::string>;

const std::string GOAL = "goal";
const std::string ACTION = "action";
// Of an ordinary public account that something was moved from: nothing keeps it apart.
const std::string PLAIN = "plain";
// The nonces the owner had when its last step went out.
const std::string PASSED = "passed";
// The nonce of a transaction the person gave up on. What is sent in its place has the same one, or
// isn't sent.
const std::string INSTEAD = "instead";
// The last step's nonce is used up, and no receipt says by what.
const std::string UNSURE = "unsure";
const Names ASSOCIATED { path::TILL, path::COINS, path::BACK, path::CHANGE };
// How long a receipt may come after the state it belongs to.
constexpr long long RECEIPT_MILLISECONDS = 180000;
const Names OPERATIONS { "open", "deposit", "withdraw", "mint", "repay", "close", "hide", "claim" };
// Only these tidy up. When there is nothing left to tidy they are left out.
const Names CLEANING { "purse", "sweep", "refund" };

bool contains(const Names& names, const std::string& name)
{
    return std::find(names.begin(), names.end(), name) != names.end();
}

std::string text(const Json& map, const std::string& key)
{
    if (!map.is_object()) return {};
    const auto found = map.find(key);
    return found != map.end() && found->is_string() ? found->get<std::string>() : std::string();
}

Json at(const Json& map, const std::string& key, Json otherwise = Json::object())
{
    if (!map.is_object()) return otherwise;
    const auto found = map.find(key);
    return found != map.end() && found->type() == otherwise.type() ? *found : otherwise;
}

bool flag(const Json& map, const std::string& key)
{
    const auto found = map.find(key);
    return found != map.end() && found->is_boolean() && found->get<bool>();
}

Json good() { return {{"status", "ok"}, {"error", ""}}; }
Json bad(const std::string& error) { return {{"status", "error"}, {"error", error}}; }
// The node can still show the chain from before the last step. Asking again a little later helps.
Json again(Json answer)
{
    answer["askAgain"] = true;
    return answer;
}
bool isOk(const Json& answer) { return text(answer, "status") == "ok"; }

// An amount that the operation doesn't take. Hiding moves all of a token, for one: somebody who
// asks for a part of it must hear so, and not find all of it moved.
bool namesUnused(const Json& request)
{
    static const std::map<std::string, Names> TAKES {
        { "open", { "collateralAmount", "stablecoinAmount" } }, { "deposit", { "collateralAmount" } }, { "withdraw", { "collateralAmount" } },
        { "mint", { "stablecoinAmount" } }, { "repay", { "stablecoinAmount" } }, { "close", { "maximumBurn" } }, { "hide", { "nativeAmount" } },
    };
    const auto takes = TAKES.find(text(request, "operation"));
    if (takes == TAKES.end()) return false;
    for (const char* key : {"collateralAmount", "stablecoinAmount", "nativeAmount", "maximumBurn"})
        if (!contains(takes->second, key) && !path::isZero(text(request, key))) return true;
    return false;
}
// Every amount is a whole number in quotes from here on. One that can't be read would count as none.
bool readAmounts(Json& request)
{
    for (const char* key : {"collateralAmount", "stablecoinAmount", "nativeAmount", "maximumBurn"}) {
        const auto found = request.find(key);
        if (found == request.end()) continue;
        const auto given = found->is_number_integer() ? found->dump() : found->is_string() ? found->get<std::string>() : "-";
        if (given.empty()) request.erase(key);
        else if (path::isAmount(given)) request[key] = path::sum(given, "0");
        else return false;
    }
    return true;
}
// What is out of an action, to see whether another process has changed it.
std::string outOf(const Json& note)
{
    const auto action = at(note, ACTION);
    return text(action, "id") + "\n" + at(action, "current").dump() + "\n" + at(action, "sent").dump();
}
// Done again from what the chain shows, these do only what is left. The others would do it twice.
bool startsOver(const std::string& operation) { return operation == "open" || operation == "close"; }

// A quarter more than was shown is the same price; beyond that the person hasn't seen it.
bool rose(const std::string& now, const std::string& before)
{
    return !path::isZero(path::difference(path::times(now, 4), path::times(before, 5)));
}

// The answer to a question asked just before sending: nothing was sent.
Json unsent(const Json& answer)
{
    const auto error = text(answer, "error");
    return error == "account_read_failed" || error == "backend_error" ? bad("check_unanswered") : answer;
}

// What private accounts give the position's own account for fees.
std::string setAside(const path::Plan& plan)
{
    std::string much = "0";
    for (const auto& step : plan.steps)
        if (step.name == "fund") much = path::sum(much, text(step.request, "amount"));
    return much;
}

Json stepsOf(const path::Plan& plan)
{
    Json steps = Json::array();
    for (const auto& step : plan.steps) steps.push_back({{"name", step.name}, {"proof", step.proof}});
    return steps;
}

// A network that asks nothing, or more than there can ever be, was read wrongly.
bool believable(const std::string& fee) { return !path::isZero(fee) && fee.size() < 30; }

// A published wallet module signs nothing and doesn't say so. Only for the plainest transaction
// does a refusal by the program, or the wallet's error 99, mean that and nothing else.
bool cannotSign(const Json& trial)
{
    const std::string internal = "wallet FFI error 99", reason = text(trial, "reason");
    const auto found = reason.find(internal);
    const auto after = found == std::string::npos ? found : found + internal.size();
    return flag(trial, "wouldRevert") || text(trial, "error") == "would_revert"
        || (after != std::string::npos && (after == reason.size() || reason[after] < '0' || reason[after] > '9'));
}

Json associated(const Json& note)
{
    Json accounts = Json::object();
    for (const auto& which : ASSOCIATED)
        if (const auto id = text(note, which); !id.empty()) accounts[which] = id;
    return accounts;
}

// The public accounts of positions opened from private ones: their own, and those their
// repayments go through. Also of those that are closed: everybody can still read who they were.
Names privateSide(const notes::Notes::Read& read)
{
    Names found = read.former;
    for (auto note = read.positions.begin(); note != read.positions.end(); ++note) {
        if (flag(note.value(), PLAIN)) continue;
        // A claim alone only brings it the fee.
        if (associated(note.value()).empty() && text(note.value(), GOAL).empty()) continue;
        found.push_back(note.key());
        if (const auto till = text(note.value(), path::TILL); !till.empty()) found.push_back(till);
    }
    return found;
}

bool isEmpty(const Json& row)
{
    return path::isZero(text(row, "native")) && path::isZero(text(row, "collateral")) && path::isZero(text(row, "stablecoin"));
}

bool takes(const Json& row, const std::string& asset) { return row.contains(asset) && !row.at(asset).is_null(); }

std::string stepAt(const Json& action)
{
    const auto steps = at(action, "steps", Json::array());
    const auto current = action.value("current", std::size_t(0));
    return current < steps.size() ? text(steps[current], "name") : std::string();
}

struct Busy {
    bool& flag;
    explicit Busy(bool& which) : flag(which) { flag = true; }
    ~Busy() { flag = false; }
    Busy(const Busy&) = delete;
    Busy& operator=(const Busy&) = delete;
};

}  // namespace

// ---- what belongs together ------------------------------------------------------------------

Json Actions::accounts(const Json& request)
{
    const auto asked = at(request, "ownerIds", Json::array());
    if (!request.is_object() || asked.empty()) return bad("bad_request");
    const auto own = host_.accounts();
    if (!own) return bad("account_read_failed");
    const auto read = host_.notes().read();
    if (!read.error.empty()) return bad(read.error);
    auto result = good();
    result["positions"] = Json::object();
    for (const auto& entry : asked) {
        const auto id = entry.is_string() ? host_.spell(entry.get<std::string>()) : std::string();
        if (id.empty()) return bad("invalid_account_id");
        const auto note = at(read.positions, id);
        if (!own->open.count(id) || note.empty()) continue;
        auto row = associated(note);
        row["isPrivate"] = !flag(note, PLAIN);
        if (const auto goal = text(note, GOAL); !goal.empty()) row[GOAL] = goal;
        if (const auto action = at(note, ACTION); !action.empty()) row["actionId"] = text(action, "id");
        result["positions"][id] = row;
    }
    // Where notes were lost, a position without one may be private all the same.
    result["notesLost"] = read.lost;
    return result;
}

// ---- reading and measuring ------------------------------------------------------------------

std::string Actions::readChain(const Json& request, path::Chain& chain)
{
    chain = {};
    // The wallet knows its private accounts only as far as it has read the chain.
    if (!isOk(host_.call("syncPrivateAccounts", Json::object()))) return "check_unanswered";
    const auto owner = text(request, "ownerId");
    // The owner signs every step. A node that doesn't know of the last one yet would have it done again.
    if (const auto passed = text(request, PASSED); !passed.empty()) {
        const auto nonces = host_.call("accountNonces", {{"accountIds", {owner}}});
        if (!isOk(nonces) || path::isZero(path::difference(text(at(nonces, "nonces"), owner), passed)))
            return "check_unanswered";
    }
    const auto read = host_.call("positionAccount", {{"ownerId", owner}});
    chain.hasPosition = isOk(read);
    if (!chain.hasPosition && text(read, "error") != "not_found") return "check_unanswered";
    const auto position = at(read, "position");
    chain.collateral = text(position, "collateralAmount");
    chain.debt = text(position, "normalizedDebtAmount");

    Json ids = Json::array({owner});
    for (const auto& id : at(request, "accounts")) ids.push_back(id);
    const auto own = host_.call("accountFunds", {{"accountIds", ids}});
    const auto saved = host_.call("accountFunds", Json::object());
    if (!isOk(own) || !isOk(saved) || !at(own, "unreadAccounts", Json::array()).empty()) return "check_unanswered";
    for (const auto& row : at(own, "accounts", Json::array())) chain.funds[text(row, "accountId")] = row;
    chain.savings = at(saved, "accounts", Json::array());
    return {};
}

// Money only ever goes back to private accounts of this wallet, whatever a note says.
std::string Actions::ours(const Json& request) const
{
    const auto own = host_.accounts();
    if (!own) return "account_read_failed";
    if (!own->open.count(text(request, "ownerId"))) return "account_not_in_wallet";
    const auto accounts = at(request, "accounts");
    for (auto entry = accounts.begin(); entry != accounts.end(); ++entry)
        if (!(entry.key() == path::TILL ? own->open : own->hidden).count(entry.value().get<std::string>()))
            return "account_not_in_wallet";
    return {};
}

// A wallet restored from its phrase can make an account again that it had before. In public
// that would tie two positions together, so one that was ever used is passed over.
std::string Actions::makeUnused(bool is_public, std::string& made)
{
    for (int tries = 0; tries < 64; ++tries) {
        made = host_.makeAccount(is_public);
        if (made.empty()) return "account_not_made";
        if (!is_public) return {};
        const auto nonces = host_.call("accountNonces", {{"accountIds", {made}}});
        const auto funds = host_.call("accountFunds", {{"accountIds", {made}}});
        const auto rows = at(funds, "accounts", Json::array());
        if (!isOk(nonces) || !isOk(funds) || rows.size() != 1 || text(rows[0], "accountId") != made) return "check_unanswered";
        if (path::isZero(text(at(nonces, "nonces"), made)) && path::isZero(text(rows[0], "native")) && flag(rows[0], "canHold"))
            return {};
    }
    return "account_not_made";
}

std::string Actions::prepareAccounts(Json& request, const path::Chain& chain)
{
    const auto owner = text(request, "ownerId");
    const auto read = host_.notes().read();
    if (!read.error.empty()) return "records_busy";
    auto note = at(read.positions, owner);
    auto accounts = associated(note);
    // An ordinary public account that something is moved from stays one.
    if (text(request, "operation") != "hide") {
        note.erase(PLAIN);
    } else if (note.empty() && !chain.hasPosition && !contains(privateSide(read), owner)) {
        note[PLAIN] = true;
    }
    for (const auto& which : path::accountsFor(request, chain)) {
        if (accounts.contains(which)) continue;
        std::string made;
        if (const auto problem = makeUnused(which == path::TILL, made); !problem.empty()) return problem;
        accounts[which] = note[which] = made;
        // At once: an account that is forgotten costs a proof to replace.
        if (!host_.notes().save(owner, note).empty()) return "records_busy";
    }
    request["accounts"] = accounts;
    return {};
}

std::string Actions::feeForEach(const path::Chain& chain, Json& request)
{
    const auto owner = text(request, "ownerId");
    std::string saver, most = "0";
    for (const auto& saved : chain.savings)
        if (!path::isZero(path::difference(text(saved, "native"), most))) {
            saver = text(saved, "accountId");
            most = text(saved, "native");
        }
    const bool hides = text(request, "operation") == "hide";
    const auto own = text(at(chain.funds, owner), "native");
    // One unit from whoever can pay to an account that needn't be ready for it. Never from
    // another public account: that would show whose the first one is.
    std::vector<std::pair<std::string, std::string>> ways;
    if (!saver.empty()) ways.emplace_back(saver, owner);
    const auto change = text(at(request, "accounts"), path::CHANGE);
    const auto to = !change.empty() ? change
        : chain.savings.empty() ? std::string() : text(chain.savings[0], "accountId");
    // Also when a private account has a little: the owner was given money for just this.
    // For everything but moving it goes first, so an action is measured the same way from its
    // second step to the last, also when the private account has run low in between.
    if (!to.empty() && !path::isZero(own)) ways.emplace(hides ? ways.end() : ways.begin(), owner, to);
    request.erase("payer");
    std::string problem = "private_native_none";
    for (const auto& [from, target] : ways) {
        const auto tried = host_.call("transferFunds",
            {{"asset", "native"}, {"fromId", from}, {"toId", target}, {"amount", "1"}, {"signerId", owner},
             {"feePayerId", from}, {"dryRun", true}});
        if (cannotSign(tried)) return "wallet_cannot_sign";
        if (!isOk(tried)) {
            if (text(tried, "error") != "fee_payer_short") problem = "private_estimate_failed";
            continue;
        }
        // A price that reserves more than there can ever be was read wrongly as well.
        if (!believable(text(tried, "setAside")) || text(tried, "gasPrice").size() > 12) return "private_estimate_failed";
        request["feeEach"] = text(tried, "setAside");
        request["estimatedFee"] = text(tried, "estimatedFee");
        request["gasPrice"] = text(tried, "gasPrice");
        // An account that can't pay for itself has it paid by a private one.
        if (hides && from == saver && !path::isZero(path::difference(text(tried, "setAside"), own)))
            request["payer"] = saver;
        return {};
    }
    return problem;
}

// Moving something to private never brings money for fees to the public account. Where that one
// can't pay for all the steps, a private one pays for each of them.
path::Plan Actions::planFor(Json& request, const path::Chain& chain) const
{
    auto plan = path::plan(request, request.at("accounts"), chain);
    if (text(request, "operation") != "hide" || request.contains("payer")
        || (!contains(plan.names(), "fund") && plan.error != "private_native_short")) return plan;
    std::string most = "0";
    for (const auto& saved : chain.savings)
        if (!path::isZero(path::difference(text(saved, "native"), most))) {
            request["payer"] = text(saved, "accountId");
            most = text(saved, "native");
        }
    return request.contains("payer") ? path::plan(request, request.at("accounts"), chain) : plan;
}

// This device runs the programs of a proven step. Said before anything is sent: a step refused in
// the middle would leave what the steps before it brought to a public account.
std::string Actions::unknownPrograms(const path::Plan& plan)
{
    const bool runs = std::any_of(plan.steps.begin(), plan.steps.end(), [](const path::Step& step) {
        return step.proof && text(step.request, "asset") != "native";
    });
    if (!runs) return {};
    const auto read = host_.call("protocolState", Json::object());
    if (!isOk(read)) return text(read, "error") == "program_not_known" ? "program_not_known" : "account_read_failed";
    if (!flag(at(read, "protocol"), "programsKnown")) return "program_not_known";
    // Minting and withdrawing ask the clock, whose code only the network can tell.
    const bool asks = std::any_of(plan.steps.begin(), plan.steps.end(), [](const path::Step& step) {
        return step.proof && (step.name == "mint" || step.name == "withdraw");
    });
    if (!asks) return {};
    const auto clock = host_.call("clockProgram", {{"programId", text(at(read, "protocol"), "clockProgramIdHex")}});
    return isOk(clock) ? "" : text(clock, "error").empty() ? "account_read_failed" : text(clock, "error");
}

// ---- before anything is sent ----------------------------------------------------------------

Json Actions::preview(Json request)
{
    if (busy_) return bad("operation_running");
    const Busy busy(busy_);
    const auto owner = host_.spell(text(request, "ownerId"));
    if (owner.empty() || !contains(OPERATIONS, text(request, "operation")) || !readAmounts(request) || namesUnused(request))
        return bad("bad_request");
    request["ownerId"] = owner;
    const auto read = host_.notes().read();
    if (!read.error.empty()) return bad(read.error);
    // Accounts that don't exist yet count as empty.
    request["accounts"] = associated(at(read.positions, owner));
    if (const auto problem = ours(request); !problem.empty()) return bad(problem);
    request.erase(PASSED);
    path::Chain chain;
    bool made = false;
    auto problem = readChain(request, chain);
    // Trying this out takes a private account to move it to. Any will do, and nothing is noted.
    if (problem.empty() && text(request, "operation") == "hide" && chain.savings.empty()) {
        if (host_.makeAccount(false).empty()) return bad("account_not_made");
        made = true;
        problem = readChain(request, chain);
    }
    if (problem.empty()) problem = feeForEach(chain, request);
    if (!problem.empty()) return bad(problem == "check_unanswered" ? "account_read_failed" : problem);
    const auto plan = planFor(request, chain);
    if (const auto refusal = unknownPrograms(plan); !refusal.empty()) return bad(refusal);
    auto result = plan.error.empty() ? good() : bad(plan.error);
    result["madeAccount"] = made;
    result["shortBy"] = plan.shortBy;
    result["estimatedFee"] = text(request, "estimatedFee");
    result["feeEach"] = text(request, "feeEach");
    result["gasPrice"] = text(request, "gasPrice");
    result["transactions"] = std::to_string(plan.steps.size());
    result["proofs"] = std::to_string(plan.proofs());
    // What arrives on a private account: an amount can be named, and a fee may have to stay.
    if (text(request, "operation") == "hide")
        for (const auto& step : plan.steps)
            if (step.method == "transferFunds" && step.name != "fund") result["moves"] = text(step.request, "amount");
    if (const auto much = setAside(plan); !path::isZero(much)) result["setAside"] = much;
    result["fees"] = plan.fees;
    std::string most = "0";
    for (const auto& step : plan.steps) most = path::sum(most, step.most);
    result["most"] = most;
    result["leaves"] = plan.leaves;
    result["stays"] = plan.stays;
    result["steps"] = stepsOf(plan);
    return result;
}

Json Actions::start(Json request)
{
    if (busy_) return bad("operation_running");
    const Busy busy(busy_);
    const auto owner = host_.spell(text(request, "ownerId")), operation = text(request, "operation");
    if (owner.empty() || !contains(OPERATIONS, operation) || !readAmounts(request) || namesUnused(request)) return bad("bad_request");
    const auto agreed = at(request, "agreedFee");
    request.erase("agreedFee");
    const bool giveUp = flag(request, "giveUpLast");
    request.erase("giveUpLast");
    for (const char* ours : {"feeEach", "estimatedFee", "gasPrice", "agreedFeeEach", "limitEach", "limitPrice", "looseCollateral", "payer", "accounts"}) request.erase(ours);
    request.erase(PASSED);
    request["ownerId"] = owner;

    const auto before = host_.notes().read();
    if (!before.error.empty()) return bad(before.error);
    Action action { owner, at(before.positions, owner), {} };
    action.was = outOf(action.note);
    std::string instead;
    if (!at(action.note, ACTION).empty()) {
        const auto last = at(action.data(), "sent");
        // One step at a time, also for somebody who starts anew: what is out may still arrive.
        const auto out = settle(action);
        const auto state = text(out, "state"), error = text(out, "error");
        // Nobody knows what became of it, so it isn't given up either.
        if (error == "check_unanswered" || error == "records_busy") return out;
        // It went through between the look at it and giving it up. What the person wanted in its
        // place would come on top.
        if (giveUp && !last.empty() && (out.is_null() || flag(out, "placeTaken")) && !startsOver(operation)) {
            auto refusal = bad("earlier_went_first");
            refusal["transactionId"] = text(last, "transactionId");
            return refusal;
        }
        // Giving up on it is for the person to say. What is sent in its place has the same nonce, so only
        // one of them can go through (submit). Starting anew is fine when its place is taken: it
        // can't arrive any more.
        if (state == "working" || ((state == "waiting" || state == "unknown") && !giveUp && !flag(out, "placeTaken"))) {
            auto refusal = bad(state == "unknown" ? "operation_unresolved" : "operation_running");
            refusal["actionId"] = text(action.data(), "id");
            refusal["state"] = state;
            refusal["sentAt"] = text(at(action.data(), "sent"), "sentAt");
            refusal["transactionId"] = text(at(action.data(), "sent"), "transactionId");
            return refusal;
        }
        if ((state == "waiting" || state == "unknown") && !flag(out, "placeTaken")) instead = text(at(action.data(), "sent"), "before");
        // What is read has to know of the last one, also when nobody knows which took its place.
        const auto passed = flag(out, "placeTaken") ? text(at(action.data(), "sent"), "before") : text(action.data(), PASSED);
        if (!passed.empty()) request[PASSED] = passed;
    }
    // An account that signed for something else before would tie this position to it. What was
    // begun here is noted, and goes on.
    if (operation == "open" && at(before.positions, owner).empty()) {
        const auto nonces = host_.call("accountNonces", {{"accountIds", {owner}}});
        const auto nonce = text(at(nonces, "nonces"), owner);
        if (!isOk(nonces) || nonce.empty()) return bad("account_read_failed");
        if (!path::isZero(nonce)) return bad("owner_used");
    }
    request["accounts"] = associated(action.note);
    if (const auto problem = ours(request); !problem.empty()) return bad(problem);
    path::Chain chain;
    auto problem = readChain(request, chain);
    if (problem.empty()) problem = prepareAccounts(request, chain);
    // The accounts made just now have to be read as well.
    if (problem.empty()) problem = readChain(request, chain);
    if (problem.empty())
        for (const auto& which : path::accountsFor(request, chain))
            if (!request.at("accounts").contains(which)) problem = "position_changed";
    if (problem.empty()) problem = feeForEach(chain, request);
    if (!problem.empty()) return bad(problem);
    // Somebody can send the owner a little collateral while the closing runs. That isn't worth
    // stopping for, or a proof.
    request["looseCollateral"] = !path::isZero(text(at(chain.funds, owner), "collateral"));
    const auto plan = planFor(request, chain);
    if (!plan.error.empty()) {
        auto result = bad(plan.error);
        result["shortBy"] = plan.shortBy;
        return result;
    }
    if (const auto refusal = unknownPrograms(plan); !refusal.empty()) return bad(refusal);
    // Without a price nobody has agreed to one.
    std::size_t most = 0;
    for (const char digit : text(agreed, "transactions"))
        most = digit < '0' || digit > '9' || most > 1000 ? 0 : most * 10 + std::size_t(digit - '0');
    if (!plan.steps.empty()
        && (rose(text(request, "estimatedFee"), text(agreed, "estimatedFee"))
            || rose(setAside(plan), text(agreed, "setAside")) || plan.steps.size() > most))
        return bad("fee_rose");
    // Every step is compared with it again.
    request["agreedFeeEach"] = text(agreed, "estimatedFee");
    if (const auto each = text(agreed, "feeEach"); believable(each)) {
        request["limitEach"] = each;
        request["limitPrice"] = text(agreed, "gasPrice");
    }

    const auto read = host_.notes().read();
    if (!read.error.empty()) return bad("records_busy");
    const bool plain = flag(at(read.positions, owner), PLAIN);
    action.note = request.at("accounts");
    if (plan.steps.empty()) {
        if (operation != "hide" && operation != "close") return bad("bad_request");
        // Nothing is left there.
        if (!host_.notes().save(owner, Json::object()).empty()) return bad("records_busy");
        auto result = good();
        result["state"] = "done";
        result["steps"] = Json::array();
        return result;
    }
    const bool claims = operation == "claim";
    if (claims) {
        // Only the fee for it goes to the owner. What was begun with the position stays noted.
        action.note = at(read.positions, owner);
    } else {
        if (plain && operation == "hide") action.note[PLAIN] = true;
        for (const char* key : {"collateralAmount", "stablecoinAmount"}) action.note[key] = text(request, key);
        action.note[GOAL] = operation;
    }
    action.note[ACTION] = {{"id", host_.newId()}, {"request", request}, {"steps", stepsOf(plan)},
                           {"current", 0}, {PASSED, text(request, PASSED)}};
    if (!instead.empty()) action.data()[INSTEAD] = instead;
    // Without the note the accounts made for this couldn't be told from others later. For good is
    // who they were: closing forgets the note, and everybody can go on seeing them.
    Names own {owner};
    if (const auto till = text(action.note, path::TILL); !till.empty()) own.push_back(till);
    bool overtaken = false;
    const auto saved = host_.notes().change([&](notes::Notes::Read& all) {
        overtaken = outOf(at(all.positions, owner)) != action.was;
        if (overtaken) return;
        all.positions[owner] = action.note;
        if (claims || action.note.contains(PLAIN)) return;
        for (const auto& id : own)
            if (!contains(all.former, id)) all.former.push_back(id);
    });
    if (!saved.empty() || overtaken) return bad("records_busy");
    checked_[text(action.data(), "id")] = stepAt(action.data());
    return described(action, "ready");
}

// ---- one step after the other ---------------------------------------------------------------

std::optional<Actions::Action> Actions::find(const std::string& id, std::string& error) const
{
    const auto read = host_.notes().read();
    error = read.error.empty() ? "action_not_found" : read.error;
    if (!read.error.empty() || id.empty()) return std::nullopt;
    for (auto note = read.positions.begin(); note != read.positions.end(); ++note)
        if (text(at(note.value(), ACTION), "id") == id) return Action {note.key(), note.value(), outOf(note.value())};
    return std::nullopt;
}

// Not over what another process wrote down since: that could be the trace of a transaction.
std::string Actions::save(Action& action) const
{
    bool overtaken = false;
    const auto problem = host_.notes().change([&](notes::Notes::Read& all) {
        overtaken = outOf(at(all.positions, action.owner)) != action.was;
        if (overtaken) return;
        if (action.note.empty()) all.positions.erase(action.owner);
        else all.positions[action.owner] = action.note;
    });
    if (!problem.empty() || overtaken) return "records_busy";
    action.was = outOf(action.note);
    return {};
}

Json Actions::described(Action& action, const std::string& state) const
{
    const auto& data = action.data();
    auto result = good();
    result["actionId"] = text(data, "id");
    result["ownerId"] = action.owner;
    result["operation"] = text(at(data, "request"), "operation");
    result["state"] = state;
    result["steps"] = at(data, "steps", Json::array());
    result["current"] = data.value("current", 0);
    result["step"] = stepAt(data);
    if (const auto sent = at(data, "sent"); !sent.empty())
        for (const char* key : {"submissionId", "transactionId", "sentAt"})
            if (const auto value = text(sent, key); !value.empty()) result[key] = value;
    return result;
}

Json Actions::settle(Action& action)
{
    auto& data = action.data();
    auto sent = at(data, "sent");
    if (sent.empty()) return {};
    const auto over = [&](const char* status) {
        auto& step = data["steps"][data.value("current", std::size_t(0))];
        step["status"] = status;
        if (const auto id = text(sent, "transactionId"); !id.empty()) step["transactionId"] = id;
        data.erase("sent");
        data.erase(INSTEAD);
        data.erase(UNSURE);
    };
    if (text(sent, "transactionId").empty()) {
        const auto known = host_.call("submissionState", {{"submissionId", text(sent, "submissionId")}});
        if (isOk(known) && text(known, "state") == "working") return described(action, "working");
        const auto result = at(known, "result");
        const auto error = text(result, "error");
        if (const auto id = text(result, "transactionId"); !id.empty()) {
            data["sent"]["transactionId"] = sent["transactionId"] = id;
            if (const auto problem = save(action); !problem.empty()) return bad("records_busy");
        } else if (isOk(known) && !error.empty() && error != "submission_unknown") {
            // It was refused before it was sent, so it can be tried again.
            data.erase("sent");
            if (const auto problem = save(action); !problem.empty()) return bad("records_busy");
            auto failure = result;
            if (error == "fee_rose") failure["error"] = "fees_went_up";
            return failure;
        }
        // No answer, or a module that was started since, says nothing: then the nonce tells.
    }
    bool included = false, sure = false;
    if (const auto id = text(sent, "transactionId"); !id.empty()) {
        const auto receipt = host_.call("transactionStatus", {{"transactionId", id}});
        const auto outcome = text(receipt, "transactionStatus");
        if (outcome == "reverted") {
            over("failed");
            data[PASSED] = text(sent, "before");
            // It cost a fee. Trying it again takes the person's word.
            data["stopped"] = "transaction_reverted";
            if (const auto problem = save(action); !problem.empty()) return bad("records_busy");
            return bad("transaction_reverted");
        }
        included = sure = outcome == "applied";
        // No answer about the receipt says no more than that it isn't there yet. An embedded
        // sequencer never has one.
        if (!included && text(receipt, "error") != "receipt_unavailable") {
            auto waiting = described(action, "waiting");
            const auto nonces = host_.call("accountNonces", {{"accountIds", {action.owner}}});
            if (!isOk(nonces) || path::isZero(path::difference(text(at(nonces, "nonces"), action.owner), text(sent, "before"))))
                return waiting;
            // Its place is taken, by itself or by another transaction. The receipt of a transaction
            // can come after its state, so it gets time to say that it failed.
            auto since = text(sent, "passedAt");
            if (since.empty()) {
                data["sent"]["passedAt"] = since = std::to_string(host_.now());
                if (const auto problem = save(action); !problem.empty()) return bad("records_busy");
            }
            waiting["placeTaken"] = true;
            if (host_.now() - std::stoll(since) < RECEIPT_MILLISECONDS) return waiting;
            included = true;
        }
    }
    if (!included) {
        // A wallet that was started again hasn't read the newest blocks.
        if (!isOk(host_.call("syncPrivateAccounts", Json::object()))) return again(bad("check_unanswered"));
        const auto nonces = host_.call("accountNonces", {{"accountIds", {action.owner}}});
        if (!isOk(nonces)) return again(bad("check_unanswered"));
        if (path::isZero(path::difference(text(at(nonces, "nonces"), action.owner), text(sent, "before"))))
            return described(action, text(sent, "transactionId").empty() ? "unknown" : "waiting");
        // Something the owner signed went through at that nonce. The plan for what is next is made
        // from the chain, so it shows whether it was this.
    }
    over("done");
    if (!sure) data[UNSURE] = true;
    data[PASSED] = text(sent, "before");
    data["current"] = data.value("current", std::size_t(0)) + 1;
    return save(action).empty() ? Json() : bad("records_busy");
}

Json Actions::check(const std::string& step, const Json& request)
{
    path::Chain chain;
    const auto problem = readChain(request, chain);
    const auto plan = problem.empty() ? path::plan(request, at(request, "accounts"), chain) : path::Plan();
    const auto names = plan.names();
    const auto first = names.empty() ? std::string() : names.front();
    if (!problem.empty() || first != step) {
        // The repayment took all that was set ready for it, or moving what is left of the fees
        // would cost more than it brings.
        // And what an account got for fees can be enough without the next one's part.
        if (problem.empty() && plan.error.empty() && !contains(names, step)
            && (step == "fund" ? !names.empty() : contains(CLEANING, step) && (names.empty() || contains(CLEANING, first)))) {
            auto result = good();
            result["skip"] = true;
            return result;
        }
        auto result = bad(!problem.empty() ? problem : !plan.error.empty() ? plan.error
                          // More money for the rest: that takes the person's word, at the new numbers.
                          : first == "fund" ? "fees_went_up" : "position_changed");
        result["shortBy"] = plan.shortBy;
        return again(result);
    }
    // The price may have risen while the steps before ran, and was agreed to as it was. What can't
    // be measured now is still held to the step's own limit when it is tried out.
    auto now = request;
    const auto unmeasured = feeForEach(chain, now);
    if (unmeasured.empty() && !text(request, "agreedFeeEach").empty()
        && rose(text(now, "estimatedFee"), text(request, "agreedFeeEach")))
        return bad("fees_went_up");
    const auto operation = text(request, "operation");
    const bool mints = (operation == "open" || operation == "mint") && (step == "mint" || step == "purse");
    const bool withdraws = operation == "withdraw";
    if (!mints && !withdraws) return good();
    // The limits can have moved while this device was proving, and a refused step costs a fee.
    const std::string amount = withdraws ? "collateralAmount" : "stablecoinAmount";
    Json question = {{"operation", withdraws ? operation : "mint"}, {"ownerId", text(request, "ownerId")}, {amount, text(request, amount)}};
    if (const auto margin = request.find("warningMargin"); margin != request.end()) question["warningMargin"] = *margin;
    auto answer = unsent(host_.call("previewOperation", question));
    // Right after an opening a node can still answer from before it.
    if (operation == "open" && text(answer, "error") == "position_not_found") answer["error"] = "position_unseen";
    if (!isOk(answer)) return answer;
    const auto shown = at(answer, "preview");
    if (!flag(shown, "allowed")) return bad(text(shown, "violation"));
    return text(shown, "violationLater").empty() ? good() : bad(withdraws ? "withdraw_too_late" : "mint_too_late");
}

Json Actions::submit(Action& action, const std::string& step, const std::string& id)
{
    auto& data = action.data();
    auto request = at(data, "request");
    request[PASSED] = text(data, PASSED);
    if (const auto problem = ours(request); !problem.empty()) return bad(problem);
    path::Chain chain;
    if (const auto problem = readChain(request, chain); !problem.empty()) return again(bad(problem));
    const auto plan = path::plan(request, at(request, "accounts"), chain);
    if (!plan.error.empty() || plan.steps.empty() || plan.steps.front().name != step)
        return bad(plan.error.empty() ? "position_changed" : plan.error);
    const auto& next = plan.steps.front();
    const auto nonces = host_.call("accountNonces", {{"accountIds", {action.owner}}});
    const auto before = text(at(nonces, "nonces"), action.owner);
    if (!isOk(nonces) || before.empty()) return again(bad("check_unanswered"));
    // One that was given up went through after all. This would come after it, not in its place.
    const auto instead = text(data, INSTEAD);
    const auto late = [&]() -> Json {
        data.erase("sent");
        data["stopped"] = "earlier_went_first";
        return bad(save(action).empty() ? "earlier_went_first" : "records_busy");
    };
    if (!instead.empty() && before != instead) return late();
    // First what will tell later whether it went through, then the transaction.
    data["sent"] = {{"submissionId", id}, {"before", before}, {"sentAt", std::to_string(host_.now())}};
    if (!save(action).empty()) {
        data.erase("sent");
        return bad("records_busy");
    }
    auto ask = next.request;
    ask["submissionId"] = id;
    // Read again after the trial, which takes a while, right before it is sent.
    ask["expected"] = {{"accountId", action.owner}, {"nonce", before}};
    ask["maximumFee"] = next.most;
    if (next.proof) ask["answerAtOnce"] = true;
    const auto result = host_.call(next.method, ask);
    if (text(result, "state") == "working") return described(action, "working");
    const auto error = text(result, "error");
    if (const auto hash = text(result, "transactionId"); !hash.empty()) {
        data["sent"]["transactionId"] = hash;
        // It is out whether or not this can be written down. Without it the nonce tells.
        save(action);
        return described(action, "waiting");
    }
    // An answer that says nothing isn't a refusal.
    if (error.empty() || error == "submission_unknown") {
        auto open = described(action, "unknown");
        open["reason"] = text(result, "reason");
        return open;
    }
    if (error == "nonce_moved" && !instead.empty()) return late();
    data.erase("sent");
    if (!save(action).empty()) return bad("records_busy");
    auto failure = result;
    if (error == "fee_rose") failure["error"] = "fees_went_up";
    if (error == "nonce_moved") failure["error"] = "position_changed";
    return failure;
}

// The note of a position that is gone isn't needed any more.
bool Actions::finish(Action& action, bool unsure, bool& gone)
{
    const auto operation = text(at(action.data(), "request"), "operation");
    gone = operation == "close" && !unsure;
    if (operation == "hide" || (operation == "close" && unsure)) {
        const auto read = host_.call("positionAccount", {{"ownerId", action.owner}});
        gone = text(read, "error") == "not_found";
        if (operation == "close" && !gone && !isOk(read)) return false;
    }
    // What may not have happened stays noted as begun: the chain shows whether something is left to do.
    if (operation != "claim" && !(unsure && startsOver(operation) && !gone)) action.note.erase(GOAL);
    action.note.erase(ACTION);
    if (gone) action.note = Json::object();
    save(action);
    return true;
}

// The module answers others while it waits for the wallet. Who asks for the same step meanwhile is
// told of the one that is being made.
Json Actions::next(const Json& request)
{
    if (busy_) return meanwhile(request);
    const Busy busy(busy_);
    const Busy with(stepping_);
    std::string error;
    auto action = find(text(request, "actionId"), error);
    if (!action) return bad(error);
    stepped_ = text(action->data(), "id");
    if (const auto out = settle(*action); !out.is_null()) return out;
    const auto id = text(action->data(), "id");
    if (const auto stopped = text(action->data(), "stopped"); !stopped.empty()) return bad(stopped);
    while (true) {
        const auto step = stepAt(action->data());
        if (step.empty()) {
            const bool unsure = flag(action->data(), UNSURE), closes = text(at(action->data(), "request"), "operation") == "close";
            auto result = described(*action, "done");
            bool gone = false;
            if (!finish(*action, unsure, gone)) return again(bad("check_unanswered"));
            if (unsure && !(closes && gone)) result["state"] = "unsure";
            checked_.erase(id);
            return result;
        }
        const auto was = checked_.find(id);
        const bool fresh = was != checked_.end() && was->second == step;
        if (!fresh) {
            auto asked = at(action->data(), "request");
            asked[PASSED] = text(action->data(), PASSED);
            const auto answer = check(step, asked);
            if (!isOk(answer)) return answer;
            if (flag(answer, "skip")) {
                auto& data = action->data();
                data["steps"][data.value("current", std::size_t(0))]["status"] = "skipped";
                data["current"] = data.value("current", std::size_t(0)) + 1;
                if (!save(*action).empty()) return bad("records_busy");
                continue;
            }
            checked_[id] = step;
        }
        if (flag(request, "onlyCheck")) return described(*action, "ready");
        // Who counts the steps along gets the one that was named, or none.
        if (const auto expected = text(request, "step"); !expected.empty() && expected != step) return bad("position_changed");
        checked_.erase(id);
        const auto given = text(request, "submissionId");
        return submit(*action, step, given.empty() ? host_.newId() : given);
    }
}

Json Actions::meanwhile(const Json& request) const
{
    // Busy with something else: of this nothing was sent.
    if (!stepping_ || text(request, "actionId") != stepped_) return again(bad("operation_running"));
    std::string error;
    auto action = find(text(request, "actionId"), error);
    return action ? described(*action, "working") : bad(error);
}

Json Actions::state(const Json& request)
{
    if (busy_) return meanwhile(request);
    const Busy busy(busy_);
    std::string error;
    auto action = find(text(request, "actionId"), error);
    if (!action) return bad(error);
    const auto out = settle(*action);
    if (!out.is_null()) return out;
    if (const auto stopped = text(action->data(), "stopped"); !stopped.empty()) return bad(stopped);
    if (!stepAt(action->data()).empty()) return described(*action, "ready");
    return described(*action, flag(action->data(), UNSURE) ? "unsure" : "done");
}

// ---- going on, and back ---------------------------------------------------------------------

// What was begun last, with the numbers it was begun with. Without agreedFee it is only shown.
Json Actions::resume(const Json& request)
{
    const auto owner = host_.spell(text(request, "ownerId"));
    const auto read = host_.notes().read();
    if (!read.error.empty()) return bad(read.error);
    const auto note = at(read.positions, owner);
    const auto goal = text(note, GOAL);
    // Only these two can be read off the chain. A deposit that went through would be made again.
    if (goal != "open" && goal != "close") return bad("nothing_begun");
    auto asked = at(at(note, ACTION), "request");
    if (text(asked, "operation") != goal) asked = Json::object();
    asked["operation"] = goal;
    asked["ownerId"] = owner;
    for (const char* key : {"collateralAmount", "stablecoinAmount"}) asked[key] = text(note, key);
    for (const char* key : {"maximumBurn", "warningMargin", "giveUpLast", "agreedFee"})
        if (request.contains(key)) asked[key] = request.at(key);
    return request.contains("agreedFee") ? start(asked) : preview(asked);
}

// What public accounts of a position still hold goes back to private ones.
Json Actions::giveBack(Json request)
{
    if (!request.is_object()) return bad("bad_request");
    request["operation"] = "hide";
    return request.contains("agreedFee") ? start(request) : preview(request);
}

Json Actions::dismiss(const Json& request)
{
    if (busy_) return bad("operation_running");
    const Busy busy(busy_);
    const auto owner = host_.spell(text(request, "ownerId"));
    const auto read = host_.notes().read();
    if (!read.error.empty()) return bad(read.error);
    Action action {owner, at(read.positions, owner), {}};
    action.was = outOf(action.note);
    if (text(action.note, GOAL).empty()) return bad("nothing_begun");
    if (!at(action.note, ACTION).empty()) {
        settle(action);
        if (!at(action.data(), "sent").empty()) return bad("operation_running");
    }
    action.note.erase(GOAL);
    action.note.erase(ACTION);
    return save(action).empty() ? good() : bad("records_busy");
}

// ---- private and public apart ---------------------------------------------------------------

// The positions as the caller has just read them, or read now.
Json Actions::positions(const Json& request)
{
    if (const auto given = request.find("positions"); given != request.end() && given->is_array())
        return {{"status", "ok"}, {"positions", *given}};
    return host_.call("positions", Json::object());
}

// What private accounts hold, what public ones hold that may belong there, and what was begun and
// isn't finished.
Json Actions::overview(const Json& request)
{
    if (!request.is_object()) return bad("bad_request");
    const auto own = host_.accounts();
    if (!own) return bad("account_read_failed");
    const auto read = host_.notes().read();
    if (!read.error.empty()) return bad(read.error);
    const auto listed = positions(request);
    if (!isOk(listed)) return bad(text(listed, "error"));
    const auto saved = host_.call("accountFunds", Json::object());
    const auto open = host_.call("accountFunds", {{"accountIds", own->open}});
    for (const auto* answer : {&saved, &open})
        if (!isOk(*answer)) return bad(text(*answer, "error").empty() ? "account_read_failed" : text(*answer, "error"));

    auto shown = good();
    shown["complete"] = at(saved, "unreadAccounts", Json::array()).empty() && at(open, "unreadAccounts", Json::array()).empty();
    for (const char* asset : {"native", "collateral", "stablecoin"}) {
        std::string total = "0";
        for (const auto& row : at(saved, "accounts", Json::array())) total = path::sum(total, text(row, asset));
        shown[asset] = total;
    }
    Names standing, indebted;
    for (const auto& position : at(listed, "positions", Json::array())) {
        standing.push_back(text(position, "ownerId"));
        if (!path::isZero(text(at(position, "standing"), "normalizedDebtAmount"))) indebted.push_back(standing.back());
    }
    Json rows = Json::object();
    for (const auto& row : at(open, "accounts", Json::array())) rows[text(row, "accountId")] = row;
    // What was begun and still has something to it. The accounts of those aren't offered for
    // anything else.
    Names taken;
    Json unfinished = Json::array(), waitingCoins = Json::object();
    for (auto entry = read.positions.begin(); entry != read.positions.end(); ++entry) {
        const auto& note = entry.value();
        if (!own->open.count(entry.key())) continue;
        const auto goal = text(note, GOAL), till = text(note, path::TILL);
        const bool stands = contains(standing, entry.key());
        if (stands) {
            taken.push_back(till);
            // Brought there for a repayment that didn't happen.
            if (const auto coins = text(at(rows, till), "stablecoin"); !path::isZero(coins)) waitingCoins[entry.key()] = coins;
        }
        // Open, and nothing else was asked for or the debt is there.
        if (stands && goal == "open" && (path::isZero(text(note, "stablecoinAmount")) || contains(indebted, entry.key()))) continue;
        if ((goal != "open" && goal != "close")
            || (!stands && isEmpty(at(rows, entry.key())) && isEmpty(at(rows, till)))) continue;
        taken.push_back(entry.key());
        taken.push_back(till);
        Json begun = {{"ownerId", entry.key()}, {"operation", goal}, {"hasPosition", stands},
                      {"collateralAmount", text(note, "collateralAmount")}, {"stablecoinAmount", text(note, "stablecoinAmount")}};
        if (const auto action = at(note, ACTION); !action.empty()) begun["actionId"] = text(action, "id");
        unfinished.push_back(begun);
    }
    // Private is what the notes say, or what was agreed to. An account for collateral on the owner
    // is a sign, and other apps can have made one too.
    const auto side = privateSide(read);
    Names owners, unknown, unsure, reserved;
    Json waiting = Json::object(), loose = Json::array();
    for (auto entry = rows.begin(); entry != rows.end(); ++entry) {
        const auto& row = entry.value();
        const bool known = contains(read.opened, entry.key()), holds = takes(row, "collateral");
        if (contains(standing, entry.key())) {
            if (contains(side, entry.key())) owners.push_back(entry.key());
            else if (holds && !known) unknown.push_back(entry.key());
            if (holds && !known && !path::isZero(text(row, "collateral"))) waiting[entry.key()] = text(row, "collateral");
        } else if (!contains(taken, entry.key()) && !isEmpty(row)) {
            loose.push_back({{"id", entry.key()}, {"native", text(row, "native")}, {"collateral", text(row, "collateral")},
                             {"stablecoin", text(row, "stablecoin")}});
        }
    }
    for (const auto& id : standing) {
        if (contains(owners, id)) continue;
        if (contains(side, id)) owners.push_back(id);
        else if (!rows.contains(id)) unsure.push_back(id);
    }
    for (const auto& id : own->open)
        if (contains(side, id)) reserved.push_back(id);
    shown["unsure"] = unsure;
    shown["waitingCoins"] = waitingCoins;
    shown["unknown"] = unknown;
    shown["exposed"] = loose;
    shown["owners"] = owners;
    shown["waiting"] = waiting;
    shown["unfinished"] = unfinished;
    // Public accounts that are for no public use.
    shown["reserved"] = reserved;
    shown["notesLost"] = read.lost;
    return shown;
}

// Whether the accounts of something the person wants to do in public have to do with a private
// position. `use` is fine, private, may_be_private or unknown, for the accounts named.
Json Actions::checkPublicUse(const Json& request)
{
    if (!request.is_object()) return bad("bad_request");
    const auto answer = [](const char* use, const std::string& reason, const Names& accounts) {
        auto result = good();
        result["use"] = use;
        result["reason"] = reason;
        result["accounts"] = accounts;
        return result;
    };
    const bool opens = text(request, "operation") == "open";
    std::vector<std::pair<std::string, std::string>> parts;
    Names all;
    const auto add = [&](const char* key, const char* why) {
        const auto given = text(request, key);
        if (given.empty()) return true;
        const auto id = host_.spell(given);
        if (id.empty()) return false;
        parts.emplace_back(id, why);
        all.push_back(id);
        return true;
    };
    if (!add("feePayerId", "fee_payer_private") || !add("userCollateralHoldingId", "holding_is_private")
        || !add("userStablecoinHoldingId", "holding_is_private") || (!opens && !add("ownerId", "position_is_private")))
        return bad("invalid_account_id");
    const auto read = host_.notes().read();
    // Notes that can't be read say nothing, and that isn't "no".
    if (!read.error.empty()) return answer("unknown", read.error, all);
    const auto apart = privateSide(read);
    for (const auto& [id, why] : parts)
        if (contains(apart, id)) return answer("private", why, {id});
    // An opening that has had something from private accounts isn't finished from public ones.
    const auto owner = host_.spell(text(request, "ownerId"));
    if (opens && contains(apart, owner)) {
        const auto funds = host_.call("accountFunds", {{"accountIds", Json::array({owner})}});
        const auto found = at(funds, "accounts", Json::array());
        const Json row = found.empty() ? Json::object() : found[0];
        if (!isOk(funds) || text(row, "accountId") != owner) return answer("unknown", "account_read_failed", {owner});
        const auto nonces = host_.call("accountNonces", {{"accountIds", {owner}}});
        const auto nonce = text(at(nonces, "nonces"), owner);
        if (!isOk(nonces) || nonce.empty()) return answer("unknown", "account_read_failed", {owner});
        if (!path::isZero(nonce) || !path::isZero(text(row, "native")) || !flag(row, "canHold"))
            return answer("private", "opening_is_private", {owner});
    }
    // That is all that is proven. Without notes, as after a restore, there are only signs: the
    // private way always gives the owner an account for collateral, and after a closing that one and
    // the till are empty. Other apps can have made the same. So the person is told and decides, once
    // for each account.
    Names known = read.opened, asked;
    for (const auto& id : at(request, "agreed", Json::array()))
        if (id.is_string()) known.push_back(host_.spell(id.get<std::string>()));
    for (const auto& id : all)
        if (!contains(known, id) && !contains(asked, id)) asked.push_back(id);
    if (asked.empty()) return answer("fine", "", {});
    const auto listed = positions(request);
    const auto funds = host_.call("accountFunds", {{"accountIds", asked}});
    if (!isOk(listed) || !isOk(funds) || !at(funds, "unreadAccounts", Json::array()).empty())
        return answer("unknown", "account_read_failed", asked);
    Names owners;
    for (const auto& position : at(listed, "positions", Json::array())) owners.push_back(text(position, "ownerId"));
    if (!opens) owners.push_back(owner);
    // In a wallet made from its phrase, or where notes were lost, a missing note means nothing.
    const bool restored = flag(request, "restored") || read.lost;
    Names unsure;
    for (const auto& row : at(funds, "accounts", Json::array())) {
        const auto emptied = [&](const char* asset) { return takes(row, asset) && path::isZero(text(row, asset)); };
        if (restored || emptied("collateral") || emptied("stablecoin")
            || (contains(owners, text(row, "accountId")) && takes(row, "collateral")))
            unsure.push_back(text(row, "accountId"));
    }
    return unsure.empty() ? answer("fine", "", {}) : answer("may_be_private", "may_be_private", unsure);
}

// The person uses these in public from here on, so they aren't asked about again. An account that
// opens a position in public has no private note any more.
Json Actions::agreePublicUse(const Json& request)
{
    if (busy_) return bad("operation_running");
    const Busy busy(busy_);
    const auto own = host_.accounts();
    if (!own) return bad("account_read_failed");
    Names ids;
    for (const auto& entry : at(request, "accountIds", Json::array())) {
        const auto id = entry.is_string() ? host_.spell(entry.get<std::string>()) : std::string();
        if (id.empty()) return bad("invalid_account_id");
        // Somebody else's isn't this wallet's to agree about.
        if (own->open.count(id)) ids.push_back(id);
    }
    const auto owner = text(request, "operation") == "open" ? host_.spell(text(request, "ownerId")) : std::string();
    bool running = false;
    const auto problem = host_.notes().change([&](notes::Notes::Read& all) {
        if (!owner.empty()) {
            running = !at(at(at(all.positions, owner), ACTION), "sent").empty();
            if (running) return;
            all.positions.erase(owner);
            all.former.erase(std::remove(all.former.begin(), all.former.end(), owner), all.former.end());
        }
        for (const auto& id : ids)
            if (!contains(all.opened, id)) all.opened.push_back(id);
    });
    return running ? bad("operation_running") : problem.empty() ? good() : bad("records_busy");
}

}  // namespace stablecoin_module::private_actions
