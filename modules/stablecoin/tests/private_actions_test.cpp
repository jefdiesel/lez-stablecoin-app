#include "private_world.h"

#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <unistd.h>

#include "private_actions.h"

// The actions against the small chain, with a wallet that takes its time and can go away.
namespace {

namespace actions = stablecoin_module::private_actions;
namespace notes = stablecoin_module::private_notes;
namespace files = std::filesystem;

struct Bench {
    World world;
    std::string folder;
    int nonce = 0, ids = 0, sends = 0;
    std::int64_t now = 1;
    std::string fee = FEE;
    // A proof that is being made, and what its caller was told of those that ended.
    struct Proof { std::string id; Step step; };
    std::vector<Proof> proofs;
    std::map<std::string, Json> ended;
    std::map<std::string, std::string> receipts;
    Names sent, limits;
    // What the next send answers instead, and whether it goes through all the same.
    Json answer;
    bool arrives = false, allowed = true, behind = false;
    std::function<void()> meanwhile;
    // Right before this call is answered, once.
    std::map<std::string, std::function<void()>> before;
    bool receipts_told = true;
    std::string fails;
    std::set<std::string> made;
    std::unique_ptr<actions::Actions> module;
    bool known = true;
    // Why the clock's code can't be used, if it can't.
    std::string clock;
    // Accounts that the wallet makes again after a restore, and that signed something before.
    Names signed_before;

    Bench()
    {
        std::string name = (files::temp_directory_path() / "private-actions-XXXXXX").string();
        folder = ::mkdtemp(name.data());
        // Made by the module when it needs them.
        for (const char* id : {"till", "coins", "back", "change"}) world.all.erase(id);
        world.privates.clear();
        world.add("savings", true, "1000", "500", {});
        world.add("bought", true, "0", {}, "50");
        restart();
    }
    ~Bench()
    {
        std::error_code ignored;
        files::remove_all(folder, ignored);
    }
    notes::Notes book() const { return notes::Notes(folder, "program", "chain"); }
    Json note() const { return book().read().positions.value(OWNER, Json::object()); }
    // A module that was started again knows nothing but the notes.
    void restart()
    {
        ended.clear();
        actions::Host host;
        host.call = [this](const std::string& method, const Json& request) { return call(method, request); };
        host.accounts = [this]() -> std::optional<actions::Host::Accounts> {
            actions::Host::Accounts found;
            for (const auto& [id, row] : world.all) (in(world.privates, id) ? found.hidden : found.open).insert(id);
            return found;
        };
        host.makeAccount = [this](bool is_public) {
            const std::string id = (is_public ? "public" : "private") + std::to_string(made.size());
            made.insert(id);
            world.add(id, !is_public);
            return id;
        };
        host.spell = [](const std::string& id) { return id; };
        host.notes = [this] { return book(); };
        host.newId = [this] { return "id" + std::to_string(++ids); };
        host.now = [this] { return now; };
        module = std::make_unique<actions::Actions>(std::move(host));
    }
    void arrive(const Step& step, const std::string& id)
    {
        // The step as the small chain knows it. Repaying all takes what is owed then.
        world.apply(step);
        ++nonce;
        receipts["tx-" + id] = "applied";
    }
    void prove()
    {
        const auto proof = proofs.front();
        proofs.erase(proofs.begin());
        arrive(proof.step, proof.id);
        ended[proof.id] = {{"transactionId", "tx-" + proof.id}};
    }
    Json call(const std::string& method, const Json& r)
    {
        const Json ok = {{"status", "ok"}, {"error", ""}};
        const auto with = [&](const Json& more) { Json all = ok; all.update(more); return all; };
        if (method == "submissionState") {
            const auto id = word(r, "submissionId");
            for (const auto& proof : proofs) if (proof.id == id) return with({{"state", "working"}});
            return ended.count(id) ? with({{"state", "ended"}, {"result", ended[id]}}) : Json{{"status", "error"}, {"error", "submission_not_found"}};
        }
        if (meanwhile) std::exchange(meanwhile, nullptr)();
        const auto dry = r.value("dryRun", false);
        if (const auto first = before.find(dry ? "trial" : method); first != before.end()) {
            const auto happens = first->second;
            before.erase(first);
            happens();
        }
        if (!proofs.empty()) return {{"status", "error"}, {"error", "wallet_busy"}};
        if (method == fails) return {{"status", "error"}, {"error", "account_read_failed"}};
        if (method == "syncPrivateAccounts") return ok;
        if (method == "protocolState") return with({{"protocol", {{"programsKnown", known}, {"clockProgramIdHex", "clock"}}}});
        if (method == "clockProgram") {
            LOGOS_ASSERT_EQ(word(r, "programId"), std::string("clock"));
            return clock.empty() ? ok : Json{{"status", "error"}, {"error", clock}};
        }
        if (method == "accountNonces") {
            Json nonces = {{OWNER, std::to_string(nonce - (behind ? 1 : 0))}};
            for (const auto& id : r["accountIds"])
                if (id != OWNER) nonces[id.get<std::string>()] = in(signed_before, id.get<std::string>()) ? "3" : "0";
            return with({{"nonces", nonces}});
        }
        if (method == "positionAccount")
            return world.chain.hasPosition
                ? with({{"position", {{"collateralAmount", world.chain.collateral}, {"normalizedDebtAmount", world.chain.debt}}}})
                : Json{{"status", "error"}, {"error", "not_found"}};
        if (method == "accountFunds") {
            Json rows = Json::array();
            if (!r.contains("accountIds")) rows = world.chain.savings;
            else for (const auto& id : r["accountIds"]) rows.push_back(world.all.at(id.get<std::string>()));
            return with({{"accounts", rows}, {"unreadAccounts", Json::array()}});
        }
        if (method == "positions") {
            Json listed = Json::array();
            if (world.chain.hasPosition)
                listed.push_back({{"ownerId", OWNER}, {"standing", {{"normalizedDebtAmount", world.chain.debt}}}});
            return with({{"positions", listed}});
        }
        if (method == "previewOperation") return with({{"preview", {{"allowed", allowed}, {"violation", allowed ? "" : "undercollateralized"}}}});
        if (method == "transactionStatus" && !receipts_told) return {{"status", "error"}, {"error", "receipt_unavailable"}};
        if (method == "transactionStatus") {
            const auto id = word(r, "transactionId");
            return with({{"transactionStatus", receipts.count(id) ? receipts[id] : "pending"}});
        }
        if (r.value("dryRun", false)) {
            const auto needs = PrivatePath::isZero(PrivatePath::difference(fee, word(world.all.at(word(r, "feePayerId")), "native")));
            return needs ? with({{"setAside", fee}, {"estimatedFee", "3"}}) : Json{{"status", "error"}, {"error", "fee_payer_short"}};
        }
        if (word(r["expected"], "nonce") != std::to_string(nonce)) return {{"status", "error"}, {"error", "nonce_moved"}};
        ++sends;
        const auto id = word(r, "submissionId");
        LOGOS_ASSERT(!id.empty());
        // It is written down before it is sent.
        LOGOS_ASSERT_EQ(word(note()["action"]["sent"], "submissionId"), id);
        const Step step {method, method, r, false, {}};
        sent.push_back(method);
        limits.push_back(word(r, "maximumFee"));
        if (!answer.is_null()) {
            if (arrives) arrive(step, id);
            return std::exchange(answer, Json());
        }
        if (r.value("answerAtOnce", false)) {
            proofs.push_back({id, step});
            return with({{"state", "working"}});
        }
        arrive(step, id);
        return with({{"transactionId", "tx-" + id}});
    }
    Json request(const char* operation, const char* collateral = "0", const char* stablecoins = "0")
    {
        auto asked = ask(operation, collateral, stablecoins);
        asked.erase("feeEach");
        // Closing takes the most it may burn, and no other operation does.
        if (std::string(operation) != "close") asked.erase("maximumBurn");
        else asked.erase("stablecoinAmount");
        return asked;
    }
    Json begin(Json asked)
    {
        const auto shown = module->preview(asked);
        LOGOS_ASSERT_EQ(word(shown, "error"), std::string());
        asked["agreedFee"] = shown;
        return module->start(asked);
    }
    // To the end, as a client without an app would.
    std::string finish(const std::string& id)
    {
        for (int turns = 0; turns < 100; ++turns) {
            const auto now = module->next({{"actionId", id}});
            if (word(now, "status") != "ok") return word(now, "error");
            if (word(now, "state") == "done") return "done";
            if (word(now, "state") == "unknown") return "unknown";
            if (word(now, "state") == "working") prove();
        }
        return "endless";
    }
};

}  // namespace

LOGOS_TEST(an_action_opens_and_closes_through_its_calls_alone)
{
    Bench bench;
    const auto shown = bench.module->preview(bench.request("open", "300", "100"));
    LOGOS_ASSERT_EQ(word(shown, "transactions"), std::string("6"));
    LOGOS_ASSERT_EQ(word(shown, "proofs"), std::string("4"));
    LOGOS_ASSERT(bench.made.empty() && bench.note().empty());
    const auto begun = bench.begin(bench.request("open", "300", "100"));
    LOGOS_ASSERT_EQ(word(begun, "state"), std::string("ready"));
    LOGOS_ASSERT_EQ(bench.sends, 0);
    LOGOS_ASSERT_EQ(bench.finish(word(begun, "actionId")), std::string("done"));
    LOGOS_ASSERT_EQ(bench.sends, 6);
    LOGOS_ASSERT_EQ(bench.world.chain.debt, std::string("100"));
    LOGOS_ASSERT(!bench.note().contains("action") && !bench.note().contains("goal"));
    LOGOS_ASSERT_EQ(word(bench.note(), "coins"), std::string("private0"));
    bench.world.chain.debt = "105";
    const auto closing = bench.begin(bench.request("close", "0", "110"));
    LOGOS_ASSERT_EQ(bench.finish(word(closing, "actionId")), std::string("done"));
    LOGOS_ASSERT(!bench.world.chain.hasPosition);
    for (const auto& [id, row] : bench.world.all)
        if (!in(bench.world.privates, id))
            for (const char* asset : {"native", "collateral", "stablecoin"}) LOGOS_ASSERT(PrivatePath::isZero(word(row, asset)));
    // The note goes, and who they were stays known.
    LOGOS_ASSERT(bench.note().empty());
    LOGOS_ASSERT_EQ(joined(bench.book().read().former), std::string("owner public2"));
    LOGOS_ASSERT_EQ(word(bench.module->next({{"actionId", word(closing, "actionId")}}), "error"), std::string("action_not_found"));
}

// Without this the opening would stop at its mint, after its fees and collateral are on the owner.
LOGOS_TEST(nothing_is_sent_when_the_network_has_another_clock)
{
    Bench bench;
    bench.clock = "clock_not_known";
    auto asked = bench.request("open", "300", "100");
    LOGOS_ASSERT_EQ(word(bench.module->preview(asked), "error"), std::string("clock_not_known"));
    asked["agreedFee"] = {{"transactions", "9"}, {"estimatedFee", "99"}, {"setAside", "999"}};
    LOGOS_ASSERT_EQ(word(bench.module->start(asked), "error"), std::string("clock_not_known"));
    // Without a loan nothing asks the clock.
    LOGOS_ASSERT_EQ(word(bench.module->preview(bench.request("open", "300", "0")), "error"), std::string(""));
}

LOGOS_TEST(nothing_is_sent_when_a_later_step_would_run_a_program_nobody_knows)
{
    Bench bench;
    bench.known = false;
    for (const char* operation : {"open", "hide"}) {
        auto asked = std::string(operation) == "open" ? bench.request("open", "300", "100") : bench.request("hide");
        bench.world.add(OWNER, false, "500", "300", {});
        LOGOS_ASSERT_EQ(word(bench.module->preview(asked), "error"), std::string("program_not_known"));
        asked["agreedFee"] = {{"transactions", "9"}, {"estimatedFee", "99"}, {"setAside", "999"}};
        LOGOS_ASSERT_EQ(word(bench.module->start(asked), "error"), std::string("program_not_known"));
    }
    // The network's own token moves without any program.
    auto asked = bench.request("hide");
    asked["assets"] = {"native"};
    LOGOS_ASSERT_EQ(word(bench.module->preview(asked), "error"), std::string());
    LOGOS_ASSERT_EQ(bench.sends, 0);
}

LOGOS_TEST(moving_to_private_brings_no_fees_into_the_open)
{
    Bench bench;
    // Enough to pay for one of the two transactions.
    bench.world.add(OWNER, false, "12", "300", {});
    auto asked = bench.request("hide");
    asked["assets"] = {"collateral"};
    const auto shown = bench.module->preview(asked);
    LOGOS_ASSERT_EQ(word(shown, "error"), std::string());
    for (const auto& step : shown["steps"]) LOGOS_ASSERT_TRUE(word(step, "name") != "fund");
    LOGOS_ASSERT_EQ(bench.finish(word(bench.begin(asked), "actionId")), std::string("done"));
    LOGOS_ASSERT_EQ(joined(bench.sent), std::string("prepareHolding transferFunds"));
    LOGOS_ASSERT_EQ(word(bench.world.all[OWNER], "native"), std::string("12"));
    LOGOS_ASSERT(PrivatePath::isZero(word(bench.world.all[OWNER], "collateral")));
}

LOGOS_TEST(an_account_to_repay_from_was_never_used_before)
{
    Bench bench;
    LOGOS_ASSERT_EQ(bench.finish(word(bench.begin(bench.request("open", "300", "100")), "actionId")), std::string("done"));
    const auto next = bench.made.size();
    bench.signed_before = {"public" + std::to_string(next), "public" + std::to_string(next + 1)};
    const auto begun = bench.begin(bench.request("repay", "0", "40"));
    LOGOS_ASSERT_EQ(word(bench.note(), "till"), "public" + std::to_string(next + 2));
    LOGOS_ASSERT_EQ(bench.finish(word(begun, "actionId")), std::string("done"));
}

LOGOS_TEST(an_account_that_signed_before_opens_no_private_position)
{
    Bench bench;
    bench.nonce = 2;
    auto asked = bench.request("open", "300");
    asked["agreedFee"] = {{"transactions", "9"}, {"estimatedFee", "99"}, {"setAside", "999"}};
    LOGOS_ASSERT_EQ(word(bench.module->start(asked), "error"), std::string("owner_used"));
    LOGOS_ASSERT_EQ(bench.sends, 0);
    LOGOS_ASSERT(bench.book().read().positions.empty());
}

LOGOS_TEST(while_a_proof_is_made_nobody_starts_a_second_one)
{
    Bench bench;
    const auto id = word(bench.begin(bench.request("open", "300")), "actionId");
    const auto first = bench.module->next({{"actionId", id}});
    LOGOS_ASSERT_EQ(word(first, "state"), std::string("working"));
    LOGOS_ASSERT_EQ(word(first, "step"), std::string("fund"));
    for (const auto& answer : {bench.module->next({{"actionId", id}}), bench.module->state({{"actionId", id}})}) {
        LOGOS_ASSERT_EQ(word(answer, "state"), std::string("working"));
        LOGOS_ASSERT_EQ(word(answer, "submissionId"), word(first, "submissionId"));
    }
    auto other = bench.request("open", "200");
    other["agreedFee"] = {{"transactions", "9"}, {"estimatedFee", "99"}, {"setAside", "999"}};
    LOGOS_ASSERT_EQ(word(bench.module->start(other), "error"), std::string("operation_running"));
    LOGOS_ASSERT_EQ(bench.sends, 1);
    // Somebody asks while this call waits for the wallet.
    bench.prove();
    Json meanwhile;
    bench.meanwhile = [&] { meanwhile = bench.module->next({{"actionId", id}}); };
    LOGOS_ASSERT_EQ(word(bench.module->next({{"actionId", id}, {"step", "elsewhere"}}), "error"), std::string("position_changed"));
    LOGOS_ASSERT_EQ(bench.sends, 1);
    LOGOS_ASSERT_EQ(word(meanwhile, "state"), std::string("working"));
    bench.meanwhile = [&] { meanwhile = bench.module->next({{"actionId", id}}); };
    bench.module->next({{"actionId", id}});
    LOGOS_ASSERT_EQ(word(meanwhile, "state"), std::string("working"));
    LOGOS_ASSERT_EQ(bench.sends, 2);
    // Busy with a preview isn't busy with this.
    bench.meanwhile = [&] { meanwhile = bench.module->next({{"actionId", id}}); };
    bench.module->preview(bench.request("deposit", "1"));
    LOGOS_ASSERT_EQ(word(meanwhile, "error"), std::string("operation_running"));
    LOGOS_ASSERT_EQ(bench.sends, 2);
}

// The module is started again while a step is out. What it finds out it gets from the chain.
LOGOS_TEST(a_restart_sends_nothing_twice)
{
    for (const bool arrived : {true, false}) {
        Bench bench;
        const auto id = word(bench.begin(bench.request("open", "300")), "actionId");
        bench.module->next({{"actionId", id}});
        const auto proof = bench.proofs.front();
        bench.proofs.clear();
        if (arrived) bench.arrive(proof.step, proof.id);
        bench.restart();
        LOGOS_ASSERT_EQ(word(bench.module->state({{"actionId", id}}), "state"), std::string(arrived ? "ready" : "unknown"));
        LOGOS_ASSERT_EQ(bench.finish(id), std::string(arrived ? "done" : "unknown"));
        LOGOS_ASSERT_EQ(bench.sends, arrived ? 4 : 1);
        if (arrived) continue;
        auto asked = bench.request("open", "300");
        asked["agreedFee"] = bench.module->preview(asked);
        LOGOS_ASSERT_EQ(word(bench.module->start(asked), "error"), std::string("operation_unresolved"));
        // The person gives up on it. The first one can still arrive, and then the second can't.
        asked["giveUpLast"] = true;
        const auto second = bench.module->start(asked);
        LOGOS_ASSERT_EQ(bench.finish(word(second, "actionId")), std::string("done"));
        LOGOS_ASSERT_EQ(bench.world.chain.collateral, std::string("300"));
    }
}

// The person gave up on one that then goes through after all, at any moment before the next is sent.
// The next would add the same amount again: it isn't sent.
LOGOS_TEST(one_that_was_given_up_and_goes_through_late_is_not_followed_by_another)
{
    // While the start reads the chain, when the step reads the nonce, and during the trial before the proof.
    for (const std::string moment : {"positionAccount", "trial", "accountNonces", "last"})
    for (const char* operation : {"deposit", "withdraw"}) {
        Bench bench;
        LOGOS_ASSERT_EQ(bench.finish(word(bench.begin(bench.request("open", "300")), "actionId")), std::string("done"));
        // The second withdrawal is one transaction, and a second one of it looks just like the first.
        LOGOS_ASSERT_EQ(bench.finish(word(bench.begin(bench.request("withdraw", "20")), "actionId")), std::string("done"));
        const auto id = word(bench.begin(bench.request(operation, "100")), "actionId");
        bench.module->next({{"actionId", id}});
        const auto proof = bench.proofs.front();
        bench.proofs.clear();
        bench.restart();
        const auto sends = bench.sends;
        LOGOS_ASSERT_EQ(word(bench.module->next({{"actionId", id}}), "state"), std::string("unknown"));
        auto asked = bench.request(operation, "100");
        asked["agreedFee"] = bench.module->preview(asked);
        asked["giveUpLast"] = true;
        const auto lands = [&] { bench.arrive(proof.step, proof.id); };
        if (moment == "positionAccount" || moment == "trial") bench.before[moment] = lands;
        const auto second = bench.module->start(asked);
        std::string error = word(second, "error");
        if (error.empty()) {
            if (moment == "accountNonces") bench.before[moment] = lands;
            if (moment == "last") bench.before[proof.step.method] = lands;
            error = bench.finish(word(second, "actionId"));
        }
        LOGOS_ASSERT(bench.before.empty());
        // Money that is already there for the next step changes what is next, and that is refused as well.
        if (std::string(operation) == "withdraw" || error != "position_changed")
            LOGOS_ASSERT_EQ(moment + " " + operation + " " + error, moment + " " + operation + " earlier_went_first");
        LOGOS_ASSERT_EQ(bench.sends, sends);
        // It stays so until the person begins anew, and then from what the chain shows.
        LOGOS_ASSERT_TRUE(bench.finish(word(second, "actionId")) != "done");
        LOGOS_ASSERT_EQ(bench.sends, sends);
        if (std::string(operation) == "withdraw") LOGOS_ASSERT_EQ(bench.world.chain.collateral, std::string("180"));
    }
}

// It doesn't arrive, and the one in its place has its nonce.
LOGOS_TEST(one_that_was_given_up_and_never_arrives_is_replaced)
{
    Bench bench;
    LOGOS_ASSERT_EQ(bench.finish(word(bench.begin(bench.request("open", "300")), "actionId")), std::string("done"));
    const auto id = word(bench.begin(bench.request("deposit", "100")), "actionId");
    bench.module->next({{"actionId", id}});
    bench.proofs.clear();
    bench.restart();
    auto asked = bench.request("deposit", "100");
    asked["agreedFee"] = bench.module->preview(asked);
    asked["giveUpLast"] = true;
    LOGOS_ASSERT_EQ(bench.finish(word(bench.module->start(asked), "actionId")), std::string("done"));
    LOGOS_ASSERT_EQ(bench.world.chain.collateral, std::string("400"));
}

// The nonce says that the last one's place is taken, and no receipt says by what.
LOGOS_TEST(an_end_that_nobody_saw_is_not_called_done)
{
    for (const bool arrived : {true, false}) {
        Bench bench;
        LOGOS_ASSERT_EQ(bench.finish(word(bench.begin(bench.request("open", "300")), "actionId")), std::string("done"));
        bench.receipts_told = false;
        const auto id = word(bench.begin(bench.request("deposit", "100")), "actionId");
        std::string state;
        for (int turns = 0; turns < 20 && state != "unsure"; ++turns) {
            const auto now = bench.module->next({{"actionId", id}});
            state = word(now, "state");
            LOGOS_ASSERT_TRUE(state != "done");
            if (bench.proofs.empty()) continue;
            const auto step = bench.proofs.front().step;
            if (arrived || step.name != "depositCollateral") bench.prove();
        }
        LOGOS_ASSERT_EQ(state, std::string("unsure"));
        LOGOS_ASSERT(!bench.note().contains("action"));
    }
}

// The last step of a closing failed, and nobody saw it. The position is still there, and so is the note.
LOGOS_TEST(a_closing_that_nobody_saw_end_is_done_when_the_position_is_gone)
{
    for (const bool closed : {true, false}) {
        Bench bench;
        LOGOS_ASSERT_EQ(bench.finish(word(bench.begin(bench.request("open", "300", "100")), "actionId")), std::string("done"));
        bench.receipts_told = false;
        const auto id = word(bench.begin(bench.request("close", "0", "110")), "actionId");
        std::string state;
        for (int turns = 0; turns < 40 && (state.empty() || state == "working" || state == "waiting"); ++turns) {
            state = word(bench.module->next({{"actionId", id}}), "state");
            if (!bench.proofs.empty()) bench.prove();
            // The chain as it is when that one failed.
            const auto action = bench.note().value("action", Json::object());
            if (!closed && action.contains("sent") && action["current"] == Json(action["steps"].size() - 1))
                bench.world.chain.hasPosition = true;
        }
        LOGOS_ASSERT_EQ(state, std::string(closed ? "done" : "unsure"));
        LOGOS_ASSERT_EQ(bench.note().empty(), closed);
        if (!closed) LOGOS_ASSERT_EQ(word(bench.note(), "goal"), std::string("close"));
    }
}

// The network or the notes don't answer about the last one. Then nothing is begun beside it.
LOGOS_TEST(nothing_is_begun_while_nobody_can_say_what_the_last_one_came_to)
{
    for (const bool gives_up : {false, true}) {
        Bench bench;
        const auto id = word(bench.begin(bench.request("open", "300")), "actionId");
        bench.module->next({{"actionId", id}});
        bench.proofs.clear();
        bench.restart();
        auto asked = bench.request("open", "300");
        asked["agreedFee"] = bench.module->preview(asked);
        if (gives_up) asked["giveUpLast"] = true;
        const auto kept = bench.note();
        bench.fails = "syncPrivateAccounts";
        LOGOS_ASSERT_EQ(word(bench.module->start(asked), "error"), std::string("check_unanswered"));
        LOGOS_ASSERT_EQ(bench.note(), kept);
        LOGOS_ASSERT_EQ(bench.sends, 1);
    }
}

// Another process went on with the same action meanwhile. What it wrote down about its transaction stays.
LOGOS_TEST(a_second_process_does_not_overwrite_what_the_first_one_sent)
{
    Bench bench;
    const auto id = word(bench.begin(bench.request("open", "300")), "actionId");
    bench.before["accountNonces"] = [&] {
        auto note = bench.note();
        note["action"]["sent"] = {{"submissionId", "elsewhere"}, {"before", "0"}, {"sentAt", "1"}};
        LOGOS_ASSERT_EQ(bench.book().save(OWNER, note), std::string());
    };
    LOGOS_ASSERT_EQ(word(bench.module->next({{"actionId", id}}), "error"), std::string("records_busy"));
    LOGOS_ASSERT_EQ(bench.sends, 0);
    LOGOS_ASSERT_EQ(word(bench.note()["action"]["sent"], "submissionId"), std::string("elsewhere"));
}

LOGOS_TEST(an_amount_that_cannot_be_read_is_refused_and_not_taken_for_none)
{
    Bench bench;
    for (const Json& wrong : {Json("1.5"), Json("1e6"), Json("-1"), Json(" 5"), Json("five"), Json(1.5), Json(-5), Json(true), Json::array(),
                              Json("340282366920938463463374607431768211456")}) {
        auto asked = bench.request("open", "300");
        asked["stablecoinAmount"] = wrong;
        LOGOS_ASSERT_EQ(word(bench.module->preview(asked), "error"), std::string("bad_request"));
        LOGOS_ASSERT_EQ(word(bench.module->start(asked), "error"), std::string("bad_request"));
    }
    auto asked = bench.request("open", "0300");
    asked["stablecoinAmount"] = 100;
    LOGOS_ASSERT_EQ(bench.finish(word(bench.begin(asked), "actionId")), std::string("done"));
    LOGOS_ASSERT_EQ(bench.world.chain.debt, std::string("100"));
}

// Another transaction of the same account went first. The node goes on calling this one pending.
LOGOS_TEST(one_whose_place_is_taken_is_not_waited_for)
{
    for (const bool anew : {true, false}) {
        Bench bench;
        const auto id = word(bench.begin(bench.request("open", "300")), "actionId");
        bench.module->next({{"actionId", id}});
        const auto proof = bench.proofs.front();
        bench.proofs.clear();
        bench.ended[proof.id] = {{"transactionId", "tx-late"}};
        auto asked = bench.request("open", "300");
        asked["agreedFee"] = bench.module->preview(asked);
        const auto refusal = bench.module->start(asked);
        LOGOS_ASSERT_EQ(word(refusal, "error"), std::string("operation_running"));
        LOGOS_ASSERT_EQ(word(refusal, "transactionId"), std::string("tx-late"));
        // The earlier one did the same step.
        bench.arrive(proof.step, "earlier");
        LOGOS_ASSERT_EQ(word(bench.module->next({{"actionId", id}}), "state"), std::string("waiting"));
        LOGOS_ASSERT_EQ(bench.sends, 1);
        if (anew) {
            asked["agreedFee"] = bench.module->preview(asked);
            // A node that is behind isn't believed.
            bench.behind = true;
            LOGOS_ASSERT_EQ(word(bench.module->start(asked), "status"), std::string("error"));
            bench.behind = false;
            LOGOS_ASSERT_EQ(bench.finish(word(bench.module->start(asked), "actionId")), std::string("done"));
        } else {
            bench.now += 180000;
            LOGOS_ASSERT_EQ(bench.finish(id), std::string("done"));
        }
        LOGOS_ASSERT_EQ(bench.sends, 4);
        LOGOS_ASSERT_EQ(bench.world.chain.collateral, std::string("300"));
    }
}

// Hiding would move all of it, and the others would go on as if nothing had been said.
LOGOS_TEST(an_amount_that_would_be_ignored_is_refused)
{
    Bench bench;
    for (const auto& [operation, key] : std::map<std::string, std::string> {{"hide", "collateralAmount"}, {"deposit", "stablecoinAmount"},
             {"withdraw", "stablecoinAmount"}, {"mint", "collateralAmount"}, {"repay", "nativeAmount"}, {"close", "collateralAmount"}, {"open", "maximumBurn"}}) {
        Json asked = {{"operation", operation}, {"ownerId", OWNER}, {key, "1"}};
        LOGOS_ASSERT_EQ(word(bench.module->preview(asked), "error"), std::string("bad_request"));
        LOGOS_ASSERT_EQ(word(bench.module->start(asked), "error"), std::string("bad_request"));
        asked[key] = "0";
        LOGOS_ASSERT_TRUE(word(bench.module->preview(asked), "error") != "bad_request");
    }
    LOGOS_ASSERT_EQ(bench.sends, 0);
}

LOGOS_TEST(a_lost_answer_is_not_a_refusal_and_a_refusal_is_not_lost)
{
    Bench bench;
    const auto id = word(bench.begin(bench.request("open", "300")), "actionId");
    bench.module->next({{"actionId", id}});
    bench.prove();
    // `keep` is public and answers itself. Its answer is lost, and it went through.
    bench.answer = Json::object();
    bench.arrives = true;
    LOGOS_ASSERT_EQ(word(bench.module->next({{"actionId", id}}), "state"), std::string("unknown"));
    const auto sends = bench.sends;
    // The next one is refused before its proof, and can be asked for again.
    bench.arrives = false;
    bench.answer = {{"status", "error"}, {"error", "fee_rose"}};
    LOGOS_ASSERT_EQ(word(bench.module->next({{"actionId", id}}), "error"), std::string("fees_went_up"));
    LOGOS_ASSERT_EQ(bench.sends, sends + 1);
    LOGOS_ASSERT_EQ(bench.finish(id), std::string("done"));
    LOGOS_ASSERT_EQ(joined(bench.sent), std::string("transferFunds prepareHolding transferFunds transferFunds openPosition"));
}

LOGOS_TEST(nobody_pays_more_than_was_agreed)
{
    Bench bench;
    auto asked = bench.request("open", "300");
    LOGOS_ASSERT_EQ(word(bench.module->start(asked), "error"), std::string("fee_rose"));
    asked["agreedFee"] = bench.module->preview(asked);
    bench.fee = "13";
    LOGOS_ASSERT_EQ(word(bench.module->start(asked), "error"), std::string("fee_rose"));
    LOGOS_ASSERT(!bench.note().contains("action"));
    for (const char* fee : {"0", "1000000000000000000000000000000"}) {
        bench.fee = fee;
        bench.world.add("savings", true, "100000000000000000000000000000000", "500", {});
        LOGOS_ASSERT_EQ(word(bench.module->preview(asked), "error"), std::string("private_estimate_failed"));
    }
    LOGOS_ASSERT_EQ(bench.sends, 0);
}

// What the page calls the most is the sum of what each transaction may take, also when the price
// rose by less than a quarter between the two.
LOGOS_TEST(the_most_that_is_shown_is_the_limit_of_all_steps_together)
{
    Bench bench;
    for (const auto& asked : {bench.request("open", "300", "100"), bench.request("close", "0", "110")}) {
        bench.fee = FEE;
        bench.limits.clear();
        auto request = asked;
        const auto shown = bench.module->preview(request);
        LOGOS_ASSERT(!PrivatePath::isZero(PrivatePath::difference(word(shown, "most"), word(shown, "fees"))));
        request["agreedFee"] = shown;
        bench.fee = "12";
        LOGOS_ASSERT_EQ(bench.finish(word(bench.module->start(request), "actionId")), std::string("done"));
        LOGOS_ASSERT_EQ(std::to_string(bench.limits.size()), word(shown, "transactions"));
        std::string all = "0";
        for (const auto& limit : bench.limits) {
            LOGOS_ASSERT(!PrivatePath::isZero(limit));
            all = PrivatePath::sum(all, limit);
        }
        LOGOS_ASSERT_EQ(all, word(shown, "most"));
    }
}

LOGOS_TEST(money_goes_back_only_to_private_accounts_of_this_wallet)
{
    Bench bench;
    LOGOS_ASSERT_EQ(bench.finish(word(bench.begin(bench.request("open", "300")), "actionId")), std::string("done"));
    for (const char* id : {"stranger", "owner"}) {
        auto note = bench.note();
        note["back"] = id;
        LOGOS_ASSERT_EQ(bench.book().save(OWNER, note), std::string());
        LOGOS_ASSERT_EQ(word(bench.module->preview(bench.request("withdraw", "10")), "error"), std::string("account_not_in_wallet"));
        LOGOS_ASSERT_EQ(word(bench.module->start(bench.request("withdraw", "10")), "error"), std::string("account_not_in_wallet"));
    }
    auto asked = bench.request("open", "1");
    asked["ownerId"] = "stranger";
    LOGOS_ASSERT_EQ(word(bench.module->preview(asked), "error"), std::string("account_not_in_wallet"));
}

LOGOS_TEST(what_the_program_refused_is_not_tried_again_by_itself)
{
    Bench bench;
    const auto id = word(bench.begin(bench.request("open", "300")), "actionId");
    bench.module->next({{"actionId", id}});
    const auto sent = bench.proofs.front().id;
    bench.proofs.clear();
    ++bench.nonce;
    bench.ended[sent] = {{"transactionId", "tx-" + sent}};
    bench.receipts["tx-" + sent] = "reverted";
    for (int turn = 0; turn < 3; ++turn)
        LOGOS_ASSERT_EQ(word(bench.module->next({{"actionId", id}}), "error"), std::string("transaction_reverted"));
    LOGOS_ASSERT_EQ(bench.sends, 1);
    LOGOS_ASSERT_EQ(bench.finish(word(bench.begin(bench.request("open", "300")), "actionId")), std::string("done"));
}

LOGOS_TEST(a_node_that_is_behind_is_asked_again_and_limits_are_looked_at_before_a_mint)
{
    Bench bench;
    const auto id = word(bench.begin(bench.request("open", "300", "100")), "actionId");
    bench.module->next({{"actionId", id}});
    bench.prove();
    bench.behind = true;
    auto late = bench.module->next({{"actionId", id}});
    LOGOS_ASSERT_EQ(word(late, "error"), std::string("check_unanswered"));
    LOGOS_ASSERT_EQ(late.value("askAgain", false), true);
    LOGOS_ASSERT_EQ(bench.sends, 1);
    bench.behind = false;
    bench.allowed = false;
    LOGOS_ASSERT_EQ(bench.finish(id), std::string("undercollateralized"));
    LOGOS_ASSERT(bench.world.chain.hasPosition);
    LOGOS_ASSERT_EQ(bench.world.chain.debt, std::string("0"));
    bench.allowed = true;
    LOGOS_ASSERT_EQ(bench.finish(id), std::string("done"));
}

LOGOS_TEST(a_claim_gets_its_fee_and_leaves_the_note_as_it_was)
{
    Bench bench;
    LOGOS_ASSERT_EQ(bench.finish(word(bench.begin(bench.request("open", "300", "100")), "actionId")), std::string("done"));
    bench.world.add(OWNER, false, "0", "0", {});
    const auto before = bench.note();
    const auto shown = bench.module->preview(bench.request("claim"));
    LOGOS_ASSERT_EQ(word(shown, "setAside"), FEE);
    LOGOS_ASSERT_EQ(bench.finish(word(bench.begin(bench.request("claim")), "actionId")), std::string("done"));
    LOGOS_ASSERT_EQ(word(bench.world.all[OWNER], "native"), FEE);
    LOGOS_ASSERT_EQ(bench.note(), before);
}

LOGOS_TEST(accounts_are_told_for_the_owners_asked_about_and_no_others)
{
    Bench bench;
    LOGOS_ASSERT_EQ(bench.finish(word(bench.begin(bench.request("open", "300", "100")), "actionId")), std::string("done"));
    LOGOS_ASSERT_EQ(word(bench.module->accounts(Json::object()), "error"), std::string("bad_request"));
    const auto asked = bench.module->accounts({{"ownerIds", {OWNER, "savings"}}});
    LOGOS_ASSERT_EQ(asked["positions"].size(), 1u);
    LOGOS_ASSERT_EQ(word(asked["positions"][OWNER], "coins"), std::string("private0"));
    LOGOS_ASSERT_EQ(bench.book().save("elsewhere", {{"back", "x"}}), std::string());
    LOGOS_ASSERT(bench.module->accounts({{"ownerIds", {"elsewhere"}}})["positions"].empty());
}

// Closed in the middle, and gone on with from the note and the chain.
LOGOS_TEST(what_was_begun_is_shown_gone_on_with_or_brought_back)
{
    for (const bool goes_on : {true, false}) {
        Bench bench;
        const auto id = word(bench.begin(bench.request("open", "300", "100")), "actionId");
        for (int step = 0; step < 3; ++step) {
            bench.module->next({{"actionId", id}});
            if (!bench.proofs.empty()) bench.prove();
        }
        bench.restart();
        const auto seen = bench.module->overview(Json::object());
        LOGOS_ASSERT_EQ(seen["unfinished"].size(), 1u);
        LOGOS_ASSERT_EQ(word(seen["unfinished"][0], "operation"), std::string("open"));
        LOGOS_ASSERT_EQ(seen["unfinished"][0]["hasPosition"], Json(false));
        LOGOS_ASSERT_EQ(seen["reserved"], Json::array({OWNER}));
        LOGOS_ASSERT(seen["exposed"].empty());
        Json asked = {{"ownerId", OWNER}};
        const auto call = [&] { return goes_on ? bench.module->resume(asked) : bench.module->giveBack(asked); };
        const auto shown = call();
        LOGOS_ASSERT_EQ(word(shown, "error"), std::string());
        LOGOS_ASSERT(!shown.contains("actionId"));
        asked["agreedFee"] = shown;
        LOGOS_ASSERT_EQ(bench.finish(word(call(), "actionId")), std::string("done"));
        LOGOS_ASSERT_EQ(bench.world.chain.hasPosition, goes_on);
        LOGOS_ASSERT_EQ(bench.world.chain.debt, std::string(goes_on ? "100" : ""));
        LOGOS_ASSERT(bench.module->overview(Json::object())["unfinished"].empty());
        LOGOS_ASSERT_EQ(word(bench.module->resume({{"ownerId", OWNER}}), "error"), std::string("nothing_begun"));
        if (!goes_on)
            for (const auto& [name, row] : bench.world.all)
                if (!in(bench.world.privates, name)) LOGOS_ASSERT(PrivatePath::isZero(word(row, "native")) && PrivatePath::isZero(word(row, "collateral")));
    }
}

LOGOS_TEST(what_was_begun_can_be_dismissed_when_nothing_is_out)
{
    Bench bench;
    const auto id = word(bench.begin(bench.request("open", "300", "100")), "actionId");
    bench.module->next({{"actionId", id}});
    LOGOS_ASSERT_EQ(word(bench.module->dismiss({{"ownerId", OWNER}}), "error"), std::string("operation_running"));
    bench.prove();
    LOGOS_ASSERT_EQ(word(bench.module->dismiss({{"ownerId", OWNER}}), "status"), std::string("ok"));
    LOGOS_ASSERT_EQ(word(bench.note(), "coins"), std::string("private0"));
    LOGOS_ASSERT_EQ(word(bench.module->next({{"actionId", id}}), "error"), std::string("action_not_found"));
}

LOGOS_TEST(a_deposit_is_never_gone_on_with_from_the_chain)
{
    Bench bench;
    LOGOS_ASSERT_EQ(bench.finish(word(bench.begin(bench.request("open", "300")), "actionId")), std::string("done"));
    bench.begin(bench.request("deposit", "50"));
    LOGOS_ASSERT_EQ(word(bench.note(), "goal"), std::string("deposit"));
    LOGOS_ASSERT_EQ(word(bench.module->resume({{"ownerId", OWNER}}), "error"), std::string("nothing_begun"));
}

LOGOS_TEST(public_use_is_told_apart_as_private_perhaps_fine_or_unknown)
{
    Bench bench;
    bench.world.add("payer", false, "900", {}, {});
    bench.world.add("emptied", false, "5", "0", {});
    const auto use = [&](const std::string& payer, bool restored = false) {
        return bench.module->checkPublicUse({{"operation", "deposit"}, {"feePayerId", payer}, {"restored", restored}});
    };
    LOGOS_ASSERT_EQ(word(use("payer"), "use"), std::string("fine"));
    LOGOS_ASSERT_EQ(word(use("payer", true), "use"), std::string("may_be_private"));
    LOGOS_ASSERT_EQ(word(use("emptied"), "use"), std::string("may_be_private"));
    LOGOS_ASSERT_EQ(use("emptied")["accounts"], Json::array({"emptied"}));
    LOGOS_ASSERT_EQ(word(bench.module->agreePublicUse({{"accountIds", Json::array({"emptied", "stranger"})}}), "status"), std::string("ok"));
    LOGOS_ASSERT_EQ(word(use("emptied", true), "use"), std::string("fine"));
    LOGOS_ASSERT_EQ(joined(bench.book().read().opened), std::string("emptied"));

    LOGOS_ASSERT_EQ(bench.finish(word(bench.begin(bench.request("open", "300")), "actionId")), std::string("done"));
    LOGOS_ASSERT_EQ(word(use(OWNER), "reason"), std::string("fee_payer_private"));
    const auto opening = bench.module->checkPublicUse({{"operation", "open"}, {"ownerId", OWNER}});
    LOGOS_ASSERT_EQ(word(opening, "reason"), std::string("opening_is_private"));
    // Notes that can't be read say nothing.
    { std::ofstream(bench.book().path(), std::ios::trunc) << "{\"version\":99}"; }
    LOGOS_ASSERT_EQ(word(use("payer"), "use"), std::string("unknown"));
    { std::ofstream(bench.book().path(), std::ios::trunc) << "half a fi"; }
    LOGOS_ASSERT_EQ(word(use("payer"), "use"), std::string("may_be_private"));
}

// One private account with enough for a fee isn't always enough for all of them. The next one gives
// the rest, and nothing if the first part is enough by then.
LOGOS_TEST(two_private_accounts_give_the_fees_together)
{
    for (const bool helped : {false, true}) {
        Bench bench;
        bench.world.costs = {{"fund", "3"}, {"keep", "1"}, {"supply", "3"}, {"open", "1"}};
        bench.world.add("savings", true, "20", "500", {});
        bench.world.add("second", true, "20");
        // The bench knows a step by its method only.
        bench.world.costs["prepareHolding"] = bench.world.costs["openPosition"] = "1";
        const auto shown = bench.module->preview(bench.request("open", "300"));
        LOGOS_ASSERT_EQ(word(shown, "transactions"), std::string("5"));
        LOGOS_ASSERT_EQ(word(shown, "setAside"), std::string("16"));
        const auto id = word(bench.begin(bench.request("open", "300")), "actionId");
        bench.module->next({{"actionId", id}});
        bench.prove();
        if (helped) bench.world.move(OWNER, "native", "10", true), bench.world.refresh();
        LOGOS_ASSERT_EQ(bench.finish(id), std::string("done"));
        LOGOS_ASSERT_EQ(bench.sends, helped ? 4 : 5);
        LOGOS_ASSERT_EQ(bench.world.chain.collateral, std::string("300"));
        LOGOS_ASSERT_EQ(word(bench.world.all["second"], "native"), std::string(helped ? "20" : "11"));
    }
}
