#pragma once

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

// A position paid for from private accounts, and paid out to them.
//
// Its owner is a public account made for it alone, so that it can be liquidated like any
// other. The owner holds the collateral on its way in and the network fees of everything that
// follows, signs every transaction, and pays for all but the first and the last, which a private
// account pays for. So its nonce tells of each whether it went through, and of two made at the
// same nonce only one can.
//
// What is left to do is worked out from the chain each time, never from what was sent. An
// action that stopped anywhere goes on from there.
namespace stablecoin_module::private_path {

using Json = nlohmann::json;

// The accounts of one position besides its owner. All are used for this position only.
inline const std::string TILL = "till";     // public, for stablecoins to repay with
inline const std::string COINS = "coins";   // private, takes minted stablecoins
inline const std::string BACK = "back";     // private, takes the collateral back
inline const std::string CHANGE = "change"; // private, takes the unused fees back

struct Step {
    std::string name;
    // The module's method, and what it is asked.
    std::string method;
    Json request = Json::object();
    // Whether this device has to prove it, which takes minutes.
    bool proof = false;
    // The most the network may set aside for it at the price it was planned with, a quarter on top.
    std::string most;
};

struct Chain {
    bool hasPosition = false;
    std::string collateral;
    std::string debt;
    // accountFunds() rows by account, and a list of those of the private accounts.
    Json funds = Json::object();
    Json savings = Json::array();
};

struct Plan {
    std::vector<Step> steps;
    // private_collateral_short, private_stablecoin_short, private_native_short, owner_in_use,
    // not_worth_moving, more_than_there_is, a_fee_stays (with what can move), or empty; and by
    // how much.
    std::string error;
    std::string shortBy;
    // Of the native token, about: what all steps take in fees, what leaves private accounts for
    // that, and what then stays on the owner for later actions. Empty when the owner is emptied.
    std::string fees;
    std::string leaves;
    std::string stays;
    std::vector<std::string> names() const;
    int proofs() const;
};

// Which of the four an operation needs, so that they exist before it starts.
std::vector<std::string> accountsFor(const Json& request, const Chain& chain);

// What is left of an operation. `request` has operation (open, deposit, withdraw, mint, repay,
// close, or hide: what the account holds goes to private accounts, or only the `assets` named,
// and of the native token no more than nativeAmount), ownerId, the amounts as for the public
// way, maximumBurn for closing, feeEach: what the network sets aside for one proven transfer,
// estimatedFee: what that is likely to take, and gasPrice, for the steps without a proof. limitEach
// and limitPrice are the first and the last of these as they were agreed to. For hide a `payer` may be named, a private
// account that pays instead of the owner. For claim the owner gets the fee of a claim, which
// liquidation_module then sends. `accounts` are the four above.
Plan plan(const Json& request, const Json& accounts, const Chain& chain);

// Decimal strings up to u128. An amount that isn't one counts as zero.
std::string sum(const std::string& a, const std::string& b);
std::string difference(const std::string& a, const std::string& b);
std::string times(const std::string& a, int factor);
bool isZero(const std::string& amount);
// A whole number, written in digits, that fits into 128 bits.
bool isAmount(const std::string& value);

}  // namespace stablecoin_module::private_path
