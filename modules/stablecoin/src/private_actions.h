#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "private_notes.h"
#include "private_path.h"

// Operations on a position paid for from private accounts, one transaction at a time.
//
// private_path says which transactions are left, private_notes what this device remembers, and the
// module's own calls read the chain and send. What is here puts them in order: which accounts are
// used, what the person agreed to pay, which step is next, and whether the last one went through.
//
// An action is noted before anything of it is sent, and each step before it is sent, with the
// nonce its owner had. The owner signs every step, so the chain tells of each whether it went
// through. A step is never sent a second time while the first may still arrive.
namespace stablecoin_module::private_actions {

using Json = nlohmann::json;

// What the module gives: its own public calls by name, and the wallet.
struct Host {
    std::function<Json(const std::string& method, const Json& request)> call;
    // The wallet's own accounts, or nothing if they can't be read.
    struct Accounts { std::set<std::string> open, hidden; };
    std::function<std::optional<Accounts>()> accounts;
    // A new account of the wallet, or empty.
    std::function<std::string(bool is_public)> makeAccount;
    // One spelling for an account.
    std::function<std::string(const std::string&)> spell;
    std::function<private_notes::Notes()> notes;
    std::function<std::string()> newId;
    std::function<std::int64_t()> now;
};

class Actions {
public:
    explicit Actions(Host host) : host_(std::move(host)) {}

    Json accounts(const Json& request);
    Json preview(Json request);
    Json start(Json request);
    Json next(const Json& request);
    Json state(const Json& request);
    Json resume(const Json& request);
    Json giveBack(Json request);
    Json dismiss(const Json& request);
    Json overview(const Json& request);
    Json checkPublicUse(const Json& request);
    Json agreePublicUse(const Json& request);

private:
    struct Action {
        std::string owner;
        Json note;
        Json& data() { return note["action"]; }
        // What was out when it was read or last written. Another process can have gone on since.
        std::string was;
    };
    std::optional<Action> find(const std::string& id, std::string& error) const;
    std::string save(Action& action) const;
    std::string readChain(const Json& request, private_path::Chain& chain);
    std::string prepareAccounts(Json& request, const private_path::Chain& chain);
    std::string ours(const Json& request) const;
    std::string feeForEach(const private_path::Chain& chain, Json& request);
    private_path::Plan planFor(Json& request, const private_path::Chain& chain) const;
    std::string unknownPrograms(const private_path::Plan& plan);
    std::string makeUnused(bool is_public, std::string& made);
    Json check(const std::string& step, const Json& request);
    Json submit(Action& action, const std::string& step, const std::string& id);
    // What became of the step that was sent last. Empty when nothing is out.
    Json settle(Action& action);
    Json described(Action& action, const std::string& state) const;
    // False if what became of a closing can't be read right now: then the note stays as it is.
    bool finish(Action& action, bool unsure, bool& gone);
    Json meanwhile(const Json& request) const;
    Json positions(const Json& request);

    Host host_;
    bool busy_ = false;
    // Busy with a step, and of which action.
    bool stepping_ = false;
    std::string stepped_;
    // The step that was checked just now, by action: then sending it doesn't check again.
    std::map<std::string, std::string> checked_;
};

}  // namespace stablecoin_module::private_actions
