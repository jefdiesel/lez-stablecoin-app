# RFP-033 against the code: what exists, what is missing, what the demo covers

Baseline: lez-programs at `22305f1`, `stablecoin_module` 0.3.0, `lez_core` 0.8.1
at commit `c4a403de`, LEZ v0.4.1.

"Demo" says what this branch sets out to cover. **Yes** means the whole item,
**Part** names what is left out, **No** means nothing is shown for it. What was
actually tested is recorded in the README, not here.

## Facts from the program that shape the app

1. **The price of the collateral is not in the health check.** A position is
   healthy when `collateral >= debt x redemption price x minimum ratio`, all in
   protocol units. A market move does not by itself make a position unhealthy.
   These do: the stability fee, a rising redemption price, the administrator
   raising the minimum, and the borrower's own withdraw or mint.
2. **There is no liquidation yet.** A position below the minimum cannot be seized
   by the program at this commit. RFP-014 adds that. The app says so, and does
   not describe the missing step as if it ran today.
3. **A stale price feed rejects no borrower action.** Only
   `UpdateRedemptionRate` reads the feed. The app explains a stale feed and
   disables nothing because of it.
4. **Frozen rejects three things:** opening, minting, and withdrawing while there
   is debt. Depositing, repaying, withdrawing without debt and closing still work.
5. **One operation is one transaction.** Open and mint, and repay, withdraw and
   close, cannot be atomic. The app runs them as a sequence that can stop halfway
   and be resumed, and shows how far it got.
6. **Repaying in full costs more than was minted,** because the fee accrues and
   debt rounds up. A borrower who holds only what they minted is short.
7. **A partial repayment can be refused** when it would leave debt under the
   protocol's minimum.
8. **Fee and redemption price stop moving seven days after the last update**
   until somebody sends one. A projection beyond seven days has to assume updates.
9. **The token program stores no decimals.** Amounts are whole base units.
10. **A stablecoin holding must exist before minting to it.** That is a separate
    `token_module` transaction.

## The 11 numbered items

| # | What `stablecoin_module` already gives | What is missing | Demo |
|---|---|---|---|
| 01 Operations and maximums | `openPosition`, deposit, withdraw, mint, repay, close, one transaction each | Maximum withdraw and mint; open with mint as one flow; creating the stablecoin holding; the private path | **Part.** Public owner accounts only |
| 02 Repay in full and close | Repay accepts a maximum and burns at most the debt; `closePosition` for an empty position | One action for the three steps; the amount needed at inclusion; resuming after an interruption | **Yes,** as a resumable sequence, not atomically |
| 03 List of positions | Reads one position when given its owner; health as yes or no | Finding positions; ratio and margin as numbers; the private path | **Part.** Public accounts of the open wallet |
| 04 Recovery from seed | Nothing | All of it | **No** |
| 05 Protocol state | Parameters, accumulator, redemption price and rate, frozen flag; market price inside the rate quote | Annualised rate and fee; feed age while the feed is fresh; explanations | **Yes** |
| 06 Preview | Nothing. Plans are built without telling the caller the result | Preview for each operation; price at the minimum; fee estimate; the snapshot it is for | **Yes.** The fee is for the first transaction of a sequence. None is shown when that first one creates the stablecoin holding |
| 07 Projection | Current state at the clock account's time only | Projection over a horizon; time until the minimum | **Yes** |
| 08 Risk display and warning | Healthy or not, no numbers | Ratio, minimum, margin; configurable warning margin and its default | **Yes** |
| 09 Errors, simulation, reverts | Named errors while a plan is built. The wallet simulates before it submits | The wallet's reason is dropped (`wallet_submission_failed`); nothing reports an included revert | **Part.** Reason passed through; receipts read from the sequencer; view re-read after each step |
| 10 Liquidated position | Nothing, and the program has no liquidation | All of it | **No** |
| 11 Tests | Unit tests and a journey test against a wallet double | UI tests; tests against a sequencer | **Part.** Open, mint, repay in full and close. Also deposit, partial repayment and withdrawal, and the limits. No recovery test |

## Not in the demo, and what each needs

| Left out | Needs |
|---|---|
| Private path (01, 03) | RFP-013's design: a new public owner account for each position, funded from a private account through `lez_core`'s private transfers, with proceeds returned the same way. Needs proving time in the flow and the privacy document of deliverable 11 |
| Positions *on* a private account | Out of scope on purpose. The program accepts one, but nobody else can reach it, so it could never be liquidated. The app offers public owner accounts only and says why |
| Recovery from seed (04) | A fixed derivation rule for owner accounts shared by every client of the core module, and a scan with a stated gap limit. `lez_core` lists accounts the wallet already knows; it does not search the chain |
| History | An indexer, or a local journal kept by the module. The sequencer has no query by account |
| Liquidated position (10) | The RFP-014 programs: the liquidation record, the penalty, and the claim instruction |
| CI, catalogue, testnet, usability rounds, privacy document | Standard deliverables of the RFP, not of this demo |

## The biggest gaps

1. The private path is half of the RFP, and nothing for it exists in the module.
2. Recovery from seed needs a rule all clients agree on, so it is a core module
   decision and not a screen.
3. Atomic "repay and close" is not possible with the program as it is. Making it
   one transaction needs a new instruction in the program.
