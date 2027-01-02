# Design decisions

Newest last. Each entry is what was decided and why.

1. **Public owner accounts only.** The program accepts a position on a private
   account, but nobody else can name or reach it, so it could never be
   liquidated and its debt could never be cleared. The app creates a new public
   account for each position and offers nothing else. It says why on the open page.
2. **One new account per position.** The position is identified by its owner
   account, so a second position needs a second account. The app creates it when
   the first amount is typed and reuses it until it holds a position.
3. **Every number is computed in the core module and crosses as text.** QML has no
   integer that holds a `u128`, its `int` is 32 bits, and Basecamp refuses `int`
   arguments from QML. The QML inserts separators, shortens and joins text. The one
   exception is drawing: a bar and a chart read percentages as floating point to
   place pixels, and the exact text is beside them.
4. **The module uses the program's own arithmetic.** Previews, maximums and
   projections call `stablecoin_core`. A maximum is divided out and rounded down.
   Tests compare it with the program's own check, for that amount and one more. At
   runtime it is not checked again by itself: the preview of the amount does that,
   and after it the wallet's dry run. Another client or the administrator can still
   change the state before the transaction lands.
5. **The button suggests an amount with a margin; the limit is only named.** The exact
   maximum is true now and can be too much a moment later, because the fee accrues
   until the transaction lands. So the limit the app names is the one that still holds
   half an hour from now, as far as the app can know (42, 47), while the check of an amount looks
   fifteen minutes ahead: that is how long the app waits for a block before it stops an action halfway (32). The gap is
   on purpose: with one time for both, an amount offered at one read is refused at the
   next, one block later. A position at the limit falls below the minimum within
   minutes to hours from the fee alone, so there is no "Max" for minting and
   withdrawing: "Suggest" fills in what keeps the user's warning margin. A little more
   than the named limit may pass the check; more than that is blocked with an
   explanation: the program might take it now, but might refuse it on arrival and still
   charge the network fee. The limit is good at every moment of the half hour, not only at
   both ends: debt is stored in whole normalized units, so the largest possible mint goes
   up and down by a unit as the fee grows. And the fee and the redemption price each stop
   seven days after their last update, and start again when somebody sends one: both count
   as well, also for the check fifteen minutes ahead (42). A block that comes later than those
   times can still find the amount too large. On small positions all these are
   equal, because the fee of half an hour is far below one unit.
6. **Rounding goes against the borrower.** Ratios, margins, times and the price at the
   minimum round down. Debt, the redemption price, the minimum ratio, the fee and the
   redemption rate round up. So the app never shows a position as safer than it is.
   Shortened amounts are cut, not rounded, and the copy button gives the whole value.
7. **The warning margin is in percentage points above the minimum,** 20 by default,
   set on the Protocol page and stored on the device. An operation warns only when it
   lowers the ratio into that margin. A deposit or a repayment that leaves the position
   inside it says so, without asking for caution: it helped, and it may not be enough.
   Above the margin the badge names the distance to the minimum, never "Safe".
8. **Projections keep both rates as they are and take the worse of two futures.** The fee
   goes on, because anybody can advance it. The redemption price needs a usable feed, so
   a rising one is taken to go on rising, and a falling one to stop when the seven days
   since its last update are over. The ratio over time and the time to the minimum both
   use this, and the page says so. The first version assumed updates every seven days for
   both. With a dead feed and a falling price it said "not in ten years" where the answer
   was under nine months. The projection is redone when the position or any protocol value
   changes, and shows the time it was calculated for. The search stops at ten years.
9. **Repay and close is a sequence the chain drives.** The program has one operation
   per transaction. Before each step the module reads the position and picks the
   next: repay, withdraw, close. The app names the step it expects and the most it may
   burn. If the position calls for another step, the module sends nothing and says so.
   Stopping halfway leaves a valid position, and the same button continues from there
   with a new preview.
10. **Repaying in full authorises the debt as it will be in half an hour, and never more
    than the preview showed.** The check asks whether the amount still clears the debt fifteen
    minutes from now (47), so the amount can be sent for fifteen minutes after it was worked out.
    One sent at the end of them has fifteen minutes left to land. A
    fee that stands still is taken to start again at once (42). Authorising more costs nothing: the program burns only what is owed when the
    transaction runs, and the account needs to hold only that. An amount that has become too
    small leaves a rest below the minimum debt; the app then says to press "All" again, not
    to use less. Debt another client adds after the preview is not repaid silently: the action
    stops and shows the new amount. If the account holds less than the debt, the app says how
    much is missing before anything is sent.
11. **A receipt decides, not inclusion.** An included transaction can still have
    been rejected by the program. The app asks the sequencer for the receipt, treats a
    rejection as a failure, and reads the position again. When the network is silent, or
    makes blocks without the transaction, it says that it does not know (22, 32).
12. **A stale price feed is explained and disables nothing.** No borrower operation
    reads the feed. It holds back changes of the redemption rate, and stops the redemption price
    seven days after its last update; the notice says both. Disabling
    actions would claim a rule the program does not have.
13. **Frozen disables opening, minting, and withdrawing while there is debt,** the
    three things the program rejects.
14. **Preview on the page, no second dialog.** The preview sits between the amount and
    the button, and the button stays off until the preview is for exactly the amounts
    shown. A dialog would repeat the same numbers.
15. **The fee estimate is the wallet's dry run** of the first transaction of an action.
    Later ones can't be simulated then, because they depend on the earlier ones. The
    wallet simulates each again when it is sent, and refuses one that would revert.
16. **Amounts are whole base units.** The token program stores no decimals, so the app
    does not invent a decimal point.
17. **Risk wording names what can happen, in order of what the borrower can't
    control:** the fee, the redemption price, the administrator, who can change the minimum,
    the fee, the controller and the feed. It says that closing costs more stablecoins
    than were minted, and, as the engine says, either under which ratio a position can be
    liquidated or that this stablecoin takes no liquidations.
18. **The app sequences transactions in its C++ backend,** not in QML, so leaving a page
    does not stop an action halfway.
19. **The ratio uses the debt with its fraction, and so does the debt on the page.** The
    program multiplies the stored debt by the accumulated fee and compares without
    rounding (`collateralization_values` in `stablecoin_core`, called by
    `assert_position_is_collateralized`). Rounding up to whole units happens only when
    a repayment clears the debt. So 40,000 against 5,000.000004 is 799.99%, and the
    app shows that debt, to a millionth, beside that ratio. The whole-unit cost of
    clearing it, 5,001, has its own line.
20. **"Done" waits for the chain to be read again.** The outcome of an action is shown
    after the position was reread. If that read fails or still returns the state from
    before the transaction, the page says so, turns its actions off and keeps
    reading. An answer from before the action that arrives late doesn't replace a newer one (44).
    What the page then shows is the last state that was read: another client can have changed it
    since. "Before" is measured by the owner's nonce at submission, not by comparing
    amounts, which another client can change back. After ten quick reads the actions
    come back with a message that the numbers may be old: a borrower near the minimum
    must be able to add collateral. A position counts as closed only after a confirmed close that a later
    read agrees with; an account that couldn't be read is reported as that.
21. **A failed trial run blocks.** If the wallet's dry run says that the program would
    reject the transaction, the app shows the reason and doesn't offer to send it. The
    button stays off until the dry run has answered.
22. **"Unknown" is an outcome of its own.** The wallet can accept a transaction and still
    report an error, or nothing in time. Only errors that are certain to come before
    sending count as "not sent". Everything else is unknown, and no other action starts
    until the chain settles it. A note is stored before the transaction is sent, so it
    survives a restart of the app.
23. **A receipt settles a transaction; without one, the nonces of its signers do.** A
    transaction is valid for one nonce of each signer and doesn't expire. The wallet picks
    the nonces when it sends and doesn't report them, so the app reads them before and again
    after the wallet answered, and keeps the later ones. Once the wallet has answered, those can be too high but not too
    low. Too high means that the app waits longer than it must; too low would declare a
    transaction dead that still waits. Three ways to be wrong are left. (a) The call to the
    wallet timed out, the wallet sends later all the same, and in between another transaction
    of the same account lands. (b) The app stops while the wallet module still sends: the
    module may pick later nonces than the ones the app wrote down. (c) Several sequencer nodes
    answer and one lags: its nonces, or its missing receipt, are older than the chain. In all
    three the app can take the transaction for replaced, or for settled with an outcome it
    can't read, although it can still land. So it says "probably" in both, tells the user to check the position, and only then is a new action
    possible. The wallet returning the nonce it signed with would close (a) and (b). Once a nonce is past them, the app waits for three
    more blocks before it believes that no receipt will come, because state and receipts
    needn't appear together. With an id the transaction was then replaced. Without one, the
    app can only say that it isn't waiting any more. A nonce *lower* than before means
    another network or one that started over: the app says so, and keeps the note.
24. **Waiting can be stopped, with a warning that stays.** A sequencer can lose its queue,
    and then no nonce ever moves. Three minutes after sending the user can stop waiting, and
    the app says so from the start. Beside every later action it then names the old
    transaction and says that it can still go through, until its nonce is used. An action
    from a page that didn't show this is refused once. A rescue is not promised: LEZ
    keeps one waiting transaction per account and nonce, the first it saw, so while the old
    one waits the sequencer refuses a new one from the same position or fee payer.
25. **The preview is redone at the click.** If the verdict, a warning, the amounts, the
    minimum ratio or the stability fee changed, or the ratio moved by more than 1 part in
    10,000, the new preview is shown and nothing is sent. The tolerance is there because the
    fee moves the ratio all the time.
26. **Check and send are not atomic.** Between the preview at the click and the moment the
    wallet picks the nonce lie the module's reads and the wallet's simulation: up to
    seconds, and more on a slow connection. `lez_core` has no way to name the nonce, so
    another transaction of the same position that lands in that window is not noticed before
    sending. What the wallet simulates is the state it sees, the program's own checks still
    apply, and a repayment can't burn more than was agreed to. What the app concludes
    afterwards doesn't depend on that window (23).
27. **A number that could mean two things is refused.** "1,5" is not 15. Commas are
    accepted only as complete groups of three digits.
28. **Amounts are shown in full, up to 24 digits.** The token stores no decimals (16), and one
    unit of a token with 18 of them is a number of 19 digits. "6.000 × 10²⁰" locked beside
    200,000,000,000,000,000,000 owed can't be compared, and what was typed can't be checked
    against it. Longer amounts are cut to four digits, amounts owed rounded up, except where a
    before and after would look the same. On a phone a long amount goes on to the next line
    after a separator; it is never cut off.
29. **Not being able to read the notes is not the same as having none.** A note belongs to a
    wallet, a program and a network. While one of the three isn't known, or the notes can't be
    read, nothing can be sent and the app tries again. The address of the network is compared
    in one spelling. The notes have a file of their own, not the settings: QSettings drops
    what it can't read, never writes a damaged file again, and tells only the first object
    that read it, so the app would have seen "no notes". The file starts with the number of
    notes, so one that was cut off is noticed, and it is replaced as a whole when it changes.
    Damage blocks until the user says that they checked their positions. The app then writes
    a copy of the damaged file under another name, and after that puts a new one in its place
    with every note it can still read, down to the single entry, so a transaction it knows of
    goes on blocking. If either step fails, the damaged file is still there and still blocks,
    and the app says so. A file it isn't allowed to read is named, with
    what to do; there is no button, because permissions can be repaired without losing a note.
    A note that isn't settled is never overwritten. A lock keeps running copies of the app
    apart, also while damaged notes are set aside, and the copy that comes second is told that
    another one has sent something. An earlier development build kept its notes in the
    settings file; they are not read, since no build was released.
30. **The preview of a closing holds still.** The amount to burn grows with the fee, and each
    new amount needs a new trial by the wallet. It is renewed when the debt changed otherwise,
    after a refusal at the click or in the preview, and at most every 90 seconds once the
    trial has answered. The amount lasts fifteen minutes (10), so holding it for 90 seconds
    can't make it too small. A refusal that was about the amount disappears when the new
    amount is ready.
31. **No mint while the token accounts are unknown.** A mint without a stablecoin account
    makes one first. If the list of accounts couldn't be read, "none" would be a guess, and the
    user would get a second account. So the mint, and an opening that mints, wait, with a
    button to try again; the backend asks once more at the click.
32. **A slow block is not a failure.** The public testnet makes a block about every minute and
    has paused for about ten. An earlier version called a transaction unconfirmed after three
    minutes, which there is an ordinary wait, and then left "Repay all and close" halfway.
    Now the action goes on while the sequencer answers that the transaction still waits. It
    becomes "unknown" after three minutes of silence, after ten blocks without the transaction
    (and at least three minutes), or after fifteen minutes in any case. The page says that the
    network is slow, and whether it made a block since. The user can stop waiting after three
    minutes as before; the steps left are then not sent, by any copy (40). If the confirmation comes within the
    fifteen minutes, the next step follows, also after a silence. Later than that it doesn't:
    the amounts were checked for that long (5, 10), and the user may have left. Several slow
    blocks add up, so a mint after an opening is checked again before it is sent, and a closing
    works out each step from the chain as it is then. After a
    restart of the app nothing more is sent either, unless another copy of it still runs (49). A step is sent only after the receipt of the one before
    it, so waiting longer can't send anything twice.
33. **An unread balance is not an empty account.** The shared wallet code keeps a failed read of a
    balance as an empty text, and reads again only after a new block. On a slow network the
    app would have said for minutes that nobody can pay the fee. It now says that the network
    didn't answer, asks again every half minute, and sends nothing until it knows the balance
    of the account that pays (45).
34. **A limit says for how long it can be sent.** An offered amount holds for half an hour from when
    the page read it, but the last fifteen minutes of that are for its block. So the page says "if
    you send it within the next 15 minutes", which every read of the chain renews. After that the
    press is refused before anything is sent, and the button beside the field gives a new one. Both
    times go on while the network makes no block (47).
35. **A list of token accounts says when it isn't complete.** `lez_core` gives an empty answer
    for an account it can't read, and the token module takes that for an account that doesn't
    exist. So during an outage it lists nothing and calls that fine, and a mint would have made
    a second account for a stablecoin the user already holds. An earlier version of the app
    checked that the network answers and then asked for the list again, but a connection that
    comes and goes can fail between the two. The app now asks this module (43). From an incomplete
    list it uses what was read, so that one broken account doesn't keep a borrower from adding
    collateral or repaying, and says that an account may be missing. It never makes a token
    account while the list is incomplete. An account that was listed before and can't be read
    now stays in the list, after those that can.
36. **A refusal is brought into view.** After a refused press the page scrolls just far enough to
    show the message. Nothing else scrolls the page by itself.
37. **The network says whether the fee payer has enough.** The sequencer holds a fee for all the
    gas a transaction may use, and refuses one whose payer has less, when it is submitted. The
    wallet's trial doesn't look at that. So the app sends, and tells the refusal apart from a
    lost answer: nothing was accepted, and nothing waits. The payer can be short because it holds too little
    or because the price rose since the estimate; the answer doesn't say which, so the message
    names both. If the price rises after that and
    before the block, the sequencer drops the transaction without a word; then 32 applies.
38. **The flow and its card are shared, under a name of this app's own.** `OperationFlow` and the
    card that shows it live in `apps/shared/operation` and know neither a core module nor this
    app's words, so an app over another module can use them. The card isn't an ordinary shared
    QML module. Basecamp runs all apps in one process, and Qt takes two types with the same name
    and module for one, so the second app would get the first one's copy, whatever its version.
    CMake therefore makes the module `Stablecoin.Operation` with the type `StableProgress` from
    the shared file, and another app chooses other names.
39. **What a module asks the sequencer itself is a crate, not a module call.** The receipt, and
    the read that tells a missing account from an unread one, are in
    `modules/shared/sequencer_reads`, with a read of several accounts' nonces. Another core
    module can build them in without `stablecoin_module` installed. This module's own
    `accountNonces` still asks `lez_core` first, which also works with an embedded sequencer.
40. **Stopping an action stops it in every running copy.** One copy of the app can run an action
    while another only follows its open transaction. "Stop waiting" in the second said that the
    steps after it are not sent, and the first sent them. The notes now also keep a mark for the
    stopped action, looked at under the same lock that writes the note of a next step. The mark
    names the action and not the transaction, whose note either copy may have dropped by then,
    and stays for half an hour, longer than an action goes on for. If the next step was already
    sent, the second copy shows that one instead. The rules are in `OperationRecords`, beside the
    flow, for any app that keeps notes.
41. **What is asked before sending can't leave a transaction unknown.** The checks of a later step
    ran inside the call that sends it, where no answer means "it may have been sent". They have a
    call of their own now, `check`, before the note is written: without an answer the step isn't
    sent and the app says so. It covers every mint that isn't the first step, also the one that
    waited for its token account, and is asked before that account is made as well.
42. **A fee or a price that stands still can start again at any moment.** Anybody can have the fee
    accrued, and then it runs for another seven days. An amount worked out for a fee that has
    stopped was too much a minute after somebody did that. So an offered amount and the check of
    an amount also hold if the fee, the redemption price or both are updated now, and run until
    the end of the time looked at. A price that starts again is taken to go on at its old rate.
    The update sets a new rate from the feed, which the app doesn't predict; it can make an
    amount at the limit too much, as can new terms by the administrator.
43. **The module lists the token accounts itself.** `tokenHoldings` reads every public account of
    the wallet from the sequencer, which tells an account that doesn't exist from one it couldn't
    read, and answers with the holdings of the two tokens and with the accounts it couldn't read.
    Only if there are none of those does a missing account not exist, also in the first list
    after a start. After ten seconds it stops reading and names the rest as unread, because the
    app waits twenty for the answer. `token_module` created the account until 80.
44. **Refreshes are numbered.** A read of the chain can take long, and a second one can start and
    end within it. The result of the older one is dropped if a newer one is already shown. The
    same holds for the token accounts, and everything on its way is dropped when the wallet
    changes.
45. **The chosen fee payer stays the fee payer.** The shared wallet code takes the account with
    the most when it can't read the balance of the chosen one, and the user would pay from an
    account they didn't choose. This app keeps the account that was chosen or shown, says that
    its balance couldn't be read, and sends nothing until it can. The shared code is unchanged.
46. **A preview that couldn't be read is asked again by itself.** The question to the module follows
    what the user types, so after one failed read the form stayed shut until the amount was
    changed. It now asks every five seconds until it has an answer. An answer that says no is
    an answer, and isn't asked again.
47. **Time goes on while the network pauses.** The program works with the time of the block a
    transaction lands in, and the chain's clock is the time of the last one. In a pause that clock
    stands still, so an amount checked for "fifteen minutes from now" was checked for fifteen
    minutes from the last block, perhaps long past. The module now takes the later of that clock
    and this device's. The debt and the ratio on the page are still those of the last block, as the
    time beside them says. A device clock that is behind changes nothing. One that is ahead can't
    be told from a pause, so it counts, but for a day at most. However wrong the clock is, the
    limits are then smaller by a day of fee and price movement and no more, and repaying in full
    takes a day of the fee more in the account than the debt: at 5% a year, about 0.014% of it.
    Somebody who holds less than that can still repay part of the debt and add collateral.
48. **The payer at the press is the payer.** The wallet reads its balances while the app checks what
    the user pressed. If nobody chose a payer, that can make another account the one with the
    most, and so the payer; or the balance of this one can't be read any more.
    The app takes the payer once, looks again just before it hands over the action, and sends
    nothing if it is another account or its balance is unread. A balance that merely changed doesn't
    stop it: the network refuses a payer that has too little (37).
49. **A copy of the app speaks for itself only.** Several can run, one of them sends the steps, and
    the others see the action through its note. When the first step lands, they can't know whether
    that copy goes on. So they say that nothing more is sent from here, that another copy may
    still do it, and to look at the position first.
50. **After an opening, a missing position is a late one.** The receipt can be there before the state
    is. The app used to say that the position no longer exists; it now says that the network
    hasn't shown it yet, and doesn't send the mint.
51. **A private position has a public owner made for it alone.** The program accepts a position on a
    private account, but then nobody else can name it, so its debt could never be cleared (RFP-013
    describes the same). The owner is a fresh public account. Collateral, repayments and fees come
    from private accounts, and go back to private ones. Every position has its own set: the owner,
    a *till* (public, holds stablecoins on their way to a repayment), and three private accounts
    that receive: *coins* (minted stablecoins), *back* (collateral) and *change* (unused fees).
    Each is made when a step needs it: one that is never used counts as a gap in a restore (57).
    None is used for a second position.
52. **The owner signs every transaction of the private way.** So its nonce alone tells of each
    whether it went through, and of two made at the same nonce only one can (82). What is left to do is
    worked out from the chain each time, never from what was sent. An action cut off anywhere goes
    on from there, and a transaction whose fate is unknown is never sent a second time beside it.
53. **What the transactions name.** Read from the bytes of every transaction of one position on a
    local chain, first with stand-in proofs and on 1 January 2027 with real ones: the same accounts
    each time. Step by step: [`PRIVACY.md`](PRIVACY.md).

    | Step | Accounts named | Amount |
    |---|---|---|
    | Move to private (network token, collateral) | the public account, the private one that receives; the public fee payer if the account pays itself | shown |
    | Fees and collateral to the position's account | owner | shown |
    | Open, deposit | owner | shown |
    | Mint | owner, *coins* | shown |
    | Stablecoins for a repayment | owner, till | shown |
    | Repay | owner, till | shown |
    | Withdraw | owner, *back* | shown |
    | Close | owner | |
    | Unused stablecoins and fees back | owner, till, *coins*; owner, *change* | shown |

    A private account that pays is in none of them. One that receives is in all of them, so several
    withdrawals to *back* show as one receiver. Times and amounts are public, and with few private
    transactions on the network they can be enough to guess who it is. The Privacy page says so.
    An account that is emptied shows by the amount what it held: with Max, and for all but the last
    account when one isn't enough. Nobody sees that this is so, but they can guess it. What the
    position gets for later fees is public too, so it is one of three amounts worked out from the
    fee alone: enough for everything including a closing, a little, or the least that will do. The
    smaller ones show that the account that paid had little.
    This is about the chain. The node the wallet uses sees more: for every private transaction the
    wallet asks it, by the exact commitment, for the place of each private account's state, also
    while a fee is worked out. The commitment was made public when that state was. So whoever runs
    the node can tell which earlier payment is being spent, and from where it is asked. The wallet
    also asks about all its public accounts together.
54. **A private account pays for the last step.** When the owner pays for sending its own rest, the
    part of the fee that the network set aside and didn't use stays on it: 3,254,139 in the
    measured closing, where sending that privately costs about 5,160,000. A public transfer costs
    a few thousand but names the receiver beside the owner. If a private account holds enough, it
    pays instead, the owner sends everything and ends at zero, and the payer isn't named. If none
    does, the rest stays, and the page says how much, on which account, and what moving it shows.
    With real proofs a closing paid that way cost 5,181,024 for the last step and left nothing on
    the owner. The 3,254,139 of the other way was measured with stand-in proofs only.
55. **No public account pays for another.** Moving collateral from a public account without the
    network's token used to be paid by the account chosen for fees, and the transaction named both.
    A private account pays now. Without one the app asks for the network's token to be moved first.
56. **A private transaction runs only programs this version knows.** The device runs the program's
    code to prove it, and gets that code from the same node that says which code is right. The
    module therefore holds the published images of the stablecoin and the token program, and
    refuses others, also programs it knows nothing of. For a deployment of your own, name the images
    in `STABLECOIN_PROGRAM_IMAGES`; without them only the network's own token can move to private,
    and the screen says so. Nothing is sent before that is checked. The price: if one of them is upgraded, the private way stops until the module
    knows the new image. The public way goes on. The oracle is only read. The clock program has
    another build on every network. The module knows the public testnet's and that of a local
    LEZ v0.4.1. If a network changes its clock, minting and withdrawing from private accounts stop
    before the first step, and the screen says why. Before each release a test reads all of them from
    the public testnet by this list.
57. **Recovery is the wallet's own.** All accounts come from the recovery phrase, in the wallet's
    tree: each layer is filled before the next, for public and private accounts apart. The app adds
    no derivation of its own. The tree doesn't take the program's address as an input, which
    RFP-013 asks for; that would have to come with the wallet. A restore searches 7 layers, 63
    accounts of each kind, because the wallet writes its whole file after every block and a wider
    search makes each block slower. If the last of these layers is in use, it starts again with 9,
    255 of each, and then one more each time, up to 13. Accounts never used are dropped from the
    last one back to the first used one, so gaps are kept, and so are the accounts of closed
    positions. An account behind a whole unused layer, 32 accounts or more in a row, isn't found.
    The app used to cause such gaps: every start that looked at "Open a position" made an account
    and forgot it. It now keeps the unused one for the next start (70).
58. **A position is found without notes, and what it is then takes a question.** An owner with its own
    holding of the collateral is a sign that it was opened from private accounts, but other apps can
    have made one too. "Private" is only what this app's notes prove. Else the page offers both ways,
    the private one first, and says what the public one shows. What the app noted on the old device (which till, which private accounts)
    isn't on the chain in words, so after a restore these three are made anew. Nothing is lost by
    it: an opening that was cut off shows as money on a public account that can be taken back, and
    so do stablecoins left on an old till. Without the note the app can't tell that such an account
    belonged to a position: the owner of an opening that was cut off before it held collateral, and
    the owner of a closed position that somebody pays something to, look like ordinary accounts.
    The note is written before anything is sent. If another
    copy of the app holds the notes for more than five seconds, nothing is sent and the user is told.
59. **A wallet made or restored here asks for 7 blocks at a time.** The sequencer refuses an answer
    above 10 MiB, which 100 blocks with proofs exceed (LEZ#1059), and a single refusal ends a
    restore. A block has at most 1 MiB and travels as base64, so 7 always fit. The setting is in the
    wallet's own file, which the command line wallet and other apps share, so the app leaves the
    file of a wallet that exists as it is. Such a wallet can be refused again and again, and then
    didn't open. The wallet never asks for more blocks than it is told to read, so after a refusal
    the app and the module tell it to read 7 further at a time. That needs no change to the shared
    file and no restart. Shown on the public testnet on 31 December 2026: a wallet more than 3,100
    blocks behind, still asking for 100, was refused once and open after 235 seconds, its file
    unchanged. What the small number costs, measured
    on the public testnet while another restore was reading too, 180 seconds each: 1,914 blocks at
    7 a request, 2,127 at 20 and 2,461 at 100. The chain makes about 1,200 blocks a day, so catching
    up on a day takes about 1 minute 50 at 7 and 1 minute 30 at 100.
60. **A restore that was cut off starts again.** `lez_core` searches in one call and starts at the
    first block each time. The app shows how many blocks are read, marks a wallet whose restore
    didn't finish, and doesn't open such a wallet as if it were whole. What an unfinished one left
    is renamed, not deleted. A restore never replaces a wallet.
61. **The phrase is kept as short as possible.** A phrase pasted into the field stays on the
    clipboard: the app doesn't empty what other programs put there. It is checked against the word list and its
    checksum before anything is made. The field hides it unless asked, and is emptied when the
    search starts, on a refusal and on closing. It is never written to a file, a setting or the
    log, and a message names a wrong word by its place only. The backend overwrites its copy when
    the search ends, fails or is given up. It needs it until then, because a deeper search asks for
    it again. What it can't reach stays until that memory is used again: the text field's and the
    view's own copies, those made for the local sockets between the view, the backend and
    `lez_core`, and those inside `lez_core`. The suite `stablecoin-app-private` restores a
    published test phrase and then looks for any two neighbouring words of it in everything that
    Basecamp, the app and the wallet wrote.
62. **A transaction that arrives after the user stopped waiting is shown before the next one.**
    The app used to forget it once it was settled, and then the next click did the same thing a
    second time. Now the note stays, with what became of it: carried out, refused, or, without a
    receipt, only that the account has moved on. Nothing is sent until the user says "I have seen
    this, go on". If another transaction was sent in between, the notice says that it can't tell
    which of the two went through. It holds for every action, public and private.
63. **The accounts of a private position stay out of everything public in this app.** They aren't offered as fee
    payer or token account, and a public action is checked for them against the chain at the click.
    A position whose owner couldn't be read isn't offered the public way until it could. One thing
    can't be known: after a restore there are no notes, and an old owner or till looks like any other
    public account. So the app asks before it uses an account in public that nobody vouches for: every
    one in a wallet restored in this app, and elsewhere one with an empty token account, which is how a closed
    position ends. A yes is remembered. The owners and tills of this app's own private positions are kept
    for good, also after closing, and are never used in public. A wallet restored with another program, or
    used in this app on a new computer, isn't known as restored: then only the signs of (58) and the empty
    account lead to a question. An opening that has had something from private accounts can't be
    finished from public ones. The wallet has no mark for such an account, so other apps that share
    the wallet can't know, and may pick one to pay a fee. That would name it beside another account.
    An ordinary public account that something is moved to private from isn't kept apart.
64. **What was agreed is what is sent.** The fee, the money for later fees and the number of
    transactions are worked out again at the click. Above a quarter more, or with one transaction
    more, nothing is sent and the new numbers are shown. Without a price on the page nothing can be
    confirmed. The module has the wallet try every private
    step out before it is proven, because afterwards a fee that couldn't be paid looks the same as a
    transaction that got lost. A public payer must also hold the highest fee that gets signed: the
    price can rise during the minutes of a proof, and the trial doesn't check that.
    Before each later step the price is compared with the agreed one again, with the same quarter.
    Each step with a proof also carries a limit, and the module refuses before proving if the network
    sets aside more. Between that look and the sending the limit binds only a public payer: the
    wallet takes none for a private one, and may price it again up to twice.
65. **Collateral that somebody sends to a position's account during its closing is left there.**
    Moving it would cost a proof, for any amount. It shows afterwards and can be moved then.
66. **A proof can outlive the app, and that is waited out.** Closing Basecamp ends the wallet and the
    proof with it, and nothing was sent. If only the app is closed, the wallet may go on and send.
    The note written before the proof tells the next start, which watches the owner's nonce and
    sends nothing meanwhile. The module remembers
    what became of its last 32 private transactions, each under the name its note has. So after a
    start the app can say that the proof is still being made, and then follows the transaction or
    gives the reason why it wasn't sent. A module that was started again knows nothing; then the
    nonce tells.
67. **A restore asks the node through the app.** One question that gets no answer ends the wallet's
    search, and `lez_core` can't go on afterwards. On the public testnet two searches ended that
    way, after 86 and 34 minutes, both more than 90 % through. So for the time of a restore the app
    stands between them (`RestoreRelay`). It asks again, with longer and longer pauses, for up to 55
    seconds; the wallet waits 60. And it reads blocks ahead of the wallet, in memory and never more
    than 128 MB, so that a network that is gone for a minute or two isn't noticed. It listens on
    this computer only, on a port the system picks, under a random path that is new for each
    restore. It passes five reading questions and nothing else, to the one node in the wallet's
    settings, limits the size of questions and answers, and keeps no record: the questions name
    accounts. It ends with the restore.
    Measured on the public testnet on a small Linux computer, 37,407 blocks with stock `lez_core`
    code: 23 minutes and 1.5 GB, against 91 minutes with 9 layers and without the relay. If the
    small search isn't enough, the chain is read twice.
68. **No settings file names that address.** The wallet's settings are shared with the command line
    wallet and other apps. They keep the node's own address at all times. The wallet module reads
    the other one from a file beside them, which exists while it opens the wallet and is removed
    then. If the computer stops in that moment the file stays, nobody else reads it, and the next
    start of the app removes it.
69. **A restored wallet is used after the next start of Basecamp.** The module still asks the address
    that is gone, and it can't close a wallet. The app doesn't open the wallet before, says so, and sends
    nothing. Another app in the same Basecamp that uses the wallet before the restart gets network
    errors: it can't read or send. The wallet's file is complete by then, and other programs, which
    start from the shared settings, can use it at once.
70. **An account that wasn't used is used next time.** The one made for a position is kept in the
    app's settings until something is about to be sent from it. The next start takes it if it is
    still in the wallet, holds nothing and is in no note. Only one running copy of the app does so;
    a second one makes its own.
71. **A search can be made deeper.** It ends where a whole layer was never used, and says at how many
    accounts in a row that was. Whoever misses something can go on in the same wallet before the
    restart, two layers at a time up to 13, with the phrase again. The page names the depth the wallet
    module reached, also where a search went deeper by itself. After the restart the wallet
    counts as a finished one and is never replaced: then its folder has to be set aside first, and
    the phrase restored again. At 13 layers, 4,095 accounts of each kind, it ends whether or not the last
    are in use, and the message names that number. A restore counts as done only if the wallet has read as many blocks
    as the chain had when it began, and its list of accounts could be read.
72. **A wallet module that can't sign is named.** `lez_core` 0.8.1 was published in a build that signs
    nothing in the transactions this app makes, and the fixed build has the same version. The app
    gets an error number, or a refusal by the program, and neither says why. So where one of them
    comes up while the fee is worked out, the app tries out the simplest transaction there is, one
    unit of the network's token. If that is refused for more than money or the network, it says that
    the wallet module can't sign and needs a newer version. No proof is started.
73. **A step waits for a node that knows the last one.** Every step of the private way is signed by
    the owner. Before the next one the app reads the owner's nonce, and until that has moved it takes
    nothing from the same node. Otherwise an old read could have a step done again.
74. **An old copy of a wallet is named as a possible reason.** Private accounts are made from the
    recovery phrase in a fixed order, so a copy that doesn't know what another copy did makes the same ones
    again. The network takes such a payment, gives it an ID and never puts it in a block; neither
    the wallet's trial run nor the node says so (LEZ 0.4.1). The app can't know it in advance: the
    node can't be asked whether a private account was used. So for a private step that three blocks
    came without, it says that this can be the reason, that trying again won't help then, and what
    does. It doesn't say that it is the reason. The advice that a new transaction goes through if the
    network lost the old one is only given for public payments. Tried with real copies on a local
    chain: two payments of the old copy stayed out, no balance changed, and the wallet restored from
    its phrase had everything the newest copy had and could pay.
75. **An action that begins has the fees to end.** What is left to do is worked out again before
    every step, and so is whether the fees suffice. An action begun with just enough used to stop
    after its first two payments, for two reasons: steps that name more accounts take up to 2.5 %
    more than the transfer that is measured, and the network sets aside more from the position's
    account than from the private one that was measured first (8.43 and 8.35 million on a local
    chain). Now 5 % is counted on top, the position's account is measured as soon as it can pay for
    itself, and it is given a tenth of a fee more than the next look asks for. A fee that rises by
    more than that during the action can still stop it.
76. **Two gaps with fee money, closed before the first release of the private way.**
    *What the page didn't say.* It named the amount that goes to the position, and next to it the
    fee of one transaction out of several. Nobody could see that most of that amount isn't spent.
    Now the page says before the button what leaves the private accounts, the fees of all
    transactions together, and what stays with the position for later and comes back on closing.
    An opening takes clearly more than it spends, because each later top-up would be one more
    public payment to the position. Fees are estimated from the kind of each step, a little high.
    *What didn't come back.* A closing that first had to be given money for its fees didn't plan to
    return the rest: it stayed on the position's public account. Now it goes back to a private
    account, and a closing is given only what it needs.
    If fees rise while an action runs by more than a quarter (64), or by more than the margin covers, the action stops before the next
    step is proven or sent, says so, and goes on once the new numbers are confirmed. A fixed test
    goes through 90 cases: prices up to four times as high, from each of the first five steps on, with the least an
    action can begin with and with more. Up to a quarter more none stopped; from one and a half times the
    price the tightest did. All went on, and after closing exactly nothing was left on the public
    account. That test is a calculation with fees measured with stand-in proofs, not a run on a chain.
77. **Liquidated positions are read through RFP-014's module, and only the wallet's own.** The app
    has no auction code of its own. `liquidation_module` is an optional dependency, so the app opens
    without it; its interface is the file `interfaces/liquidation_module.lidl`, made from that
    module's header. Without the module, or if it is set to another stablecoin, the app says in one
    line that liquidated positions aren't shown, and why. It never says that nothing was liquidated
    unless the chain shows that: the engine takes no liquidations, or every block since the auction
    program began was read. A liquidated position stays on its account, empty, until its owner closes it, so the app
    asks about all public accounts of the wallet and not only about the listed positions. Every number is the chain's; one that is missing is called
    unknown. The program has no fixed penalty. What is lost is the liquidator's reward, which is
    shown, and the discount the buyers got, which can't be known from the chain.
    The collateral that is left is claimed by the account that owned the position. For a
    position opened from private accounts that account also receives it and pays, so the claim
    brings no other account into view and needs no proof. Moving it on to a private account is then
    the same step as after closing. Closing such a position, or moving its fees away, is refused until
    the claim is done. If the app can't tell, because the module is missing or hasn't read every
    block, closing an empty position takes a second, clear yes. Nothing is lost by it: the auction
    knows its owner by the account and not by the position, so the claim still works. It then takes two
    transactions, because a private account first has to give the owner the fee, with a proof.
78. **History isn't shown.** The RFP asks as an open question whether it can come from the chain.
    The program stores what a position is now, not how it came to be, and a LEZ node has no
    query by account. So history means reading every block. A node of one's own gives
    them, and the whole public testnet was 37,407 blocks, 1.5 GB and 23 minutes at the end of 2026.
    That shows each transaction that names the position, its time and its message, so deposits and
    repayments with their amounts; the debt after each needs the rates of that block worked out again.
    An indexer does this once for everybody, but whoever asks it tells it which
    positions are theirs. Notes kept by this app would be private and free, but start with
    the installation and are gone after a restore, so they can't be called the history.
79. **The private way is the module's, and the app shows it.** Which accounts belong together, the
    order of the steps, the fees set aside, the notes and what is left to do after a crash were first
    written in this app. Any other client would have had to copy them, and a copy that forgets the
    fee for the last step leaves money in public. Now `stablecoin_module` plans, notes, sends one
    step at a time and goes on; the app asks the person, shows the plan and the steps, and keeps its
    record of what it sent (29), as for everything public. The same 90 cases of 76 and 10,000
    random ones gave the same plans in both places before the app's copy was deleted.
    The module can know of a transaction that the app has no record of, sent by another app or
    before its record was lost. It isn't given up silently: for fifteen minutes the app refuses, then it
    says so, and only a second press sends another one. It goes out
    only with the nonce of the first (82), and the app says when it was the earlier one.
    The module's notes are a file in its own folder, one for each program and chain, so two apps on
    this device see the same. They name accounts and amounts, never a key or a phrase, and aren't
    encrypted. Whoever can read that folder learns which public accounts belong to one private position. The suite `stablecoin-module-private` goes through it
    without any app, and ends the module in the middle of a proof.
80. **The fee shown is for every transaction of an operation, and nobody pays more than the most that is
    shown.** Only the first one can be tried out: the later ones need what it changes. They are worked
    out from the price of gas at that moment and the gas each step took on the public testnet
    (TESTNET.md). Before, they followed from the first one's fee, by what that had taken in December.
    A repayment that took less gas then made the others look cheaper than they are: two closings on
    1 January 2027 showed 2,676,212 and cost 2,825,784. Beside the estimate stands the most it can
    cost: half as much again for every step. Each transaction is signed with its part as the limit, so the network
    can't take more. A step that would need more is not sent (`fee_rose`), and the app asks again.
    Half leaves room for the quarter of gas the wallet adds and for a price that rises for some blocks.
    Without a price nothing can be agreed to, so nothing is sent. The module's `prepareHolding` makes
    the account for the stablecoins, because `token_module` takes no limit. For the private way the
    module names the most. Where a private account pays, no limit is signed: the wallet can raise the
    fee while it proves, and the page says so.
81. **An amount that would be ignored is refused.** The module's private calls answer `bad_request` to
    an amount that the operation doesn't take, unless it is zero. Hiding moves all of a token, and a
    caller who asked for a part of it found all of it moved.
82. **What is sent in place of a transaction has its nonce, or isn't sent.** Two at the same nonce can't
    both go through. But the wallet picks the nonce when it makes the transaction, so a given-up
    one that landed shortly before had the next nonce for its successor, and both went through: a
    second withdrawal, or a second mint. Now the nonce of the given-up one is kept, and compared when
    the next is planned and again right before the wallet makes it, after the trial. A gap of moments
    stays there, because the wallet takes no expected nonce (logged for Logos). Going on with one
    position gives up what is out for that one only.
83. **An end that nobody saw isn't called done.** If the nonce has moved and no receipt says why, the last
    transaction went through, failed, or was overtaken. In the middle of an action the chain shows which,
    because the next step is worked out from it. At the end the module answers `unsure`. A closing is
    done when the position is gone; otherwise it stays noted as begun.
84. **Each step counts with what it costs, and several private accounts can pay for an action.** The
    closing of a position on the public testnet was refused for its fees on 1 January 2027, about
    half a million short, although its account held enough. Two reasons. Every step without a proof
    counted as half a proven one, 2.6 million, and takes 0.15 to 2.3 million. Now it counts with its
    gas at today's price, and a proven one with what a trial of a proven transfer costs. And only
    one private account could give the position its fees. Moving more to a private account, as the
    page advised, made a second one and didn't help. Now the largest gives first, then the next. An
    account that gives all it can shows by the amount what it held, as for collateral (53). The page
    names an amount that is enough: it counts the fee of moving it and the fee of sending it on.
    Bringing unused fees back isn't counted as needed. An action that had just enough otherwise
    asked for more in the middle, once the private account could no longer pay for the last step.
    A closing lists that step only if somebody can pay for it in the end; otherwise the page says
    before the button how much stays on the position's public account.
85. **Moving something to private never brings money for fees into the open.** Where the public account
    can pay for one of the two transactions and not for both, a private account now pays for each.
    Before, it first sent the public account what a position gets for its later fees.
86. **An account for a new position, or to repay from, is looked up on the chain each time.** One that
    ever signed, holds something or can't take tokens any more is passed over, also in the
    session that made it, and after a restore that didn't find it. If the network doesn't
    answer, the app says so and makes no position. An opening that the network took and reverted
    stands in public, so its account isn't used for the next one.
87. **The module looks too before a position starts on an account.** An account without a note that
    ever signed is refused for a private opening (`owner_used`), and one that a private opening
    used isn't offered for a public one. The app passed over such accounts already; another program
    that uses the module didn't have to.
88. **Time asleep is not the silence of the network.** If the app asks much later than it meant to,
    the computer slept. The three minutes of silence after which a transaction counts as unconfirmed
    start anew then. Before, a laptop that woke up said "No confirmation yet" at the first question
    its network didn't answer, and found the outcome only at a later one.
89. **A wallet is made only where none is.** The app looks for a file, and for a wallet that is open,
    right before it makes one. The wallet library would write over what is there. A copy that is
    being restored is waited for. Until the phrase of a new wallet is here to be shown, the wallet
    is marked as unfinished, as in a restore: if making it takes longer than two minutes, no app
    opens it, because nobody ever saw its phrase. After a restart the app offers to make another,
    and keeps the first beside it.
90. **An unfinished wallet isn't opened later either.** The mark is looked at each time a wallet is
    opened, not only when the app starts, because a second copy of Basecamp can be restoring it.
    A restore that can't begin, for example without a node's address, leaves neither mark nor lock.
    A deeper search that breaks off asks for a restart at once: trying again can't work before it.
91. **"Add account" counts as agreed to public use only if the account is new.** After a restore that
    missed some, the wallet makes an old one again. One the chain knows is passed over. If the
    network doesn't answer, the account is made, and the app asks before its first public use.
92. **The phrase of a new wallet and the passwords are emptied when the dialog closes.** A copied
    phrase stays on the clipboard, and the page says so. The name and password in a node's
    address are never shown.
93. **The claim names who pays the fee, and nobody else does.** If another account would pay by the
    time of the press, nothing is sent and the page shows it. For other actions 48 holds.
94. **The note of a finished action goes, the money doesn't.** What is left on a position's accounts
    stays visible on the Privacy page and can be moved from there, and the accounts stay marked as
    private.
95. **A new wallet isn't finished until somebody says that they have its phrase.** The phrase is shown
    once and can't be shown again. If Basecamp ends meanwhile, the next start doesn't open the wallet
    but says so, and offers two things: open it, for who has the words, or make another. The first one is
    then kept beside it under another name. While the phrase is on the screen, other apps and other
    copies of Basecamp neither open nor replace that wallet.
96. **A wallet that can't be saved says so beside its phrase.** Only saving writes its file. On a full
    disk the words are all there is, so the page says to write them down and to restore from them
    later. If not even a mark can be written, nothing is begun, and the page says that the disk may be
    full. No answer from the wallet module while it makes a wallet isn't a refusal: the app asks for a
    restart.
97. **"Restored" is noted for the one wallet that is restored, before the search starts.** The app asks
    before the first public use of an account of such a wallet. Before, the note went to whichever
    wallet was opened next.
98. **The Privacy page says that part of a fee comes back later.** The network sets aside more for a
    private fee than it takes, and sends the rest to a one-time address of the payer. The wallet
    finds it there and uses it in that account's next payment, but leaves it out of the balance.
    `lez_core` can't list it, so the app can't name the amount. On the testnet it was 6,475,655
    after the first run: 3,237,515 and 3,238,140 on two accounts, as the receipts of `caf485c3` and
    `c87eb237` say. Everything else on the page added up, account by account.
