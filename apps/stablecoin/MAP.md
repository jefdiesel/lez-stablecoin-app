# RFP-033 against the code: what exists, what is missing, what this version covers

Baseline: lez-programs at `22305f1`, `stablecoin_module` 0.3.0, `lez_core` 0.8.1
at commit `c4a403de`, LEZ v0.4.1.

"Covered" says what this version sets out to cover. **Yes** means the whole item,
**Part** names what is left out, **No** means nothing is shown for it. What was
actually tested is recorded in the README, not here.

## Facts from the program that shape the app

1. **The price of the collateral is not in the health check.** A position is
   healthy when `collateral >= debt x redemption price x minimum ratio`, all in
   protocol units. The market price of the collateral appears nowhere in it. The
   stablecoin's market price works through a detour: the protocol compares it with
   the redemption price to set the redemption rate, and that rate moves the
   redemption price. What can take a position below its minimum: the stability fee,
   a rising redemption price, the administrator (a higher minimum or fee, other
   controller gains, another price feed), and the borrower's own withdraw or mint.
2. **The program at this commit has no liquidation.** RFP-014 adds it, in a program
   of its own next to a changed stablecoin program. Whether a stablecoin takes
   liquidations stands in its engine, and the app says which it is.
3. **A stale price feed rejects no borrower action, but it stops the redemption
   price.** `UpdateRedemptionRate` and `RefreshGlobals` read the feed. Without a
   usable price the first is rejected and the second only charges the fee. The
   redemption price then keeps moving at the last rate for seven days and stops.
   That matters most while it falls: a falling price holds a ratio up, and once it
   stops, only the fee is left. The app explains this and disables nothing.
4. **Frozen rejects three things:** opening, minting, and withdrawing while there
   is debt. Depositing, repaying, withdrawing without debt and closing still work.
5. **One operation is one transaction.** Open and mint, and repay, withdraw and
   close, cannot be atomic. The app runs them as a sequence that can stop halfway
   and be resumed, and shows how far it got.
6. **Repaying in full costs more than was minted,** because the fee accrues and
   debt rounds up. A borrower who holds only what they minted is short.
7. **A partial repayment can be refused** when it would leave debt under the
   protocol's minimum.
8. **Fee and redemption price each stop moving seven days after their last update**
   until somebody sends one. Anybody can advance the fee. The redemption price also
   needs a usable feed. A projection beyond seven days has to assume something.
9. **The token program stores no decimals.** Amounts are whole base units.
10. **A stablecoin holding must exist before minting to it.** That is a separate
    transaction. `stablecoin_module` makes it too (DECISIONS 80).

## The 11 numbered items

| # | What `stablecoin_module` already gives | What is missing | Covered |
|---|---|---|---|
| 01 Operations and maximums | `openPosition`, deposit, withdraw, mint, repay, close, one transaction each | Maximum withdraw and mint; open with mint as one flow; creating the stablecoin holding; the private path | **Yes.** From and to private accounts by default, on a public owner account made for the position |
| 02 Repay in full and close | Repay accepts a maximum and burns at most the debt; `closePosition` for an empty position | One action for the three steps; the amount needed at inclusion; resuming after an interruption | **Yes,** as a resumable sequence, not atomically |
| 03 List of positions | Reads one position when given its owner; health as yes or no | Finding positions; ratio and margin as numbers; the private path | **Yes,** for the accounts of the open wallet |
| 04 Recovery from seed | Nothing | All of it | **Part.** The wallet is made again from its phrase in the app, and the positions are found from the chain alone. The wallet's tree doesn't take the program's address as an input, as RFP-013 asks. An interrupted search starts over. Done once on the public testnet: a fresh folder and the phrase alone gave the same position and balances |
| 05 Protocol state | Parameters, accumulator, redemption price and rate, frozen flag; market price inside the rate quote | Annualised rate and fee; feed age while the feed is fresh; explanations | **Yes** |
| 06 Preview | Nothing. Plans are built without telling the caller the result | Preview for each operation; price at the minimum; fee estimate; the snapshot it is for | **Part.** Redone at the click, and shown again if it changed. The fee is for the whole sequence: the first transaction is tried out, the others are worked out from its fee and the gas each took on the testnet |
| 07 Projection | Current state at the clock account's time only | Projection over a horizon; time until the minimum | **Yes.** Rates constant; a falling redemption price is not counted on past its seven days |
| 08 Risk display and warning | Healthy or not, no numbers | Ratio, minimum, margin; configurable warning margin and its default | **Yes.** Never the word "safe": the distance to the minimum is named instead |
| 09 Errors, simulation, reverts | Named errors while a plan is built. The wallet simulates before it submits and refuses what would revert, but says only "FFI error 26" | The rule behind that number; an included revert; a transaction whose fate is unknown | **Part.** After an error 26 the module repeats the simulation, which names the rule. A dry run before the click covers the first step, the wallet's own simulation the later ones. A rule the program does not name stays a number. Receipts come from the sequencer; without a sequencer that gives them, the outcome is reported as unknown |
| 10 Liquidated position | Nothing. RFP-014's `liquidation_module` reads auctions and claims | Finding the auctions of this wallet's own positions; the claim from here; what to say when that module is missing | **Yes, where RFP-014's module is installed** and set to this stablecoin. What was seized, the debt cleared, the liquidator's reward, what was sold and returned or can be claimed, and the claim. The program has no fixed penalty: what the buyers' discount cost isn't on the chain, and the app says so. Where that module is missing or hasn't read every block, closing an empty position takes a second yes; the claim still works afterwards |
| 11 Tests | Unit tests and a journey test against a wallet double | UI tests; tests against a sequencer | **Part.** On a local chain, in Basecamp: open, mint, repay in full and close, deposit, partial repayment and withdrawal, the limits and one unit past them, the same actions with debts of 1,000,000,000 and more, each clicked four blocks after its preview, a first mint without a token account. Interruptions: another client before the click, between closing steps and with the same fee payer, an included revert, a paused sequencer, one that lost its queue, a restarted app, a connection that keeps failing, a fee that starts again before the block, a network that makes no block for half an hour. On doubles only: damaged or unreadable notes, two running copies, another network. Recovery on a local chain with stand-in proofs: 22 positions opened, 3 closed, accounts skipped between them and one opening cut off; a new wallet from the phrase alone showed the same 19. On the public testnet: one loan, and one position from private accounts with real proofs: [`TESTNET.md`](TESTNET.md) |

## Not in this version, and what each needs

| Left out | Needs |
|---|---|
| Positions *on* a private account | Out of scope on purpose. The program accepts one, but nobody else can reach it, so it could never be liquidated. The app offers public owner accounts only and says why |
| History | An open question of the RFP, answered in [`DECISIONS.md`](DECISIONS.md) (78): an indexer, or a scan of the whole chain. The sequencer has no query by account |
| CI, catalogue, a testnet release, usability rounds | Standard deliverables of the RFP, not part of this version |
| Privacy document | [`PRIVACY.md`](PRIVACY.md): each operation on both ways, the node, what depends on the app. The public way is described, not measured |

## The biggest gaps

1. No history. Liquidated positions need RFP-014's module on the device.
2. Recovery relies on the wallet's own account tree, which every client of `lez_core` shares but
   which doesn't know about this program.
3. Atomic "repay and close" is not possible with the program as it is. Making it
   one transaction needs a new instruction in the program.
