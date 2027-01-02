#include "stablecoin_module_impl.h"
#include "logos_sdk.h"
#include <logos_test.h>
#include <algorithm>
#include <cstdlib>
#include <optional>
#include <utility>

namespace {
using json = nlohmann::json;
const std::string PROGRAM(64, '1');
const std::string OWNER(64, '2');
const std::string TOKEN(64, '3');
const std::string COLLATERAL(64, '4');
const std::string PAYER(64, '5');
const std::string ORACLE(64, '6');
const std::string TX(64, 'a');
class ScopedEnvironment {
public:
    ScopedEnvironment(std::string name, const char* value) : name_(std::move(name)) {
        if (const char* previous = std::getenv(name_.c_str()); previous != nullptr) {
            previous_ = previous;
        }
        if (value == nullptr) {
            unsetenv(name_.c_str());
        } else {
            setenv(name_.c_str(), value, 1);
        }
    }

    ~ScopedEnvironment() {
        if (previous_.has_value()) {
            setenv(name_.c_str(), previous_->c_str(), 1);
        } else {
            unsetenv(name_.c_str());
        }
    }

    ScopedEnvironment(const ScopedEnvironment&) = delete;
    ScopedEnvironment& operator=(const ScopedEnvironment&) = delete;

private:
    std::string name_;
    std::optional<std::string> previous_;
};

struct Fixture {
    ScopedEnvironment program{"STABLECOIN_PROGRAM_ID", PROGRAM.c_str()};
    ScopedEnvironment binary{"STABLECOIN_PROGRAM_BIN", nullptr};
    ScopedEnvironment twap{"TWAP_ORACLE_PROGRAM_ID", nullptr};
    LogosModules modules;
    StablecoinModuleImpl module;

    Fixture() {
        module._logosCoreSetLogosModulesPtr_(&modules);
        modules.lez_core.inventory = json::array({
            {{"account_id", PAYER}, {"is_public", true}},
            {{"account_id", OWNER}, {"is_public", true}},
            {{"account_id", PROGRAM}, {"is_public", true}},
        });
        modules.lez_core.reply = json{{"success", true}, {"tx_hash", TX}}.dump();
    }
    void state(const std::string& account, const std::string& program, const std::string& data) {
        modules.lez_core.accounts[account] =
            json{{"nonce", "1"}, {"actor_states", json::array({{{"program", program}, {"data", data}}})}}
                .dump();
    }
    std::string seedEngine() {
        const auto info = module.programInfo();
        const std::string engine = info.at("engineIdHex");
        const std::string stable = info.at("stablecoinDefinitionIdHex");
        const std::string producer(64, '7');
        const std::string zero(32, '0');
        const std::string one = "01000000000000000000000000000000";
        const std::string ms = "0100000000000000";
        const std::string ray = "000000e83c80d09f3c2e3b0300000000";
        // StablecoinState::Engine, parameters, fee accumulator, redemption state and no pending reply.
        const auto parameters = OWNER + OWNER + TOKEN + stable + COLLATERAL + ORACLE + producer + ray +
                                zero + zero + ray + ms + ms + "00" + one + one;
        state(engine, PROGRAM, "00" + parameters + ray + ms + zero + ray + ray + zero + ms + "00");
        return engine;
    }
    LogosMap position() { return {{"ownerId", OWNER}, {"feePayerId", PAYER}}; }
};
}  // namespace

LOGOS_TEST(discover_and_read_a_position_on_an_account_with_another_actor) {
    Fixture f;
    const auto info = f.module.programInfo();
    LOGOS_ASSERT_EQ(info.at("status"), json("ok"));
    LOGOS_ASSERT(info.at("engineIdHex") != info.at("stablecoinDefinitionIdHex"));
    LOGOS_ASSERT(f.modules.lez_core.reads.empty());
    f.state(OWNER, TOKEN, "01");
    const auto absent = f.module.positionAccount(f.position());
    LOGOS_ASSERT_EQ(absent.at("error"), json("not_found"));
    LOGOS_ASSERT_EQ(absent.at("position").at("positionIdHex"), json(OWNER));
    // Position tag, token program, collateral definition, collateral, debt, pending burn.
    f.state(OWNER, PROGRAM,
            "01" + TOKEN + COLLATERAL + "01000000000000000000000000000000" + std::string(34, '0'));
    auto mixed = json::parse(f.modules.lez_core.accounts.at(OWNER));
    mixed.at("actor_states")
        .insert(mixed.at("actor_states").begin(), json{{"program", TOKEN}, {"data", "01"}});
    f.modules.lez_core.accounts[OWNER] = mixed.dump();
    const auto found = f.module.positionAccount(f.position());
    LOGOS_ASSERT_EQ(found.at("position").at("collateralAmount"), json("1"));
    LOGOS_ASSERT_EQ(f.module.closePosition(f.position()).at("error"), json("position_has_collateral"));
    LOGOS_ASSERT(f.modules.lez_core.submissions.empty());
}

LOGOS_TEST(close_signs_the_owner_and_keeps_the_fee_payer_separate) {
    Fixture f;
    f.state(OWNER, PROGRAM, "01" + TOKEN + COLLATERAL + std::string(66, '0'));
    auto request = f.position();
    request["positionNonce"] = "1";
    LOGOS_ASSERT_EQ(f.module.closePosition(request).at("error"), json("bad_request"));
    LOGOS_ASSERT(f.modules.lez_core.submissions.empty());
    request.erase("positionNonce");
    LOGOS_ASSERT_EQ(f.module.closePosition(request).at("transactionId"), json(TX));
    const auto& sent = f.modules.lez_core.submissions.at(0);
    LOGOS_ASSERT_EQ(sent.root, 0u);
    LOGOS_ASSERT_EQ(sent.payer, PAYER);
    LOGOS_ASSERT(sent.accounts == std::vector<std::string>{OWNER});
    LOGOS_ASSERT(sent.programs == std::vector<std::string>{PROGRAM});
    LOGOS_ASSERT(sent.grants == std::vector<bool>{true});
    LOGOS_ASSERT(sent.message == std::vector<std::uint8_t>{9});
    f.modules.lez_core.reply = R"({"success":false})";
    LOGOS_ASSERT_EQ(f.module.closePosition(request).at("error"), json("wallet_submission_failed"));
}

LOGOS_TEST(an_embedded_wallet_never_retries_against_an_unrelated_configured_network) {
    Fixture f;
    ScopedEnvironment endpoint("STABLECOIN_SEQUENCER_RPC_URL", nullptr);
    auto& wallet = f.modules.lez_core;
    wallet.accounts[OWNER] = "";
    wallet.local_sequencer = true;
    LOGOS_ASSERT_EQ(f.module.positionAccount(f.position()).at("error"), json("account_read_failed"));
    LOGOS_ASSERT_EQ(wallet.local_handle_checks, 1);
    LOGOS_ASSERT_EQ(wallet.sequencer_address_reads, 0);

    // No local handle exists during startup, after a failed start, or in RPC-only mode.
    wallet.local_sequencer = false;
    LOGOS_ASSERT_EQ(f.module.positionAccount(f.position()).at("error"), json("account_read_failed"));
    LOGOS_ASSERT_EQ(wallet.sequencer_address_reads, 1);
}

LOGOS_TEST(only_a_zero_wallet_balance_allows_an_absence_check) {
    Fixture f;
    ScopedEnvironment endpoint("STABLECOIN_SEQUENCER_RPC_URL", nullptr);
    auto& wallet = f.modules.lez_core;
    wallet.accounts[OWNER] = "";
    for (const auto* balance : {"", "1"}) {
        wallet.balance = balance;
        LOGOS_ASSERT_EQ(f.module.positionAccount(f.position()).at("error"), json("account_read_failed"));
    }
    LOGOS_ASSERT_EQ(wallet.local_handle_checks, 0);
    LOGOS_ASSERT_EQ(wallet.sequencer_address_reads, 0);

    // A configured endpoint takes priority even when both local status checks would fail.
    ScopedEnvironment explicit_endpoint("STABLECOIN_SEQUENCER_RPC_URL", "invalid-url");
    wallet.balance = "0";
    LOGOS_ASSERT_EQ(f.module.positionAccount(f.position()).at("error"), json("account_read_failed"));
    LOGOS_ASSERT_EQ(wallet.local_handle_checks, 0);
    LOGOS_ASSERT_EQ(wallet.sequencer_address_reads, 0);
}

LOGOS_TEST(initialize_signs_both_header_actors_and_validates_the_bound_token) {
    Fixture f;
    // TokenState::Definition, empty name, zero supply, no authority.
    f.state(COLLATERAL, TOKEN, "00" + std::string(42, '0'));
    const std::string one = "1000000000000000000000000000";
    const LogosMap request = {{"adminId", OWNER},
                              {"freezeAuthorityId", OWNER},
                              {"feePayerId", PAYER},
                              {"tokenProgramId", TOKEN},
                              {"collateralDefinitionId", COLLATERAL},
                              {"marketPriceOracleId", std::string(64, '6')},
                              {"marketPriceOracleProgramId", std::string(64, '7')},
                              {"initialStabilityFeePerMillisecond", one},
                              {"initialControllerProportionalGain", "1"},
                              {"initialControllerIntegralGain", "0"},
                              {"initialMinimumCollateralizationRatio", "1500000000000000000000000000"},
                              {"minimumMillisecondsBetweenRateUpdates", "1"},
                              {"maximumOraclePriceAgeMilliseconds", "1000"},
                              {"initialRedemptionPrice", one},
                              {"stablecoinName", "Stable"},
                              {"minimumDebtAmount", "1"},
                              {"debtCeiling", "1000000"}};
    LOGOS_ASSERT_EQ(f.module.initializeProgram(request).at("transactionId"), json(TX));
    const auto& sent = f.modules.lez_core.submissions.at(0);
    LOGOS_ASSERT_EQ(sent.accounts.at(0), PROGRAM);
    LOGOS_ASSERT_EQ(sent.accounts.at(1), PROGRAM);
    LOGOS_ASSERT_EQ(sent.programs.at(0), PROGRAM);
    LOGOS_ASSERT_EQ(sent.programs.at(1), TOKEN);
    LOGOS_ASSERT(sent.grants == std::vector<bool>({true, true, false, false, false, false}));
    f.state(COLLATERAL, OWNER, "00" + std::string(42, '0'));
    LOGOS_ASSERT_EQ(f.module.initializeProgram(request).at("error"),
                    json("invalid_collateral_definition"));
    f.modules.lez_core.accounts[COLLATERAL] = "";
    LOGOS_ASSERT_EQ(f.module.initializeProgram(request).at("error"), json("account_read_failed"));
    LOGOS_ASSERT_EQ(f.modules.lez_core.submissions.size(), 1u);
}

LOGOS_TEST(maintenance_reads_the_engine_and_oracle_and_grants_no_wallet_actor) {
    Fixture f;
    const std::string engine = f.seedEngine();
    const auto params = f.module.protocolParameters();
    LOGOS_ASSERT_EQ(params.at("protocolParameters").at("marketPriceOracleIdHex"), json(ORACLE));
    f.modules.lez_core.reads.clear();
    LOGOS_ASSERT_EQ(f.module.refreshGlobals("", PAYER).at("transactionId"), json(TX));
    LOGOS_ASSERT(f.modules.lez_core.reads == std::vector<std::string>({engine, ORACLE}));
    const auto& tx = f.modules.lez_core.submissions.at(0);
    LOGOS_ASSERT_EQ(tx.accounts.at(tx.root), engine);
    LOGOS_ASSERT_EQ(tx.payer, PAYER);
    LOGOS_ASSERT(tx.grants == std::vector<bool>(4, false));
    LOGOS_ASSERT(std::find(tx.accounts.begin(), tx.accounts.end(), ORACLE) == tx.accounts.end());
    f.modules.lez_core.accounts[ORACLE] = "";
    LOGOS_ASSERT_EQ(f.module.refreshGlobals("", PAYER).at("error"), json("account_read_failed"));
    LOGOS_ASSERT_EQ(f.modules.lez_core.submissions.size(), 1u);
}

LOGOS_TEST(only_the_host_can_identify_twap_storage_for_binding_and_refresh) {
    Fixture f;
    f.seedEngine();
    const std::string producer(64, '7');
    // TWAP Price encoding for a different pair. A custom producer may use these same bytes.
    f.state(ORACLE, producer, "02" + OWNER + COLLATERAL + std::string(144, '0'));
    LogosMap request = {{"adminId", OWNER}, {"feePayerId", PAYER}, {"newOracleId", ORACLE},
                        {"newOracleProgramId", producer}, {"twapOracleProgramId", producer}};
    LOGOS_ASSERT_EQ(f.module.setMarketPriceOracle(request).at("transactionId"), json(TX));
    LOGOS_ASSERT_EQ(f.module.refreshGlobals("", PAYER).at("transactionId"), json(TX));
    const auto& custom = f.modules.lez_core.submissions.back().accounts;
    LOGOS_ASSERT(std::find(custom.begin(), custom.end(), ORACLE) != custom.end());

    const std::string base58 = "93MB2qRDNVLxbmmPuYpLdAqn3u2x9ZhaVZK5wELHueP8";
    f.modules.lez_core.base58_ids[base58] = producer;
    request["twapOracleProgramId"] = TOKEN;
    for (const auto& configured : {producer, base58}) {
        ScopedEnvironment twap("TWAP_ORACLE_PROGRAM_ID", configured.c_str());
        LOGOS_ASSERT_EQ(f.module.setMarketPriceOracle(request).at("error"), json("oracle_asset_mismatch"));
        LOGOS_ASSERT_EQ(f.module.refreshGlobals("", PAYER).at("transactionId"), json(TX));
        const auto& known = f.modules.lez_core.submissions.back().accounts;
        LOGOS_ASSERT(std::find(known.begin(), known.end(), ORACLE) == known.end());
    }
}

LOGOS_TEST(zero_withdrawal_uses_only_the_owner_and_engine) {
    Fixture f;
    const auto engine = f.seedEngine();
    const std::string one = "01000000000000000000000000000000";
    f.state(OWNER, PROGRAM, "01" + TOKEN + COLLATERAL + one + one + "00");
    const std::string destination(64, '8');
    f.modules.lez_core.accounts[destination] = "";  // Wallet cannot read the destination.
    auto request = f.position();
    request["userCollateralHoldingId"] = destination;
    std::vector<std::uint8_t> expected_message{6};  // WithdrawCollateral { to, amount }
    expected_message.insert(expected_message.end(), 32, 0x88);
    expected_message.insert(expected_message.end(), 16, 0);

    for (const auto& zero : {json(0), json("000")}) {
        request["amount"] = zero;
        f.modules.lez_core.reads.clear();
        LOGOS_ASSERT_EQ(f.module.withdrawCollateral(request).at("transactionId"), json(TX));
        const std::vector<std::string> expected_reads{engine, OWNER};
        LOGOS_ASSERT(std::is_permutation(f.modules.lez_core.reads.begin(), f.modules.lez_core.reads.end(),
                                         expected_reads.begin(), expected_reads.end()));
        const auto& sent = f.modules.lez_core.submissions.back();
        LOGOS_ASSERT_EQ(sent.root, 0u);
        LOGOS_ASSERT_EQ(sent.payer, PAYER);
        LOGOS_ASSERT(sent.accounts == std::vector<std::string>({OWNER, engine}));
        LOGOS_ASSERT(sent.programs == std::vector<std::string>({PROGRAM, PROGRAM}));
        LOGOS_ASSERT(sent.grants == std::vector<bool>({true, false}));
        LOGOS_ASSERT(sent.message == expected_message);
    }

    request["amount"] = "1";
    LOGOS_ASSERT_EQ(f.module.withdrawCollateral(request).at("error"), json("invalid_position_vault"));
    LOGOS_ASSERT_EQ(f.modules.lez_core.submissions.size(), 2u);
}

LOGOS_TEST(unsigned_withdrawals_use_the_same_token_accounts_as_decimal_strings) {
    Fixture f;
    f.seedEngine();
    const std::string destination(64, '8');
    const std::string zero(32, '0');
    const std::string balance = std::string(16, 'f') + std::string(16, '0');
    f.state(OWNER, PROGRAM, "01" + TOKEN + COLLATERAL + balance + zero + "00");
    const std::string vault = f.module.positionAccount(f.position()).at("position").at("vaultIdHex");
    f.state(vault, TOKEN, "01" + COLLATERAL + balance);
    f.state(destination, TOKEN, "01" + COLLATERAL + zero);
    auto request = f.position();
    request["userCollateralHoldingId"] = destination;
    for (const auto amount : {std::uint64_t{1} << 63, UINT64_MAX}) {
        request["amount"] = amount;
        LOGOS_ASSERT_EQ(f.module.withdrawCollateral(request).at("transactionId"), json(TX));
        const auto numeric = f.modules.lez_core.submissions.back();
        request["amount"] = std::to_string(amount);
        LOGOS_ASSERT_EQ(f.module.withdrawCollateral(request).at("transactionId"), json(TX));
        const auto& decimal = f.modules.lez_core.submissions.back();
        LOGOS_ASSERT(numeric.message == decimal.message);
        LOGOS_ASSERT(numeric.accounts == decimal.accounts);
    }
}

namespace {
// The clock program of LEZ v0.4.1, 7timEoFDdtDAjQdKWNB5GFAHBAtZy6j1hfu6UKvjoki2.
const std::string CLOCK_PROGRAM = "6665f6ce0a5369cce2cc5a6fd71fb08e4a4404d58420b1f82d690fd343f66147";
// Clock data is the block id and the timestamp, both u64 little endian.
void seedClock(Fixture& f) {
    const auto clock = f.module.programInfo().at("clockIdHex").get<std::string>();
    f.state(clock, CLOCK_PROGRAM, "01000000000000000100000000000000");
}
const std::string AMOUNT_100 = "64000000000000000000000000000000";
const std::string AMOUNT_40 = "28000000000000000000000000000000";
const std::string ZERO_16(32, '0');
}  // namespace

LOGOS_TEST(positions_lists_public_owners_and_reports_accounts_it_could_not_read) {
    Fixture f;
    f.seedEngine();
    seedClock(f);
    const std::string private_owner(64, '8');
    const std::string unreadable(64, '9');
    f.modules.lez_core.inventory.push_back({{"account_id", private_owner}, {"is_public", false}});
    f.modules.lez_core.inventory.push_back({{"account_id", unreadable}, {"is_public", true}});
    const auto position = "01" + TOKEN + COLLATERAL + AMOUNT_100 + AMOUNT_40 + "00";
    f.state(OWNER, PROGRAM, position);
    f.state(private_owner, PROGRAM, position);
    f.modules.lez_core.accounts[unreadable] = "";
    f.modules.lez_core.balance = "1";
    const auto listed = f.module.positions(LogosMap::object());
    LOGOS_ASSERT_EQ(listed.at("error"), json(""));
    LOGOS_ASSERT_EQ(listed.at("positions").size(), 1u);
    const auto& row = listed.at("positions").at(0);
    LOGOS_ASSERT_EQ(row.at("ownerIdHex"), json(OWNER));
    LOGOS_ASSERT_EQ(row.at("standing").at("ratioPercent"), json("250.00"));
    LOGOS_ASSERT_EQ(listed.at("unreadAccounts"), json::array({unreadable}));
}

LOGOS_TEST(token_holdings_name_what_could_not_be_read) {
    Fixture f;
    f.seedEngine();
    const std::string holds_collateral(64, '8');
    const std::string holds_stablecoin(64, '9');
    const std::string never_used(64, 'a');
    const std::string stable = f.module.programInfo().at("stablecoinDefinitionIdHex");
    for (const auto& id : {holds_collateral, holds_stablecoin, never_used})
        f.modules.lez_core.inventory.push_back({{"account_id", id}, {"is_public", true}});
    f.state(holds_collateral, TOKEN, "01" + COLLATERAL + AMOUNT_100);
    f.state(holds_stablecoin, TOKEN, "01" + stable + AMOUNT_40);
    const auto held = f.module.tokenHoldings();
    LOGOS_ASSERT_EQ(held.at("error"), json(""));
    LOGOS_ASSERT_EQ(held.at("collateral").size(), 1u);
    LOGOS_ASSERT_EQ(held.at("collateral").at(0).at("balance"), json("100"));
    LOGOS_ASSERT_EQ(held.at("stablecoin").size(), 1u);
    LOGOS_ASSERT_EQ(held.at("stablecoin").at(0).at("balance"), json("40"));
    LOGOS_ASSERT_EQ(held.at("unreadAccounts").size(), 0u);
    // The wallet's empty answer for one account, which can also mean that the read failed.
    f.modules.lez_core.accounts[holds_stablecoin] = "";
    // The others are listed, and the answer says that it isn't all.
    const auto cut = f.module.tokenHoldings();
    LOGOS_ASSERT_EQ(cut.at("error"), json(""));
    LOGOS_ASSERT_EQ(cut.at("collateral").size(), 1u);
    LOGOS_ASSERT_EQ(cut.at("stablecoin").size(), 0u);
    LOGOS_ASSERT_EQ(cut.at("unreadAccounts").size(), 1u);
}

// Sixth review, 1: the clock account of this chain stands at one millisecond.
LOGOS_TEST(a_paused_network_does_not_stop_the_time_an_amount_is_checked_for) {
    Fixture f;
    f.seedEngine();
    seedClock(f);
    f.state(OWNER, PROGRAM, "01" + TOKEN + COLLATERAL + AMOUNT_100 + AMOUNT_40 + "00");
    f.modules.lez_core.inventory.push_back({{"account_id", OWNER}, {"is_public", true}});
    // One that the caller names doesn't count.
    auto request = f.position();
    request["deviceTime"] = "not a time";
    LOGOS_ASSERT_EQ(f.module.positionOverview(request).at("error"), json(""));
    LOGOS_ASSERT_EQ(f.module.positions(request).at("error"), json(""));
}

LOGOS_TEST(repay_and_close_picks_each_step_from_the_chain_and_ends_when_nothing_is_left) {
    Fixture f;
    f.seedEngine();
    seedClock(f);
    const std::string collateral_holding(64, '8');
    const std::string stable_holding(64, '9');
    const std::string stable = f.module.programInfo().at("stablecoinDefinitionIdHex");
    f.modules.lez_core.inventory.push_back({{"account_id", stable_holding}, {"is_public", true}});
    f.state(collateral_holding, TOKEN, "01" + COLLATERAL + ZERO_16);
    f.state(stable_holding, TOKEN, "01" + stable + AMOUNT_40);
    auto request = f.position();
    request["userCollateralHoldingId"] = collateral_holding;
    request["userStablecoinHoldingId"] = stable_holding;

    // The engine's total debt is zero in the shared fixture, so repaying is refused
    // before it is sent. The step is still named.
    f.state(OWNER, PROGRAM, "01" + TOKEN + COLLATERAL + AMOUNT_100 + AMOUNT_40 + "00");
    const auto repay = f.module.repayAndCloseStep(request);
    LOGOS_ASSERT_EQ(repay.at("step"), json("repay"));
    LOGOS_ASSERT_EQ(repay.at("amount"), json("40"));
    LOGOS_ASSERT_EQ(repay.at("error"), json("total_debt_arithmetic_error"));
    LOGOS_ASSERT(f.modules.lez_core.submissions.empty());

    f.state(OWNER, PROGRAM, "01" + TOKEN + COLLATERAL + AMOUNT_100 + ZERO_16 + "00");
    const std::string vault = f.module.positionAccount(f.position()).at("position").at("vaultIdHex");
    f.state(vault, TOKEN, "01" + COLLATERAL + AMOUNT_100);
    const auto withdraw = f.module.repayAndCloseStep(request);
    LOGOS_ASSERT_EQ(withdraw.at("step"), json("withdraw"));
    LOGOS_ASSERT_EQ(withdraw.at("amount"), json("100"));
    LOGOS_ASSERT_EQ(withdraw.at("transactionId"), json(TX));

    f.state(OWNER, PROGRAM, "01" + TOKEN + COLLATERAL + ZERO_16 + ZERO_16 + "00");
    LOGOS_ASSERT_EQ(f.module.repayAndCloseStep(request).at("step"), json("close"));
    LOGOS_ASSERT_EQ(f.modules.lez_core.submissions.size(), 2u);

    f.modules.lez_core.accounts.erase(OWNER);
    LOGOS_ASSERT_EQ(f.module.repayAndCloseStep(request).at("step"), json("done"));
    LOGOS_ASSERT_EQ(f.modules.lez_core.submissions.size(), 2u);
}

LOGOS_TEST(a_dry_run_reports_the_fee_and_a_refusal_keeps_the_wallets_reason) {
    Fixture f;
    f.state(OWNER, PROGRAM, "01" + TOKEN + COLLATERAL + std::string(66, '0'));
    auto request = f.position();
    request["dryRun"] = true;
    f.modules.lez_core.reply =
        R"({"success":true,"tx_hash":null,"is_dry_run":true,"dry_run":{"fee_at_head":"1234","revert_reason":null}})";
    const auto estimate = f.module.closePosition(request);
    LOGOS_ASSERT_EQ(estimate.at("estimatedFee"), json("1234"));
    LOGOS_ASSERT_EQ(estimate.at("wouldRevert"), json(false));
    LOGOS_ASSERT(f.modules.lez_core.submissions.back().dry_run);

    // The real send reports only a number, so the module asks again what the rule was.
    request.erase("dryRun");
    f.modules.lez_core.replies = {
        R"({"success":false,"error":"wallet FFI error 26"})",
        R"({"success":true,"dry_run":{"fee_at_head":"1234","revert_reason":"Position has debt"}})"};
    const auto refused = f.module.closePosition(request);
    LOGOS_ASSERT_EQ(refused.at("error"), json("would_revert"));
    LOGOS_ASSERT_EQ(refused.at("reason"), json("Position has debt"));
    const auto& sent = f.modules.lez_core.submissions;
    LOGOS_ASSERT_EQ(sent.size(), 3u);
    LOGOS_ASSERT(!sent.at(1).dry_run && sent.at(2).dry_run);
}

LOGOS_TEST(a_send_that_may_have_been_accepted_is_never_called_not_sent) {
    Fixture f;
    f.state(OWNER, PROGRAM, "01" + TOKEN + COLLATERAL + std::string(66, '0'));
    for (const auto& [code, error] : std::vector<std::pair<std::string, std::string>>{
             {"timeout", "submission_unknown"},
             {"transport_error", "submission_unknown"},
             {"call_failed", "submission_unknown"},
             {"object_unavailable", "wallet_submission_failed"}}) {
        f.modules.lez_core.send_error = code;
        LOGOS_ASSERT_EQ(f.module.closePosition(f.position()).at("error"), json(error));
    }
    f.modules.lez_core.send_error.clear();
    // Longer than the 20 seconds a call gets by default.
    LOGOS_ASSERT(f.modules.lez_core.send_timeout_ms > 60000);
    for (const auto& [number, error] : std::vector<std::pair<std::string, std::string>>{
             {"8", "submission_unknown"}, {"9", "submission_unknown"}, {"14", "submission_unknown"},
             {"99", "submission_unknown"}, {"7", "submission_unknown"}, {"123", "submission_unknown"},
             {"3", "wallet_submission_failed"}, {"21", "fee_payer_short"}}) {
        f.modules.lez_core.reply = R"({"success":false,"error":"wallet FFI error )" + number + "\"}";
        LOGOS_ASSERT_EQ(f.module.closePosition(f.position()).at("error"), json(error));
    }
    for (const auto& garbled : {"", "not json", R"({"success":true})", R"({"success":true,"tx_hash":"abc"})"}) {
        f.modules.lez_core.reply = garbled;
        LOGOS_ASSERT_EQ(f.module.closePosition(f.position()).at("error"), json("submission_unknown"));
    }
}

LOGOS_TEST(closing_sends_nothing_when_it_is_not_the_step_or_the_cost_agreed_to) {
    Fixture f;
    f.seedEngine();
    seedClock(f);
    const std::string stable_holding(64, '9');
    const std::string stable = f.module.programInfo().at("stablecoinDefinitionIdHex");
    f.modules.lez_core.inventory.push_back({{"account_id", stable_holding}, {"is_public", true}});
    f.state(stable_holding, TOKEN, "01" + stable + AMOUNT_40);
    auto request = f.position();
    request["userStablecoinHoldingId"] = stable_holding;
    request["userCollateralHoldingId"] = stable_holding;

    // Debt came back after the repayment.
    f.state(OWNER, PROGRAM, "01" + TOKEN + COLLATERAL + AMOUNT_100 + AMOUNT_40 + "00");
    request["expectedStep"] = "withdraw";
    const auto other = f.module.repayAndCloseStep(request);
    LOGOS_ASSERT_EQ(other.at("error"), json("position_changed"));
    LOGOS_ASSERT_EQ(other.at("step"), json("repay"));
    // More debt than the user agreed to repay.
    request["expectedStep"] = "repay";
    request["maximumBurn"] = "39";
    LOGOS_ASSERT_EQ(f.module.repayAndCloseStep(request).at("error"), json("position_changed"));
    LOGOS_ASSERT(f.modules.lez_core.submissions.empty());
    // At the cost agreed to it gets as far as before.
    request["maximumBurn"] = "40";
    LOGOS_ASSERT_EQ(f.module.repayAndCloseStep(request).at("error"), json("total_debt_arithmetic_error"));

    f.state(OWNER, PROGRAM, "01" + TOKEN + COLLATERAL + ZERO_16 + ZERO_16 + "00");
    request["expectedStep"] = "close";
    LOGOS_ASSERT_EQ(f.module.repayAndCloseStep(request).at("transactionId"), json(TX));
    LOGOS_ASSERT_EQ(f.modules.lez_core.submissions.size(), 1u);
}

LOGOS_TEST(nonces_come_from_the_read_that_shows_the_position) {
    Fixture f;
    f.seedEngine();
    seedClock(f);
    f.state(OWNER, PROGRAM, "01" + TOKEN + COLLATERAL + AMOUNT_100 + AMOUNT_40 + "00");
    LOGOS_ASSERT_EQ(f.module.positions(LogosMap::object()).at("accountNonces").at(OWNER), json("1"));
    const auto nonces = f.module.accountNonces({{"accountIds", {OWNER, PAYER}}});
    LOGOS_ASSERT_EQ(nonces.at("nonces"), json({{OWNER, "1"}, {PAYER, "0"}}));
    f.modules.lez_core.accounts[PAYER] = "";
    f.modules.lez_core.balance = "1";
    LOGOS_ASSERT_EQ(f.module.accountNonces({{"accountIds", {OWNER, PAYER}}}).at("error"),
                    json("account_read_failed"));
}

LOGOS_TEST(one_position_that_cannot_be_shown_does_not_hide_the_others) {
    Fixture f;
    f.seedEngine();
    seedClock(f);
    const std::string other(64, '8');
    f.modules.lez_core.inventory.push_back({{"account_id", other}, {"is_public", true}});
    f.state(OWNER, PROGRAM, "01" + TOKEN + COLLATERAL + AMOUNT_100 + AMOUNT_40 + "00");
    // A position in a collateral token this protocol doesn't use.
    f.state(other, PROGRAM, "01" + TOKEN + TOKEN + AMOUNT_100 + AMOUNT_40 + "00");
    const auto listed = f.module.positions(LogosMap::object());
    LOGOS_ASSERT_EQ(listed.at("status"), json("ok"));
    LOGOS_ASSERT_EQ(listed.at("positions").size() + listed.at("unreadAccounts").size(), 2u);
    LOGOS_ASSERT_EQ(listed.at("positions").at(0).at("ownerIdHex"), json(OWNER));
}

LOGOS_TEST(a_receipt_is_never_guessed_without_an_endpoint) {
    Fixture f;
    ScopedEnvironment endpoint("STABLECOIN_SEQUENCER_RPC_URL", nullptr);
    f.modules.lez_core.local_sequencer = true;
    LOGOS_ASSERT_EQ(f.module.transactionStatus({{"transactionId", TX}}).at("error"),
                    json("receipt_unavailable"));
}

namespace {
const std::string SAVINGS(64, '8');
const std::string NATIVE(64, '0');
const std::string TEN = "0a000000000000000000000000000000";

// A private account with ten of the native token, and a sequencer nobody answers at.
struct PrivateFixture : Fixture {
    ScopedEnvironment endpoint{"STABLECOIN_SEQUENCER_RPC_URL", "http://127.0.0.1:1"};
    PrivateFixture() {
        seedEngine();
        modules.lez_core.inventory.push_back({{"account_id", SAVINGS}, {"is_public", false}});
        hold(SAVINGS, NATIVE, TEN);
        for (const auto& account : {PAYER, OWNER}) state(account, NATIVE, TEN);
    }
    void hold(const std::string& account, const std::string& program, const std::string& data) {
        modules.lez_core.private_accounts[account] =
            json{{"nonce", "1"}, {"actor_states", json::array({{{"program", program}, {"data", data}}})}}.dump();
    }
    LogosMap funding() {
        return {{"asset", "native"}, {"fromId", SAVINGS}, {"toId", OWNER}, {"amount", "4"},
                {"feePayerId", SAVINGS}, {"signerId", OWNER}};
    }
};
}  // namespace

LOGOS_TEST(a_private_transaction_is_planned_with_what_the_wallet_learns_by_catching_up) {
    PrivateFixture f;
    f.modules.lez_core.private_accounts.erase(SAVINGS);
    const auto arrives = [&] { f.hold(SAVINGS, NATIVE, TEN); };
    f.modules.lez_core.on_sync = arrives;
    // It can't catch up: then nothing is tried out or proven.
    f.modules.lez_core.sync_result = 8;
    LOGOS_ASSERT_EQ(f.module.transferFunds(f.funding()).at("error"), json("account_read_failed"));
    LOGOS_ASSERT(f.modules.lez_core.private_trials.empty() && f.modules.lez_core.private_submissions.empty());
    f.modules.lez_core.sync_result = 0;
    auto estimate = f.funding();
    estimate["dryRun"] = true;
    LOGOS_ASSERT_EQ(f.module.transferFunds(estimate).at("status"), json("ok"));
    f.modules.lez_core.private_accounts.erase(SAVINGS);
    f.modules.lez_core.on_sync = arrives;
    LOGOS_ASSERT_EQ(f.module.transferFunds(f.funding()).at("transactionId"), json(TX));
    LOGOS_ASSERT_EQ(f.modules.lez_core.private_submissions.size(), 1u);
}

LOGOS_TEST(a_position_operation_catches_up_only_when_it_names_a_private_account) {
    PrivateFixture f;
    const std::string one = "01000000000000000000000000000000";
    f.state(OWNER, PROGRAM, "01" + TOKEN + COLLATERAL + one + one + "00");
    auto request = f.position();
    request["amount"] = 0;
    request["userCollateralHoldingId"] = std::string(64, '6');
    f.modules.lez_core.sync_result = 8;
    LOGOS_ASSERT_EQ(f.module.withdrawCollateral(request).at("error"), json(""));
    LOGOS_ASSERT_EQ(f.modules.lez_core.synced, 0);
    request["userCollateralHoldingId"] = SAVINGS;
    LOGOS_ASSERT_EQ(f.module.withdrawCollateral(request).at("error"), json("account_read_failed"));
    LOGOS_ASSERT(f.modules.lez_core.private_trials.empty());
    LOGOS_ASSERT_EQ(f.modules.lez_core.submissions.size(), 1u);
}

LOGOS_TEST(a_position_is_funded_from_a_private_account_with_its_owner_signing) {
    PrivateFixture f;
    LOGOS_ASSERT_EQ(f.module.transferFunds(f.funding()).at("transactionId"), json(TX));
    LOGOS_ASSERT(f.modules.lez_core.submissions.empty());
    const auto& sent = f.modules.lez_core.private_submissions.at(0);
    LOGOS_ASSERT_EQ(sent.accounts.size(), 2u);
    LOGOS_ASSERT_EQ(sent.accounts[0], (json{{"kind", "private_owned"}, {"account_id", SAVINGS}}));
    // The owner is only paid, and signs all the same: its nonce makes a second one fail.
    LOGOS_ASSERT_EQ(sent.accounts[1], (json{{"kind", "public"}, {"account_id", OWNER}}));
    LOGOS_ASSERT_EQ(sent.fee, (json{{"payer", SAVINGS}, {"payer_is_public", false}}));
    LOGOS_ASSERT_EQ(sent.kind, (json{{"kind", "disclosed"}, {"account_id", NATIVE}}));
    LOGOS_ASSERT_EQ(sent.binary, 0u);
    // A proof takes minutes, and the wallet may not be given up on meanwhile.
    LOGOS_ASSERT(sent.timeout_ms >= 1800000);
}

LOGOS_TEST(a_public_payer_signs_a_private_transaction_it_is_not_part_of) {
    PrivateFixture f;
    auto request = f.funding();
    request.erase("signerId");
    request["feePayerId"] = PAYER;
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("status"), json("ok"));
    const auto& sent = f.modules.lez_core.private_submissions.at(0);
    LOGOS_ASSERT_EQ(sent.accounts.at(1).at("kind"), json("public_no_sign"));
    LOGOS_ASSERT_EQ(sent.accounts.at(2), (json{{"kind", "public"}, {"account_id", PAYER}}));
    LOGOS_ASSERT_EQ(sent.programs.at(2), NATIVE);
    // What was compared with its balance is also what it signs for.
    LOGOS_ASSERT_EQ(sent.fee, (json{{"payer", PAYER}, {"payer_is_public", true}, {"max_fee", "9"}}));
}

LOGOS_TEST(a_private_transaction_without_a_public_signer_is_refused) {
    PrivateFixture f;
    auto request = f.funding();
    request.erase("signerId");
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("status"), json("error"));
    request["signerId"] = SAVINGS;
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("error"), json("invalid_account_id"));
    // Somebody else's account can't sign.
    request["signerId"] = ORACLE;
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("error"), json("account_read_failed"));
    LOGOS_ASSERT(f.modules.lez_core.private_submissions.empty());
}

LOGOS_TEST(a_lost_answer_to_a_proof_is_not_called_a_failure) {
    PrivateFixture f;
    f.modules.lez_core.real_send_error = "timeout";
    LOGOS_ASSERT_EQ(f.module.transferFunds(f.funding()).at("error"), json("submission_unknown"));
    f.modules.lez_core.real_send_error = "object_unavailable";
    LOGOS_ASSERT_EQ(f.module.transferFunds(f.funding()).at("error"), json("wallet_submission_failed"));
    f.modules.lez_core.real_send_error.clear();
    f.modules.lez_core.reply = R"({"success":false,"error":"send: wallet FFI error 21"})";
    LOGOS_ASSERT_EQ(f.module.transferFunds(f.funding()).at("error"), json("fee_payer_short"));
}

LOGOS_TEST(a_public_payer_must_hold_the_highest_fee_it_signs_for) {
    PrivateFixture f;
    auto request = f.funding();
    request["feePayerId"] = PAYER;
    // Enough for the fee of the moment (4), and not for what it can rise to during the proof.
    f.modules.lez_core.trial =
        R"({"success":true,"dry_run":{"fee_at_head":"3","reserve_at_head":"4","revert_reason":null},"fee":{"max_fee":"11"}})";
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("error"), json("fee_payer_short"));
    LOGOS_ASSERT_EQ(f.modules.lez_core.private_trials.size(), 1u);
    LOGOS_ASSERT(f.modules.lez_core.private_submissions.empty());
    // An estimate names the same amount.
    request["dryRun"] = true;
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("setAside"), json("11"));
    request.erase("dryRun");
    f.modules.lez_core.trial =
        R"({"success":true,"dry_run":{"fee_at_head":"3","reserve_at_head":"4","revert_reason":null},"fee":{"max_fee":"10"}})";
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("status"), json("ok"));
    LOGOS_ASSERT_EQ(f.modules.lez_core.private_submissions.size(), 1u);
}

LOGOS_TEST(a_proof_is_not_begun_above_the_fee_that_was_agreed_to) {
    PrivateFixture f;
    for (const auto& payer : {SAVINGS, PAYER}) {
        // For a private payer the wallet names no highest fee, only what it sets aside.
        f.modules.lez_core.trial = payer == SAVINGS
            ? R"({"success":true,"dry_run":{"fee_at_head":"3","reserve_at_head":"10","revert_reason":null}})"
            : R"({"success":true,"dry_run":{"fee_at_head":"3","reserve_at_head":"4","revert_reason":null},"fee":{"max_fee":"10"}})";
        auto request = f.funding();
        request["feePayerId"] = payer;
        request["maximumFee"] = "9";
        const auto before = f.modules.lez_core.private_submissions.size();
        LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("error"), json("fee_rose"));
        LOGOS_ASSERT_EQ(f.modules.lez_core.private_submissions.size(), before);
        request["maximumFee"] = "10";
        LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("status"), json("ok"));
        LOGOS_ASSERT_EQ(f.modules.lez_core.private_submissions.size(), before + 1);
    }
}

// Somebody gave up on a transaction with that nonce, and it goes through during the trial.
LOGOS_TEST(one_that_must_have_a_nonce_is_not_sent_with_another) {
    PrivateFixture f;
    auto request = f.funding();
    const auto nonce = f.module.accountNonces({{"accountIds", {OWNER}}}).at("nonces").at(OWNER);
    request["expected"] = {{"accountId", OWNER}, {"nonce", nonce}};
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("status"), json("ok"));
    LOGOS_ASSERT_EQ(f.modules.lez_core.private_submissions.size(), 1u);
    request["expected"]["nonce"] = "77";
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("error"), json("nonce_moved"));
    // It was looked at after the trial, and for an answer at once as well.
    LOGOS_ASSERT_EQ(f.modules.lez_core.private_trials.size(), 2u);
    request["submissionId"] = "one";
    request["answerAtOnce"] = true;
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("error"), json("nonce_moved"));
    LOGOS_ASSERT_EQ(f.modules.lez_core.private_submissions.size(), 1u);
    // In public the same.
    const std::string one = "01000000000000000000000000000000";
    f.state(OWNER, PROGRAM, "01" + TOKEN + COLLATERAL + one + one + "00");
    auto withdrawal = f.position();
    withdrawal["amount"] = 0;
    withdrawal["userCollateralHoldingId"] = std::string(64, '6');
    withdrawal["expected"] = {{"accountId", OWNER}, {"nonce", "77"}};
    LOGOS_ASSERT_EQ(f.module.withdrawCollateral(withdrawal).at("error"), json("nonce_moved"));
    LOGOS_ASSERT(f.modules.lez_core.submissions.empty());
}

LOGOS_TEST(what_cannot_be_tried_out_is_not_proven) {
    PrivateFixture f;
    f.modules.lez_core.trial = R"({"success":false,"error":"send: wallet FFI error 99"})";
    LOGOS_ASSERT_EQ(f.module.transferFunds(f.funding()).at("error"), json("private_trial_failed"));
    f.modules.lez_core.send_error = "timeout";
    LOGOS_ASSERT_EQ(f.module.transferFunds(f.funding()).at("error"), json("private_trial_failed"));
    f.modules.lez_core.send_error.clear();
    f.modules.lez_core.trial =
        R"({"success":true,"dry_run":{"fee_at_head":"3","reserve_at_head":"4","revert_reason":"no"}})";
    const auto refused = f.module.transferFunds(f.funding());
    LOGOS_ASSERT_EQ(refused.at("error"), json("would_revert"));
    LOGOS_ASSERT_EQ(refused.at("reason"), json("no"));
    LOGOS_ASSERT(f.modules.lez_core.private_submissions.empty());
}

LOGOS_TEST(what_became_of_a_proof_is_known_after_nobody_waits_for_it) {
    PrivateFixture f;
    auto request = f.funding();
    request["submissionId"] = "one";
    const auto asked = [&](const char* id) { return f.module.submissionState({{"submissionId", id}}); };
    LOGOS_ASSERT_EQ(asked("one").at("error"), json("submission_not_found"));
    json meanwhile;
    f.modules.lez_core.during_proof = [&] { meanwhile = asked("one"); };
    const auto sent = f.module.transferFunds(request);
    LOGOS_ASSERT_EQ(meanwhile.at("state"), json("working"));
    LOGOS_ASSERT_EQ(asked("one").at("state"), json("ended"));
    LOGOS_ASSERT_EQ(asked("one").at("result"), json(sent));
    // The same request can't start a second proof.
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("error"), json("bad_request"));
    LOGOS_ASSERT_EQ(f.modules.lez_core.private_submissions.size(), 1u);

    request["submissionId"] = "two";
    f.modules.lez_core.real_send_error = "timeout";
    f.module.transferFunds(request);
    LOGOS_ASSERT_EQ(asked("two").at("result").at("error"), json("submission_unknown"));
    // An estimate leaves nothing behind.
    request["submissionId"] = "three";
    request["dryRun"] = true;
    f.module.transferFunds(request);
    LOGOS_ASSERT_EQ(asked("three").at("error"), json("submission_not_found"));
}

LOGOS_TEST(nothing_is_proven_with_a_program_that_could_not_be_read) {
    PrivateFixture f;
    const LogosMap request = {{"asset", "collateral"}, {"accountId", SAVINGS}, {"feePayerId", OWNER}};
    // Without an image to compare it with it isn't even asked for.
    LOGOS_ASSERT_EQ(f.module.prepareHolding(request).at("error"), json("program_not_known"));
    const ScopedEnvironment images("STABLECOIN_PROGRAM_IMAGES", (TOKEN + "=" + std::string(64, '1')).c_str());
    LOGOS_ASSERT_EQ(f.module.prepareHolding(request).at("error"), json("account_read_failed"));
    LOGOS_ASSERT(f.modules.lez_core.private_submissions.empty());
    LOGOS_ASSERT(f.modules.lez_core.submissions.empty());
}

LOGOS_TEST(a_holding_that_exists_is_refused_before_a_trial_or_a_proof) {
    PrivateFixture f;
    for (const auto& account : {SAVINGS, OWNER}) {
        if (account == SAVINGS) f.hold(SAVINGS, TOKEN, TEN);
        else f.state(OWNER, TOKEN, TEN);
        for (const bool dry : {true, false}) {
            LogosMap request = {{"asset", "collateral"}, {"accountId", account}, {"feePayerId", OWNER}, {"dryRun", dry}};
            LOGOS_ASSERT_EQ(f.module.prepareHolding(request).at("error"), json("holding_exists"));
        }
    }
    LOGOS_ASSERT(f.modules.lez_core.private_submissions.empty());
    LOGOS_ASSERT(f.modules.lez_core.submissions.empty());
}

LOGOS_TEST(a_public_holding_is_made_without_a_proof) {
    PrivateFixture f;
    const LogosMap request = {{"asset", "collateral"}, {"accountId", OWNER}, {"feePayerId", OWNER}};
    LOGOS_ASSERT_EQ(f.module.prepareHolding(request).at("transactionId"), json(TX));
    LOGOS_ASSERT(f.modules.lez_core.private_submissions.empty());
    const auto& sent = f.modules.lez_core.submissions.at(0);
    LOGOS_ASSERT(sent.accounts == (std::vector<std::string>{OWNER, COLLATERAL}));
    LOGOS_ASSERT(sent.grants == (std::vector<bool>{true, false}));
    LOGOS_ASSERT_EQ(sent.payer, OWNER);
}

LOGOS_TEST(a_public_payer_signs_for_no_more_than_was_agreed_to) {
    PrivateFixture f;
    auto& core = f.modules.lez_core;
    LogosMap request = {{"asset", "collateral"}, {"accountId", OWNER}, {"feePayerId", OWNER}};
    const std::string trial =
        R"({"success":true,"dry_run":{"fee_at_head":"3","reserve_at_head":"4","fee_state":{"base_fee_exec":"8"},"revert_reason":null},"fee":{"max_fee":"9"}})";
    const auto sent = core.reply;
    request["maximumFee"] = "3";
    core.replies = {trial, sent};
    LOGOS_ASSERT_EQ(f.module.prepareHolding(request).at("error"), json("fee_rose"));
    LOGOS_ASSERT_EQ(core.submissions.size(), 1u);
    LOGOS_ASSERT(core.submissions.at(0).dry_run);
    // The lowest limit the network takes is enough, whatever the wallet would sign by itself.
    request["maximumFee"] = "4";
    core.replies = {trial, sent};
    LOGOS_ASSERT_EQ(f.module.prepareHolding(request).at("transactionId"), json(TX));
    LOGOS_ASSERT_EQ(core.submissions.size(), 3u);
    LOGOS_ASSERT(!core.submissions.at(2).dry_run);
    LOGOS_ASSERT_EQ(json::parse(core.submissions.at(2).fee), (json{{"max_fee", "4"}}));
    // A trial without a price lets nothing through, and one that fails says why.
    core.replies = {R"({"success":true,"dry_run":{"fee_at_head":"3","revert_reason":null}})"};
    LOGOS_ASSERT_EQ(f.module.prepareHolding(request).at("error"), json("account_read_failed"));
    core.replies = {R"({"success":true,"dry_run":{"fee_at_head":"3","reserve_at_head":"4","revert_reason":"no"}})"};
    const auto refused = f.module.prepareHolding(request);
    LOGOS_ASSERT_EQ(refused.at("error"), json("would_revert"));
    LOGOS_ASSERT_EQ(refused.at("reason"), json("no"));
    LOGOS_ASSERT_EQ(core.submissions.size(), 5u);
    request.erase("maximumFee");
    core.replies = {trial};
    request["dryRun"] = true;
    const auto shown = f.module.prepareHolding(request);
    LOGOS_ASSERT_EQ(shown.at("leastLimit"), json("4"));
    LOGOS_ASSERT_EQ(shown.at("gasPrice"), json("8"));
}

LOGOS_TEST(funds_name_the_private_accounts_and_only_those) {
    PrivateFixture f;
    f.modules.lez_core.inventory.push_back({{"account_id", ORACLE}, {"is_public", false}});
    const auto funds = f.module.accountFunds(json::object());
    LOGOS_ASSERT_EQ(funds.at("status"), json("ok"));
    LOGOS_ASSERT_EQ(funds.at("accounts").size(), 1u);
    LOGOS_ASSERT_EQ(funds.at("accounts").at(0).at("native"), json("10"));
    LOGOS_ASSERT_EQ(funds.at("unreadAccounts").size(), 1u);
    const auto asked = f.module.accountFunds({{"accountIds", json::array({OWNER, SAVINGS})}});
    LOGOS_ASSERT_EQ(asked.at("accounts").size(), 2u);
}

LOGOS_TEST(private_accounts_are_read_after_catching_up) {
    PrivateFixture f;
    LOGOS_ASSERT_EQ(f.module.syncPrivateAccounts().at("block"), json("12"));
    LOGOS_ASSERT_EQ(f.modules.lez_core.synced, 12);
    f.modules.lez_core.synced = 0;
    f.modules.lez_core.most_blocks = 7;
    LOGOS_ASSERT_EQ(f.module.syncPrivateAccounts().at("block"), json("12"));
    LOGOS_ASSERT_EQ(f.modules.lez_core.synced, 12);
    f.modules.lez_core.synced = 0;
    f.modules.lez_core.most_blocks = 3;
    LOGOS_ASSERT_EQ(f.module.syncPrivateAccounts().at("error"), json("account_read_failed"));
    f.modules.lez_core.most_blocks = 0;
    f.modules.lez_core.sync_result = 8;
    LOGOS_ASSERT_EQ(f.module.syncPrivateAccounts().at("error"), json("account_read_failed"));
}

// The proof takes minutes. Whoever asks meanwhile gets an answer, not silence.
LOGOS_TEST(a_private_transaction_can_be_started_without_waiting_for_the_proof) {
    PrivateFixture f;
    auto request = f.funding();
    request["answerAtOnce"] = true;
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("error"), json("bad_request"));
    request["submissionId"] = "one";
    const auto started = f.module.transferFunds(request);
    LOGOS_ASSERT_EQ(started.at("status"), json("ok"));
    LOGOS_ASSERT_EQ(started.at("state"), json("working"));
    LOGOS_ASSERT_EQ(f.modules.lez_core.private_submissions.size(), 1u);
    LOGOS_ASSERT_EQ(f.module.submissionState({{"submissionId", "one"}}).at("state"), json("working"));
    // Nothing else reaches the wallet, and a second proof isn't started.
    const auto synced = f.modules.lez_core.synced;
    LOGOS_ASSERT_EQ(f.module.syncPrivateAccounts().at("error"), json("wallet_busy"));
    LOGOS_ASSERT_EQ(f.module.accountFunds(json::object()).at("error"), json("wallet_busy"));
    LOGOS_ASSERT_EQ(f.module.positionAccount({{"ownerId", OWNER}}).at("error"), json("wallet_busy"));
    request["submissionId"] = "two";
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("error"), json("wallet_busy"));
    LOGOS_ASSERT_EQ(f.modules.lez_core.synced, synced);
    LOGOS_ASSERT_EQ(f.modules.lez_core.private_submissions.size(), 1u);
    f.modules.lez_core.proven({f.modules.lez_core.reply, {}});
    const auto ended = f.module.submissionState({{"submissionId", "one"}});
    LOGOS_ASSERT_EQ(ended.at("state"), json("ended"));
    LOGOS_ASSERT_EQ(ended.at("result").at("transactionId"), json(TX));
    LOGOS_ASSERT_EQ(f.module.syncPrivateAccounts().at("status"), json("ok"));
    // No answer is not the same as not sent.
    request["submissionId"] = "three";
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("state"), json("working"));
    logos::CallError lost;
    lost.code = "timeout";
    f.modules.lez_core.proven({"", lost});
    LOGOS_ASSERT_EQ(f.module.submissionState({{"submissionId", "three"}}).at("result").at("error"), json("submission_unknown"));
    // What is refused before the proof is said at once, and holds nothing up.
    request["submissionId"] = "four";
    request["maximumFee"] = "1";
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("error"), json("fee_rose"));
    LOGOS_ASSERT_EQ(f.module.submissionState({{"submissionId", "four"}}).at("state"), json("ended"));
    LOGOS_ASSERT_EQ(f.module.syncPrivateAccounts().at("status"), json("ok"));
}

// The call that waits for the proof isn't told when the wallet's process ends. Looking for it does.
LOGOS_TEST(a_wallet_that_is_gone_ends_the_proof_and_a_busy_one_does_not) {
    PrivateFixture f;
    auto request = f.funding();
    request["answerAtOnce"] = true;
    request["submissionId"] = "one";
    auto& wallet = f.modules.lez_core;
    LOGOS_ASSERT_EQ(f.module.syncPrivateAccounts().at("status"), json("ok"));
    LOGOS_ASSERT_EQ(wallet.looks, 0);
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("state"), json("working"));
    const auto state = [&] { return f.module.submissionState({{"submissionId", "one"}}); };
    const auto looked = [&](const char* code) {
        logos::CallError error;
        error.code = code;
        std::exchange(wallet.looked_for, nullptr)({"", error});
    };
    // Proving: it is there and doesn't answer. It is asked again only when the last asking is over.
    LOGOS_ASSERT_EQ(state().at("state"), json("working"));
    LOGOS_ASSERT_EQ(f.module.syncPrivateAccounts().at("error"), json("wallet_busy"));
    LOGOS_ASSERT_EQ(wallet.looks, 1);
    for (const char* code : {"timeout", "transport_error"}) {
        looked(code);
        LOGOS_ASSERT_EQ(state().at("state"), json("working"));
    }
    LOGOS_ASSERT_EQ(wallet.looks, 3);
    // Gone: what it sent isn't known, and the module is free again.
    const auto first = std::exchange(wallet.looked_for, nullptr);
    first({"", [] { logos::CallError gone; gone.code = "object_unavailable"; return gone; }()});
    LOGOS_ASSERT_EQ(state().at("state"), json("ended"));
    LOGOS_ASSERT_EQ(state().at("result").at("error"), json("submission_unknown"));
    LOGOS_ASSERT_EQ(f.module.syncPrivateAccounts().at("status"), json("ok"));
    LOGOS_ASSERT_EQ(wallet.looks, 3);
    // The answer comes after all: then the transaction is known.
    wallet.proven({wallet.reply, {}});
    LOGOS_ASSERT_EQ(state().at("result").at("transactionId"), json(TX));
    // A wallet that was started again is found and answers, before the one before it did.
    request["submissionId"] = "again";
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("state"), json("working"));
    f.module.syncPrivateAccounts();
    looked("");
    LOGOS_ASSERT_EQ(f.module.submissionState({{"submissionId", "again"}}).at("result").at("error"), json("submission_unknown"));
    LOGOS_ASSERT_EQ(f.module.syncPrivateAccounts().at("status"), json("ok"));
    // An answer isn't undone by a wallet that ends after it.
    request["submissionId"] = "two";
    LOGOS_ASSERT_EQ(f.module.transferFunds(request).at("state"), json("working"));
    f.module.syncPrivateAccounts();
    wallet.proven({wallet.reply, {}});
    looked("object_unavailable");
    LOGOS_ASSERT_EQ(f.module.submissionState({{"submissionId", "two"}}).at("result").at("transactionId"), json(TX));
}

// However a start or an answer goes wrong, the module doesn't stay busy.
LOGOS_TEST(a_proof_that_breaks_off_leaves_the_module_free) {
    PrivateFixture f;
    auto request = f.funding();
    request["answerAtOnce"] = true;
    const auto start = [&](const char* id) {
        request["submissionId"] = id;
        return f.module.transferFunds(request);
    };
    const auto ends_unknown = [&](const char* id) {
        const auto now = f.module.submissionState({{"submissionId", id}});
        LOGOS_ASSERT_EQ(now.at("state"), json("ended"));
        LOGOS_ASSERT_EQ(now.at("result").at("error"), json("submission_unknown"));
        LOGOS_ASSERT_EQ(f.module.syncPrivateAccounts().at("status"), json("ok"));
    };
    f.modules.lez_core.start_throws = true;
    LOGOS_ASSERT_EQ(start("throws").at("error"), json("submission_unknown"));
    ends_unknown("throws");
    // It did go out, and the wallet says so after all.
    f.modules.lez_core.proven({f.modules.lez_core.reply, {}});
    LOGOS_ASSERT_EQ(f.module.submissionState({{"submissionId", "throws"}}).at("result").at("transactionId"), json(TX));
    f.modules.lez_core.start_throws = false;
    // The wallet's process ends while it proves.
    LOGOS_ASSERT_EQ(start("dies").at("state"), json("working"));
    logos::CallError gone;
    gone.code = "transport_error";
    f.modules.lez_core.proven({"", gone});
    ends_unknown("dies");
    for (const std::string answer : {"", "no json", "[]", R"({"success":"yes"})", R"({"success":true,"tx_hash":7})", R"({"success":false,"error":3})"}) {
        const auto id = "odd" + answer;
        LOGOS_ASSERT_EQ(start(id.c_str()).at("state"), json("working"));
        f.modules.lez_core.proven({answer, {}});
        LOGOS_ASSERT_EQ(f.module.submissionState({{"submissionId", id}}).at("state"), json("ended"));
        LOGOS_ASSERT(!f.module.submissionState({{"submissionId", id}}).at("result").contains("transactionId"));
        LOGOS_ASSERT_EQ(f.module.syncPrivateAccounts().at("status"), json("ok"));
    }
    // Nothing of it was sent: the wallet wasn't there to be asked.
    LOGOS_ASSERT_EQ(start("absent").at("state"), json("working"));
    gone.code = "object_unavailable";
    f.modules.lez_core.proven({"", gone});
    LOGOS_ASSERT_EQ(f.module.submissionState({{"submissionId", "absent"}}).at("result").at("error"), json("wallet_submission_failed"));
}
