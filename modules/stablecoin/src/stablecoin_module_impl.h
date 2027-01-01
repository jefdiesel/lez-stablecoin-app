#pragma once

#include <chrono>
#include <initializer_list>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <logos_json.h>
#include <logos_module_context.h>

#include "private_actions.h"

// Universal Logos core module for the LEZ Stablecoin Program. Rust
// stablecoin_ffi owns typed codecs, PDA derivation, validation, and message
// serialization. This Qt-free adapter owns live reads and wallet submission.
class StablecoinModuleImpl : public LogosModuleContext {
public:
    StablecoinModuleImpl() = default;
    ~StablecoinModuleImpl() = default;

    /// Resolve the deployed program, engine, surplus, token definition and clock.
    LogosMap programInfo();

    /// Read the configured roles, asset pair, fee and borrowing limits from the engine.
    LogosMap protocolParameters();

    /// Read the stored fee accumulator and total normalized debt.
    LogosMap stabilityFeeAccumulator();

    /// Read the owner's stablecoin actor and derive its collateral vault.
    LogosMap positionAccount(const LogosMap& request);

    /// Read the stored redemption price, rate and controller state.
    LogosMap redemptionPriceState();

    /// Project the current fee accumulator and redemption price at the LEZ clock.
    LogosMap currentGlobalState();

    /// Project the collateral requirement and nominal debt for an owner.
    LogosMap positionHealth(const LogosMap& request);

    /// Quote the next controller update and return any timing or oracle blockers.
    LogosMap redemptionRateUpdateQuote();

    /// Accrue fees at the engine. The wallet signs for the fee payer.
    LogosMap accrueStabilityFee(const std::string& caller_id, const std::string& fee_payer_id);

    /// Request a controller update using the bound price actor's on-chain reply.
    LogosMap updateRedemptionRate(const std::string& caller_id, const std::string& fee_payer_id);

    /// Accrue fees and consult the bound oracle when its actor is available.
    LogosMap refreshGlobals(const std::string& caller_id, const std::string& fee_payer_id);

    /// Create the engine and token actors with the program account as signer.
    LogosMap initializeProgram(const LogosMap& request);

    /// Open a position on the owner account, optionally transferring initial collateral.
    LogosMap openPosition(const LogosMap& request);

    /// Transfer collateral from a signed source holding into the position vault.
    LogosMap depositCollateral(const LogosMap& request);

    /// Burn up to the requested amount from a signed stablecoin holding.
    LogosMap repayDebt(const LogosMap& request);

    /// Transfer collateral from the vault to the specified holding.
    LogosMap withdrawCollateral(const LogosMap& request);

    /// Mint stablecoins to the specified holding against the position.
    LogosMap generateDebt(const LogosMap& request);

    /// Clear the owner's position after its debt and collateral reach zero.
    LogosMap closePosition(const LogosMap& request);

    /// Accrue at the current rate, then set the new rate.
    LogosMap setStabilityFeePerMillisecond(const LogosMap& request);

    /// Set the minimum collateralization ratio.
    LogosMap setMinimumCollateralizationRatio(const LogosMap& request);

    /// Set the minimum position debt and aggregate debt ceiling together.
    LogosMap setDebtLimits(const LogosMap& request);

    /// Set the proportional and integral gains together.
    LogosMap setControllerGains(const LogosMap& request);

    /// Set the minimum controller interval and maximum oracle age.
    LogosMap setTimingParameters(const LogosMap& request);

    /// Transfer the admin role to the specified account.
    LogosMap setAdmin(const LogosMap& request);

    /// Set the account authorized to freeze the protocol.
    LogosMap setFreezeAuthority(const LogosMap& request);

    /// Bind the market price oracle by account and program.
    LogosMap setMarketPriceOracle(const LogosMap& request);

    /// Freeze the protocol using the configured freeze authority.
    LogosMap freeze(const LogosMap& request);

    /// Unfreeze the protocol using the configured freeze authority.
    LogosMap unfreeze(const LogosMap& request);

    /// Protocol state for display: yearly rates, price feed age, limits and which actions are blocked.
    LogosMap protocolState();

    /// List every position on a public account of the open wallet, each as positionOverview returns it.
    LogosMap positions(const LogosMap& request);

    /// One position: ratio, margin, maximum withdraw and mint, cost of a full repayment, blocked actions.
    LogosMap positionOverview(const LogosMap& request);

    /// Before and after one operation (open, deposit, withdraw, mint, repay) with the rule it would break.
    LogosMap previewOperation(const LogosMap& request);

    /// The ratio over horizonMilliseconds at the current rates, with the time until the minimum.
    LogosMap projectPosition(const LogosMap& request);

    /// Submit the next transaction of repaying in full, withdrawing all and closing; step is done at the end.
    /// Sends nothing and returns position_changed if it isn't expectedStep or would cost more than maximumBurn.
    LogosMap repayAndCloseStep(const LogosMap& request);

    /// The wallet's public accounts that hold the protocol's collateral or its stablecoin, each with its balance.
    /// unreadAccounts names those that could not be read: while it isn't empty, a holding can be missing here.
    LogosMap tokenHoldings();

    /// What the wallet's private accounts hold: the native token, collateral and stablecoins. With accountIds, what
    /// those accounts hold instead, public or private. Private ones are as the wallet last synced them.
    LogosMap accountFunds(const LogosMap& request);

    /// Make accountId able to hold the asset, collateral or stablecoin. With a private account this is proven here and
    /// names nothing but the token.
    LogosMap prepareHolding(const LogosMap& request);

    /// Send amount of the asset (native, collateral or stablecoin) from fromId to toId. If either is private the
    /// transaction is proven here, which takes minutes. A private sender isn't named; a private recipient is.
    /// With maximumFee, here as in every call that is proven: refused with fee_rose before the proof if the network
    /// sets aside more.
    LogosMap transferFunds(const LogosMap& request);

    /// Catch up with the chain, so that private accounts are read as they are now.
    LogosMap syncPrivateAccounts();

    /// The current nonce of each of accountIds. A transaction a signer sent at that nonce or later is not included yet.
    LogosMap accountNonces(const LogosMap& request);

    /// Whether a transaction is pending, applied or reverted, and the fee it paid.
    LogosMap transactionStatus(const LogosMap& request);

    /// What became of a private transaction that was requested with this submissionId: state is working while it is
    /// being made, else ended with the answer it got, or the one it would have got if nobody waited for it any more.
    /// Known until the module is started again. With answerAtOnce a request for a private transaction doesn't wait for
    /// the proof: it is tried out, started, and answered with the state working. Until it has ended this call alone
    /// answers, and every other says wallet_busy at once.
    LogosMap submissionState(const LogosMap& request);

    /// Which accounts this device noted for the private positions of ownerIds, by owner: till, coins, back and change,
    /// what was begun last (goal) and an actionId that isn't finished. Owners without a note are left out, and with
    /// notesLost that says nothing about them.
    LogosMap privateAccounts(const LogosMap& request);

    /// What an operation from private accounts takes, before anything is made or sent: its steps, the fee (estimatedFee
    /// for one, fees for all), what is set aside, what leaves private accounts and what then stays. operation is open,
    /// deposit, withdraw, mint, repay, close, hide or claim, with ownerId and the amounts as for the public calls.
    LogosMap previewPrivate(const LogosMap& request);

    /// Note an operation from private accounts and the accounts it uses, and return its actionId. Sends nothing.
    /// agreedFee has estimatedFee, setAside and transactions as the preview gave them: fee_rose if it is more by now.
    LogosMap startPrivate(const LogosMap& request);

    /// Make and send the next transaction of an action, or say why not. It returns when the proof has begun: state is
    /// working, waiting (for a block), unknown (it may have been sent), or done. Safe to call again at any time: while
    /// one transaction is out no other is made, and the answer is about that one. askAgain means that the node is behind.
    LogosMap nextPrivateStep(const LogosMap& request);

    /// Where an action stands, without sending anything.
    LogosMap privateAction(const LogosMap& request);

    /// What private accounts hold (native, collateral, stablecoin), what was begun and isn't finished, and what public
    /// accounts hold that may belong to a private position. positions, if the caller has just read them, saves a read.
    /// Private accounts are as the wallet last synced them: syncPrivateAccounts first.
    LogosMap unfinishedPrivate(const LogosMap& request);

    /// Go on with what was begun last for ownerId, from what the chain shows. Without agreedFee only the preview, with
    /// it an actionId as from startPrivate.
    LogosMap resumePrivate(const LogosMap& request);

    /// Bring what public accounts of ownerId's position still hold to private accounts, all of it or the assets named.
    /// Without agreedFee only the preview, with it an actionId.
    LogosMap returnPrivate(const LogosMap& request);

    /// Forget what was begun for ownerId and isn't wanted any more. Not while a transaction of it is out.
    LogosMap dismissPrivate(const LogosMap& request);

    /// Whether the accounts of a public operation (feePayerId, ownerId, holdings) have to do with a private position:
    /// use is fine, private, may_be_private or unknown, with the accounts it is about. unknown is not a no.
    LogosMap checkPublicUse(const LogosMap& request);

    /// The person uses accountIds in public from now on, and isn't asked about them again.
    LogosMap agreePublicUse(const LogosMap& request);

private:
    using Operation = char* (*)(const char*);
    enum class Read {
        Engine, Position, WithdrawalTransfer, CollateralHolding, StablecoinHolding,
        StablecoinDefinition, CollateralDefinition, ConfiguredOracle, InitialOracle,
        ReplacementOracle, Clock, OptionalHoldings
    };

    std::vector<std::uint8_t> loadStablecoinBinary() const;
    nlohmann::json stablecoinProgramInfo(std::string& error);
    std::string normalizeAccountId(const std::string& id);
    bool requireWalletSigners(const std::vector<std::string>& signer_ids, std::string& error);
    nlohmann::json readPublicAccount(const std::string& account_id);
    // From the wallet if it is a private account of it, else from the chain.
    nlohmann::json readAccount(const std::string& account_id);
    // The wallet's private accounts, as it last listed them for this call.
    std::optional<std::set<std::string>> walletPrivateAccounts();
    // Before a private transaction is planned: the wallet knows a private account only as of the
    // last block it read. False when one is named and the wallet can't catch up.
    bool caughtUpFor(const LogosMap& request);
    LogosMap moveFunds(Operation op, const LogosMap& request, std::initializer_list<const char*> accounts);
    LogosMap invoke(Operation op, const LogosMap& input, std::initializer_list<Read> reads,
                    const char* result_key = nullptr, bool submit = true);
    LogosMap nonceStands(const LogosMap& request);
    LogosMap submitPlan(const nlohmann::json& plan, const std::string& program,
                        const std::string& fee_payer, const LogosMap& request, bool dry_run,
                        std::chrono::steady_clock::time_point deadline);
    // The same with private accounts in it: run and proven on this device.
    LogosMap submitPrivatePlan(nlohmann::json plan, const std::set<std::string>& private_ids,
                               const std::string& payer, const LogosMap& request, bool dry_run,
                               std::chrono::steady_clock::time_point deadline);
    // The same, and remembers under the request's submissionId what becomes of it.
    LogosMap submitRemembered(const nlohmann::json& plan, const std::set<std::string>& private_ids,
                              const std::string& payer, const LogosMap& request, bool dry_run,
                              std::chrono::steady_clock::time_point deadline);
    // The bytes of a deployed program, empty if they can't be had.
    std::vector<std::uint8_t> programBinary(const std::string& program_id, std::string& error);
    std::string sequencerEndpoint();

    // By program id: the header it was loaded for, and its bytes.
    std::map<std::string, std::pair<std::string, std::vector<std::uint8_t>>> programs_;
    bool programInfoResolved_ = false;
    // By submissionId, and in which order they came.
    std::map<std::string, std::shared_ptr<nlohmann::json>> submissions_;
    // The one the wallet is proving, or proved last, for somebody who didn't wait for it.
    std::shared_ptr<nlohmann::json> proving_;
    bool proving() const;
    // The same, and looks whether the wallet is still there.
    bool walletBusy() noexcept;
    std::shared_ptr<bool> wallet_looked_for_ = std::make_shared<bool>(false);
    std::vector<std::string> submission_order_;

    stablecoin_module::private_actions::Actions& privateActions();
    stablecoin_module::private_notes::Notes privateNotes();
    std::unique_ptr<stablecoin_module::private_actions::Actions> private_actions_;
    // Hex to base58, and the chain a node was on when it was last asked.
    std::map<std::string, std::string> spelled_;
    struct { std::string node, id; std::chrono::steady_clock::time_point until; } chain_;
    std::string programInfoJson_;
};
