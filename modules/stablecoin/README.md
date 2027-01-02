# Stablecoin core module

`stablecoin_module` 0.3 exposes the LEZ 0.4 stablecoin program to Logos applications through `lez_core` 0.8.1 at [`c4a403de`](https://github.com/logos-blockchain/logos-execution-zone-module/commit/c4a403de2e8a9eb5b02e51890090b636740956d3), the revision `flake.nix` pins. An earlier 0.8.1 build reports the same version but drops actor authorization, so a transaction that needs an account's authorization reverts. The C++ adapter reads public accounts and submits transactions through the connected wallet. Its Rust library, `stablecoin_ffi`, selects the actor state for each program, derives addresses, checks requests and encodes the Borsh `stablecoin_core::Message`.

## Connect to a deployment

Set `STABLECOIN_PROGRAM_ID` on the module host to the deployed program **account address**, in base58 or 64-character hex. Optionally set `STABLECOIN_PROGRAM_BIN` to the deployable binary. On discovery the module checks its RISC Zero ImageID against the program loader's header at that address. A missing header returns `program_header_unavailable`. Different bytecode returns `program_binary_mismatch`. Set `STABLECOIN_DEBUG=1` for adapter diagnostics.

For local TWAP price previews, set `TWAP_ORACLE_PROGRAM_ID` on the module host to the deployed TWAP program's header account address in base58 or 64-character hex. The module interprets storage as TWAP only for that producer. With this setting unset, all producers use on-chain price reads. Direct Rust and C FFI clients can supply the same trusted program address as the optional `twapOracleProgramId` field in lowercase hex.

A private transaction runs its programs on this device, so the module reads their code from the chain. The header that names a program's image comes from the same node as the code. The module therefore knows the images of the stablecoin and the token program of the public testnet from [`DEPLOYMENTS.md`](../../DEPLOYMENTS.md) and refuses any other with `program_not_the_pinned_one`. If the administrator replaces one of these programs, private transactions stop until the module has its new image. The host can name images itself in `STABLECOIN_PROGRAM_IMAGES`: `address=image`, both in hex, separated by commas. The address can also be in base58. A program without a known image isn't run: `program_not_known`. That comes before anything is sent, from the preview on. The network's clock has the same address everywhere and a build of its own on each network. The module knows the one of the public testnet (1 January 2027) and the one of LEZ v0.4.1, which a local chain runs. If a network has another, minting and withdrawing from private accounts stop with `clock_not_known` before anything is sent, until the module or `STABLECOIN_PROGRAM_IMAGES` names its image. An entry there replaces the known ones. The public testnet's stablecoin is also tied to its token program, for public transactions too.

`programInfo()` returns `programId`, `engineId`, `stablecoinDefinitionId`, `surplusHoldingId` and `clockId`. Each has a lowercase hexadecimal companion, such as `engineIdHex`. `imageIdHex` is empty unless a binary was checked.

## Changes for 0.4 callers

- Protocol parameters, fee accrual and redemption state share a single stablecoin engine actor. The three read methods below return views of that actor. Use `engineId` for its account address.
- Each owner account has one position per stablecoin program. `positionId` equals `ownerId`. The module derives the collateral vault from the program and owner. Omit `positionNonce`. The legacy decimal string `"0"` also works. Any nonzero selector returns `bad_request`.
- The token definition and surplus holding are token-program actors at addresses derived from the stablecoin program. Supply references use `stablecoinDefinitionId` and fee proceeds go to `surplusHoldingId`.
- Use the actor-based program deployment with this module. Accounts from the earlier singleton and nonce-based layout require their matching client.

## Read methods

All methods return a map with `status` and `error`. Success has `status: "ok"` and an empty error string. Failure has `status: "error"` and a stable error code. Token amounts and timestamps are returned as decimal strings. Rates, prices and ratios use the program's fixed-point scale of 10²⁷. Debt limits are raw token amounts.

| Method | Result |
| --- | --- |
| `protocolParameters()` | `protocolParameters` contains roles, program and asset IDs, fees, collateral ratio, controller gains and timing, debt limits and freeze status. |
| `stabilityFeeAccumulator()` | `stabilityFeeAccumulator` contains stored accumulated rate, last accrual timestamp and total normalized debt. |
| `redemptionPriceState()` | `redemptionPriceState` contains stored price, rate per millisecond, integral term and last update timestamp. |
| `currentGlobalState()` | `currentGlobalState` contains the engine's anchors and their projections to the LEZ clock timestamp `projectedAt`. |
| `positionAccount({ownerId})` | `position` contains owner, position and vault IDs, collateral and normalized debt. A missing position returns `not_found` with its derived identity. |
| `positionHealth({ownerId})` | Returns projected debt, collateral value, required collateral, `isCollateralized` and `requirementSaturated` at the top level. |
| `redemptionRateUpdateQuote()` | Returns `canSubmit`, the current and market prices, prospective controller outputs and any blockers in `errors`. |

A custom producer can answer `ReadPrice` on an existing public account even if it stores no data there. For these producers, the quote includes an `oracle_quote_unavailable` warning. The market price, next redemption rate and next integral term are null. The current redemption price still comes from the engine and clock. When the update interval has elapsed, `canSubmit` is true and `code` is `oracle_quote_unavailable`. Before then, `canSubmit` is false and `code` is `blocked`.

A public account can contain several actors. The module selects the configured program's state for each read. If the wallet returns an empty reply, the module asks the sequencer to confirm that the account is missing. A failed read returns `account_read_failed`. Direct FFI clients can set `account.exists` to distinguish a present account with zero nonce and no actor data from a missing account.

When `lez_core` runs a local sequencer, set `STABLECOIN_SEQUENCER_RPC_URL` on the module host to the endpoint of the sequencer that the wallet uses. The default embedded endpoint is `http://127.0.0.1:3040`. A wallet opened with `force_rpc` uses its configured RPC endpoint instead. The setting takes priority for all retries. Without it, the module uses the wallet configuration only when there is no local sequencer. An unopened or unresponsive wallet returns `account_read_failed`.

The module uses the system trust store for HTTPS. For Basic Auth, it reads `wallet_config.json` from `LEE_WALLET_HOME_DIR` or the default `~/.lee/wallet`. For a custom config file, set `STABLECOIN_WALLET_CONFIG` on the module host to that file. The module sends the configured credentials only to the sequencer URL in that file.

### Reads for borrower applications

These methods answer what an application would otherwise calculate itself. They use the program's own arithmetic from `stablecoin_core`. Every amount, ratio and time is a decimal string, and names ending in `Text` or `Percent` are ready to show. Ratios round down, and debt, the redemption price, the minimum and the fee round up, so a position never looks safer than it is.

| Method | Result |
| --- | --- |
| `protocolState()` | `protocol`: redemption price, its rate and the stability fee as yearly percentages, minimum ratio, debt limits, freeze status, the price feed's age and state (`fresh`, `stale`, `future`, `zero`, `unavailable`, `unknown`), and whether opening is allowed. `liquidation` is null for a stablecoin that takes no liquidations; else the account, program and ratio its engine is set to, for good. |
| `positions({warningMargin?})` | `positions`: one overview for each public wallet account that owns a position. `unreadAccounts` lists accounts that could not be read. |
| `positionOverview({ownerId, warningMargin?, allowanceMilliseconds?})` | `position`: ratio, minimum, margin, the redemption price at which it reaches the minimum, the largest withdrawal and mint, the cost of a full repayment, and which actions the program rejects, each with a reason. |
| `previewOperation({operation, ownerId, collateralAmount?, stablecoinAmount?, userCollateralHoldingId?, userStablecoinHoldingId?, warningMargin?})` | `preview`: the position before and after, whether it is allowed, the violated rule, and the shortfall. `operation` is `open`, `deposit`, `withdraw`, `mint` or `repay`. |
| `projectPosition({ownerId, horizonMilliseconds, samples?})` | `projection`: the ratio over the horizon at the current rates, and the time until the minimum. Both rates stay as they are; a falling redemption price stops at the end of its seven-day window, because moving it again takes a usable feed. Searches ten years. |
| `tokenHoldings()` | `collateral` and `stablecoin`: `{accountId, balance}` for each public wallet account that holds one. `unreadAccounts` names those that couldn't be read. While it isn't empty the lists can be incomplete, so don't conclude from them that a wallet has no account for a token. |
| `accountNonces({accountIds})` | `nonces`: hex account id to nonce. A transaction is good for one nonce of each signer. |
| `transactionStatus({transactionId})` | `transactionStatus` is `pending`, `applied` or `reverted`, with `feePaid`. It needs a sequencer endpoint. Without one it returns `receipt_unavailable`. |
| `submissionState({submissionId})` | For a private transaction that was requested with a `submissionId` of your choice: `state` is `working` while the proof is being made, then `ended` with `result`, the answer the request got. Ask it when your app was closed in the middle. The module knows its last 32 until it is started again, else `submission_not_found`. A `submissionId` is good for one request. With `answerAtOnce: true` the request itself returns `state: working` as soon as the proof has begun. Until it ends, only this method answers, and every other says `wallet_busy` at once. If the wallet's process ends meanwhile, the state ends with `submission_unknown` the next time somebody asks: the transaction may have been sent. |

**From private accounts**

These do a whole operation from private accounts, so that an app needs no order of steps of its own. The position gets a public account of its own, and the money goes back only to private accounts of the open wallet.

| Call | What it gives |
|---|---|
| `previewPrivate({operation, ownerId, …})` | `steps` (`name`, `proof`), `estimatedFee` for one transaction, `fees` for all, `setAside`, `leaves` and `stays`, or why it can't be done. `operation` is `open`, `deposit`, `withdraw`, `mint`, `repay`, `close`, `hide` or `claim`, with `collateralAmount`, `stablecoinAmount` and, for closing, `maximumBurn`. Nothing is sent. Only for `hide` in a wallet without any private account is one made. `hide` takes `assets`, moves all of the account's `collateral` and `stablecoin`, and `nativeAmount` of its `native` if that is given. An amount is a whole number in digits, up to 128 bits. Any other text, and an amount that the operation doesn't take, unless it is zero, is a `bad_request`. |
| `startPrivate({…, agreedFee})` | Makes the accounts it needs, writes the action down and gives its `actionId`. Sends nothing. `agreedFee` is the preview: if it costs over a quarter more by now, `fee_rose`. |
| `nextPrivateStep({actionId})` | Makes and sends one transaction. `state` is `working` while it is proven, `waiting` for its block, `unknown` if it may have been sent, and `done` at the end. `unsure` also ends it: the last transaction is no longer waiting, and nobody can say whether it went through or another one took its place, so look at the position. Call it until one of these two. While one transaction is out it makes no other, so it is safe to call twice and after a crash. `onlyCheck` looks whether the next one still holds and sends nothing, `submissionId` names the submission, and with `step` only that one is sent. With `askAgain` the node is behind: ask a little later. |
| `privateAction({actionId})` | The same, without sending. Also answers during a proof. |
| `unfinishedPrivate({})` | What was begun and isn't finished, what private accounts hold, and what public ones hold that may belong to a private position. Private accounts are as the wallet last read them: call `syncPrivateAccounts` first. |
| `resumePrivate({ownerId, agreedFee})` | Goes on with an opening or a closing from what the chain shows. Without `agreedFee` the preview. |
| `returnPrivate({ownerId, assets, agreedFee})` | Brings what the position's public accounts hold back to private ones. Without `agreedFee` the preview. |
| `dismissPrivate({ownerId})` | Forgets what was begun. Not while a transaction of it is out. |
| `privateAccounts({ownerIds})` | The accounts noted for these positions. |
| `checkPublicUse({operation, ownerId, feePayerId, …})` | `use`: `fine`, `private`, `may_be_private` or `unknown`, with the accounts it is about. Ask it before a public operation. `unknown` is not a no. |
| `agreePublicUse({accountIds})` | The person was asked and uses these in public. |

An `unknown` transaction can be given up with `giveUpLast: true` in `startPrivate`. The new one is sent only while the position's account still has the nonce of the first, which is read again right before the wallet makes it; otherwise `earlier_went_first`. Then only one of the two can go through. A gap of moments stays, because the wallet picks the nonce itself and can't be told one. `placeTaken` says that another transaction of that account has gone through, or this one has and its receipt is late: nothing is left to wait for, and `startPrivate` goes on from what the chain shows. What a private payer is charged has no hard limit once its proof has begun. A step without a proof is paid by the position's own account, which holds no more than it was given for fees.

The notes are one file per program and chain in the module's own folder. They name accounts and amounts, never a phrase, a key or a password. Without them a position is found all the same, and is called `may_be_private`.


A position's debt comes as `debt` (fixed point, exact, what the program's collateral check uses), `debtText` (the same, rounded up to a millionth) and `debtAmount` (the whole units it costs to clear it). Show `debtText` beside the ratio: the ratio doesn't follow from `debtAmount`.

`warningMargin` is fixed point: 10²⁵ is one percentage point above the minimum, and the default is 20 points. Two times keep an amount valid. A preview, asked with `allowanceMilliseconds` (fifteen minutes by default), must still hold that long from now, because the transaction waits for a block. Now is the later of the last block's time and this device's, because the chain's clock stands still while the network pauses; a device clock counts for at most a day ahead of the last block, and one that is behind doesn't count. An amount an overview or an opening preview offers holds twice as long from the moment it was offered, so that it still passes when it is previewed and sent some blocks later. The answer's own `allowanceMilliseconds` says how long: half an hour by default. Maximums come as `exact`, true at the snapshot, and `suggested`, still true at the end of that time. `withMargin` still leaves `warningMargin` above the minimum then, and `repay.fullWithAllowance` still clears the debt. Authorising that much costs nothing: the program burns only the debt at inclusion. Name `suggested` as the limit and suggest `withMargin`: at the limit the fee alone soon takes the position below the minimum. A preview that passes now but not after the allowance has `violationLater`: sending it can fail on arrival and still cost the fee.

`positions()` skips private accounts. The program accepts a position on one, but nobody else can reach it, so it could not be liquidated.

## Submit transactions

Every request below requires `feePayerId`, a funded public wallet account. Provide account addresses as base58 or hex. Use decimal strings for amounts and parameters to preserve precision across language boundaries. Successful submission returns `transactionId`. Actor grants and fee payment are independent. The wallet must hold the fee payer and every account whose actor grants authorization.

Add `"dryRun": true` to any request to have the wallet simulate the transaction without sending it. The result has `estimatedFee`, `leastLimit`, `gasPrice`, `wouldRevert` and `revertReason`. With `maximumFee`, a request is tried out first and the public account that pays signs for no more than that. A private account that pays can't sign for a limit: there it is the last check before the proof. A transaction the wallet refuses to send returns `wallet_submission_failed` with the wallet's own `reason`.

These errors say what is known about the transaction:

| Error | Meaning |
| --- | --- |
| `would_revert` | Not sent. The wallet's simulation failed; `reason` has the program's message when a second simulation gives one. |
| `fee_payer_short` | Not sent. The fee payer holds less than the network sets aside for the fee now: its balance is too low, or the price of a fee rose after the estimate. Before a proof this is compared with the highest fee that gets signed, which covers a rise while the proof is made. |
| `fee_rose` | Not sent and not proven. The network now asks for more than the `maximumFee` of the request: for a private transaction what it sets aside, for a public one the lowest limit it accepts. |
| `private_trial_failed` | Not sent and not proven. The wallet tries every private transaction out first, and this one failed without a reason. Most often the private account that pays holds too little. |
| `submission_unknown` | It may have been sent: the call timed out or the network failed. Don't send again before the signers' nonces moved. |

`repayAndCloseStep` takes `expectedStep` and `maximumBurn`. If the position needs another step, or a repayment would burn more, it returns `position_changed` with the `step` it found and sends nothing.

### Initialization

Call `initializeProgram(request)` once per deployment. The program account signs for both its stablecoin and token actors. The program creates the engine, stablecoin definition and surplus holding.

| Request fields | Meaning |
| --- | --- |
| `adminId`, `freezeAuthorityId` | Initial admin and freeze authority. |
| `tokenProgramId`, `collateralDefinitionId` | Token program and existing collateral definition. |
| `marketPriceOracleId`, `marketPriceOracleProgramId` | Bound price account and producer. A TWAP price may quote the stablecoin and collateral in either order. The module reports the market price in collateral per stablecoin. The price actor may be created after initialization. |
| `stablecoinName`, `minimumDebtAmount`, `debtCeiling` | Name in 1–64 UTF-8 bytes, positive debt floor and aggregate ceiling at least equal to the floor. |
| `initialStabilityFeePerMillisecond`, `initialMinimumCollateralizationRatio`, `initialRedemptionPrice` | Fixed-point fee multiplier, minimum collateral ratio and starting price. |
| `initialControllerProportionalGain`, `initialControllerIntegralGain` | Initial controller gains. |
| `minimumMillisecondsBetweenRateUpdates`, `maximumOraclePriceAgeMilliseconds` | Controller interval and maximum observation age, in milliseconds. |

### Positions

Each request includes `ownerId` and `feePayerId`. The owner authorizes its stablecoin actor.

| Method | Additional request fields | Token authorization |
| --- | --- | --- |
| `openPosition` | `initialCollateralAmount`, `userCollateralHoldingId` | Source holding signs for a positive deposit. |
| `depositCollateral` | `amount`, `userCollateralHoldingId` | Source holding signs for a positive deposit. |
| `generateDebt` | `amount`, `userStablecoinHoldingId` | Mints to the destination holding. |
| `repayDebt` | `amount`, `userStablecoinHoldingId` | Source holding authorizes the burn. The amount is a maximum and repayment is capped at outstanding debt. |
| `withdrawCollateral` | `amount`, `userCollateralHoldingId` | The position authorizes its vault to transfer to the destination. |
| `closePosition` | None | Clears the position after recorded collateral and debt reach zero. |
| `repayAndCloseStep` | `userStablecoinHoldingId`, `userCollateralHoldingId` | Reads the position and submits the next of repay, withdraw and close. Returns `step`, and `done` when there is no position left. Call it again after each transaction is applied. |

A withdrawal request can use these fields.

```json
{
  "ownerId": "<owner address>",
  "userCollateralHoldingId": "<destination collateral holding>",
  "amount": "250",
  "feePayerId": "<payer address>"
}
```

### Private accounts

A position belongs to a public account, so that anybody can liquidate it. These methods bring tokens there from private accounts and back, so that the position isn't tied to the other accounts of its owner.

| Method | Request fields | Result |
| --- | --- | --- |
| `accountFunds` | none, or `accountIds` | `accounts`: what the wallet's private accounts hold of the network token, the collateral and the stablecoin; with `accountIds`, what those accounts hold, public or private. Private ones are as the wallet last synced them. |
| `syncPrivateAccounts` | | Reads the blocks since the last sync, so that private accounts are current. A transaction that names a private account does this first, before its plan, its trial and its proof, and is refused with `account_read_failed` if the wallet can't catch up. |
| `prepareHolding` | `accountId`, `asset`, `feePayerId` | Lets the account hold `collateral` or `stablecoin`. |
| `transferFunds` | `fromId`, `toId`, `asset`, `amount`, `signerId`, `feePayerId` | Sends `native`, `collateral` or `stablecoin`. |

`generateDebt` and `withdrawCollateral` also take a private account as the destination, and a private account can be the `feePayerId` of a transaction that is proven.

When a private account takes part, the wallet makes the proof on this device. That takes minutes, and it runs only programs whose image the module knows (`program_not_the_pinned_one`). On the chain, a private account that sends or pays is not named and one that receives is. Amounts, times and public accounts are always shown. Every private way transaction of the stablecoin app is signed by the position's own account, so that its nonce alone says whether it went through.

### Maintenance and administration

`accrueStabilityFee(callerId, feePayerId)`, `updateRedemptionRate(callerId, feePayerId)` and `refreshGlobals(callerId, feePayerId)` use the engine as an unsigned root actor. The first argument remains for compatibility. A strict rate update requires `canSubmit`. The engine validates the producer's reply during execution.

Refresh requests a price from a custom producer whenever its public account exists. For the configured TWAP program, refresh requires a stored price for the correct asset pair. If the account is missing or the configured TWAP has no such price, refresh accrues fees only.

Admin requests include the current `adminId` and `feePayerId`. The admin's stablecoin actor authorizes each change.

| Method | Additional request fields |
| --- | --- |
| `setStabilityFeePerMillisecond` | `newRate`. Accrues fees at the previous rate before applying the change. |
| `setMinimumCollateralizationRatio` | `newRatio` |
| `setDebtLimits` | `minimumDebtAmount`, `debtCeiling` |
| `setControllerGains` | `newProportionalGain`, `newIntegralGain` |
| `setTimingParameters` | `newMinimumMillisecondsBetweenRateUpdates`, `newMaximumOraclePriceAgeMilliseconds` |
| `setAdmin` | `newAdminId` |
| `setFreezeAuthority` | `newFreezeAuthorityId` |
| `setMarketPriceOracle` | `newOracleId`, `newOracleProgramId` |

The admin message `ResetRedemptionRateController` has no module method.

`freeze` and `unfreeze` take `freezeAuthorityId` and `feePayerId`. The configured freeze authority signs the request.

## Build and test

Run from the repository root.

```bash
cargo test -p stablecoin_ffi -p sequencer_reads
RISC0_DEV_MODE=1 cargo test -p integration_tests --test stablecoin module::
nix build .#stablecoin-module .#stablecoin-module-tests -L
```

The integration test submits the module's generated actor grants and message bytes to the deployed test guests. The C++ tests exercise the public module methods through a wallet double linked to the real Rust FFI.

## Before each release

Read every program that the private way runs from the public testnet, by the list this version ships with. It
sends nothing. If a program was replaced there, or the list names a wrong one, it fails here and not for a user
in the middle of an action:

```bash
SEQUENCER=https://testnet.lez.logos.co cargo test -p stablecoin_ffi the_testnets_programs -- --ignored --nocapture
```
