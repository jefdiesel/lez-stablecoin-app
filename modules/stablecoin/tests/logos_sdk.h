#pragma once

#include <logos_async_result.h>
#include <logos_call_error.h>
#include <nlohmann/json.hpp>
#include <cstdint>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// Wallet test double for the generated universal dependency client.
struct TestLezCore {
    struct Submission {
        std::vector<std::string> accounts;
        std::uint64_t root;
        std::vector<bool> grants;
        std::vector<std::uint8_t> message;
        std::string payer;
        std::vector<std::string> programs;
        bool dry_run;
        std::string fee;
    };
    struct PrivateSubmission {
        std::vector<nlohmann::json> accounts;
        std::uint64_t root;
        std::vector<std::uint8_t> message;
        std::size_t binary;
        nlohmann::json kind;
        std::vector<std::string> programs;
        nlohmann::json fee;
        bool dry_run;
        int timeout_ms;
    };
    std::vector<PrivateSubmission> private_submissions;
    // What trying a private transaction out was asked with, and says.
    std::vector<PrivateSubmission> private_trials;
    // Called while one is being proven: the module answers others meanwhile.
    std::function<void()> during_proof;
    std::string trial =
        R"({"success":true,"dry_run":{"fee_at_head":"3","reserve_at_head":"4","revert_reason":null},"fee":{"max_fee":"9"}})";
    std::map<std::string, std::string> private_accounts;
    std::int64_t height = 12;
    std::int64_t synced = 0;
    // The node refuses an answer with more blocks than this. 0: it never does.
    std::int64_t most_blocks = 0;
    std::int64_t get_last_synced_block(logos::CallError*) { return synced; }
    std::int64_t sync_result = 0;
    // What the wallet learns by catching up, and not before.
    std::function<void()> on_sync;
    std::map<std::string, std::string> accounts;
    std::map<std::string, std::string> base58_ids;
    nlohmann::json inventory = nlohmann::json::array();
    std::vector<Submission> submissions;
    std::vector<std::string> reads;
    std::string reply;
    // Replies of one send each, before `reply` takes over.
    std::vector<std::string> replies;
    // What the next calls to send fail with, instead of a reply.
    std::string send_error;
    // The same, after a private transaction was tried out.
    std::string real_send_error;
    int send_timeout_ms = 0;
    std::string balance = "0";
    bool local_sequencer = false;
    int local_handle_checks = 0;
    int sequencer_address_reads = 0;

    std::string account_id_from_base58(const std::string& id) {
        const auto entry = base58_ids.find(id);
        return entry == base58_ids.end() ? std::string() : entry->second;
    }
    // Looking for the wallet while it proves: answered when the test says so.
    std::function<void(logos::AsyncResult<std::string>)> looked_for;
    int looks = 0;
    void account_id_from_base58AsyncResult(const std::string&,
                                           std::function<void(logos::AsyncResult<std::string>)> callback, int) {
        ++looks;
        looked_for = std::move(callback);
    }
    std::string account_id_to_base58(const std::string& id) { return id; }
    std::string create_account_public() { return {}; }
    std::string create_account_private() { return {}; }
    std::int64_t save() { return 0; }
    std::string get_balance(const std::string&, bool is_public, logos::CallError*) {
        return is_public ? balance : "";
    }
    std::string getBlocks(const std::string& before, const std::string& limit, logos::CallError*) {
        if (before.empty() && limit == "0") ++local_handle_checks;
        return local_sequencer ? "[]" : "";
    }
    std::string get_sequencer_addr(logos::CallError*) {
        ++sequencer_address_reads;
        return {};
    }
    nlohmann::json list_accounts(logos::CallError*) { return inventory; }
    std::string get_account_public(const std::string& id, logos::CallError*) {
        reads.push_back(id);
        auto entry = accounts.find(id);
        return entry == accounts.end() ? R"({"exists":false,"nonce":"0","actor_states":[]})" : entry->second;
    }
    std::string get_account_private(const std::string& id, logos::CallError*) {
        const auto entry = private_accounts.find(id);
        return entry == private_accounts.end() ? std::string() : entry->second;
    }
    std::int64_t get_current_block_height(logos::CallError*) { return height; }
    std::int64_t sync_to_block(std::int64_t block, logos::CallError*, int = 0) {
        if (most_blocks > 0 && block - synced > most_blocks) return 16;
        if (sync_result == 0) synced = block;
        if (sync_result == 0 && on_sync) std::exchange(on_sync, nullptr)();
        return sync_result;
    }
    std::string send_generic_private_transaction_with_accounts(
        const std::vector<std::string>& described, std::uint64_t root, const std::vector<std::uint8_t>& message,
        const std::vector<std::uint8_t>& binary, const std::string& kind,
        const std::vector<std::vector<std::uint8_t>>&, const std::vector<std::string>&,
        const std::vector<std::string>& programs, const std::string& fee, bool dry_run, logos::CallError* error,
        int timeout_ms = 0) {
        std::vector<nlohmann::json> parsed;
        for (const auto& account : described) parsed.push_back(nlohmann::json::parse(account));
        (dry_run ? private_trials : private_submissions).push_back({parsed, root, message, binary.size(), nlohmann::json::parse(kind), programs,
                                       nlohmann::json::parse(fee), dry_run, timeout_ms});
        if (!dry_run && during_proof) during_proof();
        const auto& failure = dry_run || real_send_error.empty() ? send_error : real_send_error;
        if (!failure.empty()) {
            error->code = failure;
            return {};
        }
        return dry_run ? trial : reply;
    }
    // Answered when the test says so.
    std::function<void(logos::AsyncResult<std::string>)> proven;
    bool start_throws = false;
    void send_generic_private_transaction_with_accountsAsyncResult(
        const std::vector<std::string>& described, std::uint64_t root, const std::vector<std::uint8_t>& message,
        const std::vector<std::uint8_t>& binary, const std::string& kind,
        const std::vector<std::vector<std::uint8_t>>& binaries, const std::vector<std::string>& kinds,
        const std::vector<std::string>& programs, const std::string& fee, bool dry_run,
        std::function<void(logos::AsyncResult<std::string>)> callback, int timeout_ms) {
        logos::CallError ignored;
        send_generic_private_transaction_with_accounts(described, root, message, binary, kind, binaries, kinds, programs,
                                                       fee, dry_run, &ignored, timeout_ms);
        proven = std::move(callback);
        if (start_throws) throw std::runtime_error("not started");
    }
    std::string send_generic_public_transaction(const std::vector<std::string>& ids, std::uint64_t root,
                                                const std::vector<bool>& grants,
                                                const std::vector<std::uint8_t>& message,
                                                const std::string& payer,
                                                const std::vector<std::string>& programs,
                                                const std::string& fee, bool dry_run, logos::CallError* error,
                                                int timeout_ms = 0) {
        submissions.push_back({ids, root, grants, message, payer, programs, dry_run, fee});
        send_timeout_ms = timeout_ms;
        if (!send_error.empty()) {
            error->code = send_error;
            return {};
        }
        if (replies.empty()) return reply;
        const auto next = replies.front();
        replies.erase(replies.begin());
        return next;
    }
};
struct LogosModules {
    TestLezCore lez_core;
};
