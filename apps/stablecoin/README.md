# Stablecoin UI

A Basecamp app for stablecoin positions: lock collateral, mint against it, see how
close a position is to its minimum, repay, and close. It is a view over
[`stablecoin_module`](../../modules/stablecoin/README.md), which does all the
arithmetic, and lists and creates the wallet's token accounts.

- [`MAP.md`](MAP.md): RFP-033 item by item, what exists, and what this version leaves out.
- [`DECISIONS.md`](DECISIONS.md): why it works the way it does.
- [`TESTNET.md`](TESTNET.md): one loan from public accounts and one position from private accounts on the public testnet, with every transaction.

The position itself is always on a **public** account: nobody else can reach one on a private
account, so its debt could never be cleared. By default that account is made for the position
alone, and paid into from private accounts and out to them. The Privacy page of the app says what
others can see, and [`PRIVACY.md`](PRIVACY.md) says it for every step, with what was measured.

## From private accounts

1. On the Privacy page, move collateral and some of the network's token to private. This step shows
   the public account, the amount and the private account that receives it.
2. Open a position. The app makes a public account for it alone, gives it money for fees from a
   private account, and brings the collateral. What you mint goes to a new private account.
3. Closing sends the collateral, unused stablecoins and unused fees back to private accounts.

Before each action the app lists its transactions, the fee and the most it can be, how long this device has to work, and
what each one shows. It asks again if the fee, or the number of transactions, goes up by the time
you confirm.

A private account that **pays** is not named in the transaction. One that **receives** is. The
position, its collateral and debt, every amount and every time are public, and all transactions of
one position belong together for anybody to see. An account that is emptied shows by the amount what
it held. Matching amounts or times can give away who it is.

This is what the chain shows. The network node that the wallet uses can tell more: which payment is
being spent, and all public accounts of the wallet together. Restoring a wallet also asks it about public
accounts that were never used yet. Running your own node avoids that, if it is set up before the restore.
Only this app keeps a position's accounts out of public actions. Another app that uses the same
wallet doesn't know them and may offer them to pay a fee.

## Finding positions again

In a Basecamp without a wallet, "I have a recovery phrase" takes the phrase and a new password. The wallet finds
its accounts on the chain. It downloads the whole chain for that (1.5 GB and 23 minutes on the public testnet
at the end of 2026); the app shows how far it is and about how long it still takes. If it is cut off it starts again from the beginning. When it is done, quit Basecamp and open it
again: then the app finds the positions. The app's notes aren't
restored: old repayment accounts then show under your public accounts on the Privacy page, if
anything is left on them. A wallet that is already there is never replaced.

The search stops where 32 accounts in a row were never used, and then says so. "Search deeper" goes
on to 128, and in two-layer steps up to 2,048. If you only miss something after the restart: quit Basecamp, rename the folder
of the wallet (the app names it when it creates a wallet), open Basecamp and restore again, this time with "Search deeper".
Every valid phrase opens a wallet, so a wallet that seems empty can also mean another phrase.

## Liquidated positions

Whether a position can be liquidated depends on the stablecoin: the app reads it from the chain and
names the ratio. If RFP-014's auction app (Liquidations) is installed too, the Positions page shows which of
your own positions were liquidated, what was seized, sold and is left, and claims the rest. Start
Basecamp with `LIQUIDATION_PROGRAM_ID` and `LIQUIDATION_START_BLOCK` for it. Without that app, one
line says that liquidated positions aren't shown.

## What it keeps on the device

In plain text, in the folder `Logos` of the user's configuration folder (on macOS in
`Library/Preferences`):

- in the settings `StablecoinUI`, the warning margin, the shared wallet settings and the account made for the
  next position;
- in `StablecoinUI.transactions`, for each combination of wallet file, program and network, named by a
  hash of the three, a note about the transaction that isn't settled yet and about those the user stopped waiting
  for: which action, the position's account, the fee payer, the token accounts and amounts,
  the transaction id, the signers' nonces and the time it was sent;
- in the settings `StablecoinUI`, whether the wallet was restored.

And in the core module's own folder, in `private-positions-<hash>.json`, one file for each program
and network:

- for a position opened from private accounts, which private accounts belong to it, the amounts it was begun
  with, and the transaction that isn't settled yet;
- the two public accounts of each such position, also after closing, so that they are never used in public;
- the accounts this app has used in public.

The amounts and public accounts are on the chain anyway, but the note links them to this device and
wallet, and a position to its private accounts. Whoever can read the folder can read that. No key or password is in it. A note is removed when its transaction is settled. A
damaged file is kept, as `StablecoinUI.transactions.damaged-<time>` or with a similar ending beside the module's.

## Known limits

- **A block that takes more than 15 minutes can cost a fee.** When you press the button, the app
  checks that the amount still holds 15 minutes from then, and what it offers holds for 30. It
  counts from this device's clock if that is ahead of the last block, so a pause of the network
  before the press is counted. If the block then comes later than those 15 minutes, the program
  can refuse the amount: nothing changes in the position, but the network fee is still charged.
  The same can happen after a shorter wait if this device's clock is behind, or if the network
  has already been paused for more than a day, because the app counts at most a day. If this
  device's clock is ahead, the limits are a little lower, and repaying in full needs a little
  more than the debt, by a day of the fee at most.
- **Somebody else can change the terms before an amount lands.** The app counts on the rates
  as they are, and on anybody starting a fee or a price that stands still. A new redemption
  rate, which follows from the price feed, and new terms by the administrator can't be known
  in advance. An amount at the limit can then be refused as well, at the same cost.
- **Amounts are in base units.** The chain doesn't say how many decimals a token has, and the
  app doesn't guess.
- **"If nothing changes" can be some minutes older than the rest of the page.** It is worked
  out again when the position or the protocol changes, and names its own time.
- **The private way is slow.** The device proves each step that touches a private account. The app
  has to stay open for an action. Closed in the middle, it sends nothing more by itself: it shows
  what is left and goes on when you say so.
- **The private way stops when a program is upgraded,** until this app knows the new version.
- **One private account has to hold a whole fee.** The wallet can't add up several for it.
- **Unused fees can stay public.** When a position closes and no private account can still pay a whole
  fee, what is left for fees stays on the position's public account. The steps are listed without
  the one that brings it back, and the page says that it stays.
- **A private balance can show a little too little.** The network sets aside more for a fee than it takes.
  After a private account paid one, the wallet shows the rest only after that account's next payment.
  On the testnet that was about 3.2 million per account. The Privacy page says so below the balance.
- **A restore reads the whole chain, and starts over if it is interrupted.** Until it finishes,
  a throwaway wallet stands in the wallet's folder. Don't use another program with that folder meanwhile.
- **Use a wallet in one place only.** A copy that doesn't know what another copy did makes private
  payments that the network never takes. No money is lost, but the proof was made for nothing. The
  app names this as a possible reason after three blocks. Use the newest copy, or set the old wallet's folder
  aside and restore from the recovery phrase.
- **After a restore, the app can't tell which public accounts belonged to a private position:** an old
  repayment account, the account of an opening that was cut off before it held collateral, and that
  of a closed position look like any other. So it asks before it uses one in public for the first time.
  It can't ask about all of them if the wallet was restored with another program.
- **Where a private account pays, the fee has no hard limit at the moment of sending.** The app and the
  module compare it right before the proof, but the wallet takes no limit from them for such a payer, and
  can raise the fee while it proves. Everywhere else the transaction is signed for no more than the page showed.

## Layout

| Path | What |
|---|---|
| `src/StablecoinUiBackend.*` | The view contract: wallet session, chain state, one user action at a time |
| [`../shared/operation`](../shared/operation) | An action as a sequence of transactions, each confirmed by its receipt, and the card that shows it. Other apps can use both; `qml/parts/StableFlow.qml` holds this app's words for it |
| `interfaces` | The interface of `liquidation_module`, made from its header with `logos-cpp-generator --header-to-lidl`. Make it again when that module changes |
| `qml/pages` | Positions, one position, open, protocol |
| `qml/parts` | Shared pieces. `StableText.js` holds the wording of every error |

## Build

From the repository root:

```bash
nix build .#stablecoin-ui-install-portable   # for Basecamp's bundles
nix run .#stablecoin-ui                      # the app in Basecamp's development launcher
```

Only the root flake builds this app. It needs `lez_core` 0.8.1 at commit `c4a403de` or later. The
build of 0.8.1 that Logos published first (`55c5bda9`) has the same version number and can't sign
what this app sends. With it you can look at positions, but every action ends before anything is
sent, with "The Logos wallet module in this Basecamp can't sign this yet. Nothing was sent. It needs a newer version."

## Try it on a local chain

`tests/local-chain.sh` starts a standalone sequencer on `127.0.0.1`, makes a throwaway
wallet that holds the collateral token, and deploys the programs:

```bash
LEZ_DIR=<logos-execution-zone at v0.4.1> WORK_DIR=<empty folder> \
  apps/stablecoin/tests/local-chain.sh
```

Start Basecamp with the variables it writes to `$WORK_DIR/basecamp.env`. The module
hosts read `STABLECOIN_PROGRAM_ID`, `TWAP_ORACLE_PROGRAM_ID`, `TOKEN_PROGRAM_ID` and
`STABLECOIN_SEQUENCER_RPC_URL`. For the private way, also set `STABLECOIN_PROGRAM_IMAGES` to
`<token program>=<image>,<stablecoin program>=<image>`. `spel program-id <binary>` prints an image.

## Tests

```bash
scripts/test-apps.sh stablecoin    # C++ tests of the backend and the sequence, and QML tests
```

`tests/positions.mjs` drives the running app through the QML inspector against that local
chain: open, mint, open with a mint, deposit, repay a part, withdraw, a refused mint, a
full repayment that is short, and repay in full and close. After each operation it compares
the page with the chain, read with the `wallet` command and not through the app. Then it
submits the limits the app names, and sends one unit more straight to the program with
`tests/local-direct.sh`, which must refuse it. It expects a fresh chain. Start a Basecamp with the inspector, with `basecamp.env`, then:

```bash
nix build .#test-framework -o result-mcp
set -a; . "$WORK_DIR/basecamp.env"; set +a
LOGOS_QT_MCP=$PWD/result-mcp node apps/stablecoin/tests/positions.mjs
```

`tests/interruptions.mjs` covers what goes wrong between a click and a block: a second client
changing the position after the preview and between closing steps, a transaction that is
included and reverts, a sequencer that pauses, an app that restarts. The top of the file
says what it needs besides the variables above.

`tests/large.mjs` runs the main actions with debts of 1,000,000,000 and more, each clicked some
blocks after its preview.

`tests/loan.mjs` runs one loan from opening to closing on any network, also a slow one, one
step per case. It writes each transaction with its block and what the network holds after it.
The top of the file says what the wallet needs.

`tests/private.mjs` is the private way: money moves to private accounts, a position opens, changes
and closes from them, and every transaction is written down with what the accounts held.
`tests/restore.mjs` makes that wallet again from its phrase in a Basecamp that has never seen it,
and compares. Use a published phrase, never your own. `e2e/suites/stablecoin-app-private.sh`
runs both.

`tests/phrase.mjs` cuts off the making of a wallet, one start of Basecamp per part: killed with the
new phrase on the screen, a second Basecamp beside it, a full disk, a restore killed while it searches.
`e2e/suites/stablecoin-app-wallet.sh` runs them, except for the full disk.

`tests/newcomer.mjs` is the first mint of a wallet that never held the stablecoin.
`tests/local-newcomer.sh` makes that wallet on the running local chain; start Basecamp with
the `basecamp.env` it writes.

`tests/local-admin.sh` freezes the protocol or changes its limits on that chain, to see
the frozen, stale and below-minimum states. `tests/local-accrue.sh` has the fee accrued, as
anybody can.
