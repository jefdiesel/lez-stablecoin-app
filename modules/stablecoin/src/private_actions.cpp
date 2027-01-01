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
const Names ASSOCIATED { path::TILL, path::COINS, path::BACK, path::CHANGE };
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
    } else if (note.empty() && !chain.hasPosition && !contains(read.former, owner)) {
        bool is_till = false;
        for (const auto& other : read.positions) is_till = is_till || (!flag(other, PLAIN) && text(other, path::TILL) == owner);
        if (!is_till) note[PLAIN] = true;
    }
    for (const auto& which : path::accountsFor(request, chain)) {
        if (accounts.contains(which)) continue;
        const auto made = host_.makeAccount(which == path::TILL);
        if (made.empty()) return "account_not_made";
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
        if (!believable(text(tried, "setAside"))) return "private_estimate_failed";
        request["feeEach"] = text(tried, "setAside");
        request["estimatedFee"] = text(tried, "estimatedFee");
        // An account that can't pay for itself has it paid by a private one.
        if (hides && from == saver && !path::isZero(path::difference(text(tried, "setAside"), own)))
            request["payer"] = saver;
        return {};
    }
    return problem;
}

// ---- before anything is sent ----------------------------------------------------------------

Json Actions::preview(Json request)
{
    if (busy_) return bad("operation_running");
    const Busy busy(busy_);
    const auto owner = host_.spell(text(request, "ownerId"));
    if (owner.empty() || !contains(OPERATIONS, text(request, "operation"))) return bad("bad_request");
    request["ownerId"] = owner;
    const auto read = host_.notes().read();
    if (!read.error.empty()) return bad(read.error);
    // Accounts that don't exist yet count as empty.
    request["accounts"] = associated(at(read.positions, owner));
    if (const auto problem = ours(request); !problem.empty()) return bad(problem);
    request.erase(PASSED);
    path::Chain chain;
    auto problem = readChain(request, chain);
    // Trying this out takes a private account to move it to. Any will do, and nothing is noted.
    if (problem.empty() && text(request, "operation") == "hide" && chain.savings.empty()) {
        if (host_.makeAccount(false).empty()) return bad("account_not_made");
        problem = readChain(request, chain);
    }
    if (problem.empty()) problem = feeForEach(chain, request);
    if (!problem.empty()) return bad(problem == "check_unanswered" ? "account_read_failed" : problem);
    const auto plan = path::plan(request, request.at("accounts"), chain);
    auto result = plan.error.empty() ? good() : bad(plan.error);
    result["shortBy"] = plan.shortBy;
    result["estimatedFee"] = text(request, "estimatedFee");
    result["feeEach"] = text(request, "feeEach");
    result["transactions"] = std::to_string(plan.steps.size());
    result["proofs"] = std::to_string(plan.proofs());
    // What arrives on a private account: an amount can be named, and a fee may have to stay.
    if (text(request, "operation") == "hide")
        for (const auto& step : plan.steps)
            if (step.method == "transferFunds" && step.name != "fund") result["moves"] = text(step.request, "amount");
    if (const auto much = setAside(plan); !path::isZero(much)) result["setAside"] = much;
    result["fees"] = plan.fees;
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
    if (owner.empty() || !contains(OPERATIONS, operation)) return bad("bad_request");
    const auto agreed = at(request, "agreedFee");
    request.erase("agreedFee");
    const bool giveUp = flag(request, "giveUpLast");
    request.erase("giveUpLast");
    for (const char* ours : {"feeEach", "estimatedFee", "agreedFeeEach", "looseCollateral", "payer", "accounts"}) request.erase(ours);
    request.erase(PASSED);
    request["ownerId"] = owner;

    const auto before = host_.notes().read();
    if (!before.error.empty()) return bad(before.error);
    Action action { owner, at(before.positions, owner) };
    if (!at(action.note, ACTION).empty()) {
        // One step at a time, also for somebody who starts anew: what is out may still arrive.
        const auto out = settle(action);
        const auto state = text(out, "state");
        // Giving up on it is safe: the next one has the same nonce, so only one of them can go through.
        if (state == "working" || ((state == "waiting" || state == "unknown") && !giveUp)) {
            auto refusal = bad(state == "unknown" ? "operation_unresolved" : "operation_running");
            refusal["actionId"] = text(action.data(), "id");
            return refusal;
        }
        if (const auto passed = text(action.data(), PASSED); !passed.empty()) request[PASSED] = passed;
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
    const auto plan = path::plan(request, request.at("accounts"), chain);
    if (!plan.error.empty()) {
        auto result = bad(plan.error);
        result["shortBy"] = plan.shortBy;
        return result;
    }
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
    // Without the note the accounts made for this couldn't be told from others later. For good is
    // who they were: closing forgets the note, and everybody can go on seeing them.
    Names own {owner};
    if (const auto till = text(action.note, path::TILL); !till.empty()) own.push_back(till);
    const auto saved = host_.notes().change([&](notes::Notes::Read& all) {
        all.positions[owner] = action.note;
        if (claims || action.note.contains(PLAIN)) return;
        for (const auto& id : own)
            if (!contains(all.former, id)) all.former.push_back(id);
    });
    if (!saved.empty()) return bad("records_busy");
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
        if (text(at(note.value(), ACTION), "id") == id) return Action {note.key(), note.value()};
    return std::nullopt;
}

std::string Actions::save(const Action& action) const { return host_.notes().save(action.owner, action.note); }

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
    bool included = false;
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
        included = outcome == "applied";
        if (outcome == "pending") return described(action, "waiting");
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
        if (problem.empty() && plan.error.empty() && contains(CLEANING, step) && !contains(names, step)
            && (names.empty() || contains(CLEANING, first))) {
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
    // First what will tell later whether it went through, then the transaction.
    data["sent"] = {{"submissionId", id}, {"before", before}, {"sentAt", std::to_string(host_.now())}};
    if (!save(action).empty()) {
        data.erase("sent");
        return bad("records_busy");
    }
    auto ask = next.request;
    ask["submissionId"] = id;
    if (next.proof) {
        ask["maximumFee"] = next.most;
        ask["answerAtOnce"] = true;
    }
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
    data.erase("sent");
    if (!save(action).empty()) return bad("records_busy");
    auto failure = result;
    if (error == "fee_rose") failure["error"] = "fees_went_up";
    return failure;
}

// The note of a position that is gone isn't needed any more.
void Actions::finish(Action& action)
{
    const auto operation = text(at(action.data(), "request"), "operation");
    const bool gone = operation == "close"
        || (operation == "hide" && text(host_.call("positionAccount", {{"ownerId", action.owner}}), "error") == "not_found");
    if (operation != "claim") action.note.erase(GOAL);
    action.note.erase(ACTION);
    host_.notes().save(action.owner, gone ? Json::object() : action.note);
}

// The module answers others while it waits for the wallet. Who asks for the same step meanwhile is
// told of the one that is being made.
Json Actions::next(const Json& request)
{
    if (busy_) return meanwhile(request);
    const Busy busy(busy_);
    std::string error;
    auto action = find(text(request, "actionId"), error);
    if (!action) return bad(error);
    if (const auto out = settle(*action); !out.is_null()) return out;
    const auto id = text(action->data(), "id");
    if (const auto stopped = text(action->data(), "stopped"); !stopped.empty()) return bad(stopped);
    while (true) {
        const auto step = stepAt(action->data());
        if (step.empty()) {
            auto result = described(*action, "done");
            finish(*action);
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
        checked_.erase(id);
        const auto given = text(request, "submissionId");
        return submit(*action, step, given.empty() ? host_.newId() : given);
    }
}

Json Actions::meanwhile(const Json& request) const
{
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
    return described(*action, stepAt(action->data()).empty() ? "done" : "ready");
}

}  // namespace stablecoin_module::private_actions
