# What others can see

For RFP-033, item 11 of the standard deliverables. It covers what each operation shows on the
chain, what the network node learns, what depends on the app, and what stays guessable.

In short: **a position is public, and so is everything that happens to it. The private way keeps
your other accounts out of it.** It doesn't hide that a position exists, its size, or when it changes.

## The two ways

**From private accounts** (the default). The app makes a public account for one position alone, the
*owner*. Money comes to it from private accounts and goes back to private accounts. For repayments it
makes a second public account, the *till*.

**From public accounts.** The position belongs to a public account of yours, and that account or
another public one pays the fee.

A position can't sit on a private account: nobody else could name it then, so its debt could never
be cleared.

## What each operation shows

Everything in this table can be read by anybody, at any time.

| Operation | From private accounts | From public accounts |
|---|---|---|
| Move to private, or back from a position | the public account, the amount, and the private account that receives. If a private account pays the fee, it isn't named | |
| Open | the owner, the money it gets for fees, the collateral | your account, its token account, the collateral, who pays the fee |
| Add collateral | the owner, the amount | your account, its token account, the amount, who pays the fee |
| Mint | the owner, the amount, the position's private account for stablecoins (the same one each time) | your account, its token account, the amount, who pays the fee |
| Withdraw | the owner, the amount, the position's private account for collateral (the same one each time) | your account, its token account, the amount, who pays the fee |
| Repay | the owner, the till, the amount set ready and the amount repaid | your account, its token account, the amount, who pays the fee |
| Close | the owner and the till, what goes back, and the private accounts that receive it | your account, its token accounts, who pays the fee |
| Claim after a liquidation | the amount, and that it goes to the position's own account | the same, and who pays the fee |
| Look at positions, prices or previews | nothing on the chain; see "What the node learns" | the same |

Times are always public, and so is the fee.

Not shown on the private way: which private account paid, and what it holds. But that a private account
took part can be seen: such a transaction carries a proof and is much larger. And an account that is
emptied shows by the amount what it held. That happens with Max, and when one account isn't enough and the
next is used too.

## Measured

One position, opened, changed and closed, and the opening of a second, with real proofs on a local
LEZ 0.4.1 chain on 1 January 2027. Each transaction's bytes were searched for the ID of every
account of the wallet. "Not named" means that an ID isn't in there.

| Step | Proof | Named | A private account that pays |
|---|---|---|---|
| Move the network's token to private | yes | the public account, the private one that receives | |
| Prepare a private account for collateral | yes | the public account | not named |
| Move collateral to private | yes | the public account, the private one that receives | not named |
| Money for fees to the owner | yes | owner | not named |
| The owner's token account | no | owner | |
| Collateral to the owner | yes | owner | not named |
| Open | no | owner | |
| Prepare a private account for stablecoins | yes | owner | |
| Mint | yes | owner, private account for stablecoins | |
| Add collateral | no | owner | |
| Prepare a private account for collateral | yes | owner | |
| Withdraw | yes | owner, private account for collateral | |
| Make the till | no | owner, till | |
| Stablecoins to the till | yes | owner, till | not named |
| Repay | no | owner, till | |
| Close | no | owner | |
| Unused stablecoins back | yes | owner, till, private account for stablecoins | |
| Unused fees back | yes | owner, a private account for them | not named |

The two positions had no account in common. The withdrawal and the closing of the first one named the
same private account for collateral.

What this doesn't show: whether somebody can link the payments in another way, such as by amounts and
times (see below), and what the operations name on the way from public accounts.

## What the node learns

The wallet asks one network node for everything. Whoever runs that node sees more than the chain shows:

- your internet address, and every transaction you send, because the wallet hands it over;
- all your public accounts, because the wallet asks about them together, the owners of your positions among them;
- a new owner or till before the chain shows it, because the app checks that it is unused;
- **when you restore a wallet, all public accounts of the phrase one by one, also those never used yet.** Owners
  and tills that the app makes later come from the same list. So this node knows them beforehand;
- for a private payment, which earlier payment it spends. The wallet asks for the place of that
  account's state by its exact commitment, also while a fee is only worked out;
- when you look at the app and when you are about to send something;
- with RFP-014's auction app, that you look for liquidations, and the blocks it reads for that.

So towards the node the private way doesn't hide that the positions are yours. Running your own node
avoids this from then on. It doesn't undo what another node saw before: set it up before you restore a wallet or
open the first position.

## What depends on the app

The chain doesn't enforce the following. This app does it:

- one owner, one till and new receiving accounts for each position, none used for a second one;
- the owners and tills of private positions are never offered for anything public, also after closing;
- an account the app can't vouch for, as after a restore, is asked about before it is used in public;
- no public account pays the fee of another one, when something is moved to private;
- what becomes public is shown before each confirmation.

## What is kept on your device

None of it is encrypted, and none of it holds keys. Whoever can read your files can read it:

- the module's note of which accounts belong to which position. The owners and tills stay listed for good, also
  after closing, so that they are never offered in public;
- the app's list of transactions that aren't settled, with accounts, amounts and times;
- copies of either file if it was ever damaged;
- that the wallet was restored. After that the app asks before it uses an account it doesn't know. The mark is
  kept with the app's settings for that wallet file: a wallet file copied to another device has none.

Notes belong to one program on one network. With another network the app doesn't know the accounts
of the first. What you copy, such as an account or a transaction ID, other programs can read from the clipboard.

## If you go around the app

Positions can be used from any program that uses the same wallet, such as the command line. Then these things can go wrong:

- **A position's owner pays for something else, or a public account of yours pays for the owner.** One
  transaction then names both, for good. Look at the fee payer first. Other programs don't know which
  accounts belong to private positions.
- **You send from the owner straight to a public account of yours.** That shows that both are yours.
- **You use the same private account to receive for two positions.** Both transactions name it, so the
  positions can be tied together.
- **You give up on a transaction and send it again from another program.** The app and its module check
  that the first one can't go through as well. Another program may not, and then both can.
- **You move a sum to private and open with the same sum right after.** The app can't stop that
  either. See below.

None of it can be undone, and no later step of the app hides it again.

## What can still be guessed

| What | Why it stays | What the app does | What you can do |
|---|---|---|---|
| All transactions of one position belong together | each is signed by its owner | a new owner for every position, so two positions aren't tied to each other | nothing |
| Several withdrawals go to one private account | a receiver is named | a new one for every position; spending from it later doesn't name it | nothing |
| Equal or similar amounts: 900 moved to private, then 900 in a new position | amounts are public on both sides | says so on the Privacy page | use other amounts, move in several parts |
| Little time between two steps | times are public | nothing. It doesn't wait on its own, because a position may be in a hurry | wait between moving to private and opening |
| Few people use private payments | the smaller the crowd, the easier the guess | says so on the Privacy page | nothing |
| The money for later fees is mostly one of three amounts | the owner has to pay its own fees, and with little money it gets less, which hints at what the payer holds | gives enough for everything up to closing if it can, so most positions look alike | keep enough of the network's token private |
| What is left after closing | without a private account that can pay, the rest stays on the owner | lets a private account pay if one can, else says how much stays and where | keep enough of the network's token private |
| The node knows which accounts were asked about together | the wallet has one node | says so on the Privacy page | run your own node |

## Programs run on your device

To make a proof, your device runs the program's code, and the node delivers that code. For the
stablecoin and token programs on the public testnet the app knows the right versions and refuses others. On any
other network it doesn't run a program it can't compare: the private way stays closed there until the host lists the
programs, and the app says so before anything is sent. The network's own token needs no program and can still move.

## Where this comes from

The accounts per transaction were read from the bytes of the transactions themselves. How: see
[`DECISIONS.md`](DECISIONS.md), 51 to 56, 63 and 64.
