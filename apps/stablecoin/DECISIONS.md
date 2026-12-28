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
   projections call `stablecoin_core`. Maximums are first divided out and then
   confirmed with the program's own health check, so rounding cannot make the module
   offer an amount the program refuses at that snapshot. Another client or the
   administrator can still change the state before the transaction lands.
5. **The button suggests an amount with a margin; the limit is only named.** The exact
   maximum is true now and can be too much a moment later, because the fee accrues
   until the transaction lands. So the limit the app names is the one that still
   holds two minutes from now. A position at that limit falls below the minimum within
   minutes to hours from the fee alone, so there is no "Max" for minting and
   withdrawing: "Suggest" fills in what keeps the user's warning margin. An amount
   between the named limit and the exact one is blocked with an explanation: the
   program would take it now, but might refuse it on arrival and still charge the
   network fee. On small positions the two are equal, because the fee of two minutes
   is far below one unit.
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
10. **Repaying in full authorises the debt as it will be in two minutes, and never more
    than the preview showed.** The program burns only what is owed when the transaction
    runs. Debt another client adds after the preview is not repaid silently: the action
    stops and shows the new amount. If the account holds less than the authorised amount,
    the app says how much is missing before anything is sent.
11. **A receipt decides, not inclusion.** An included transaction can still have
    been rejected by the program. The app asks the sequencer for the receipt, treats a
    rejection as a failure, and reads the position again. After three minutes without
    a receipt it says that it does not know (22).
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
    than were minted, that this
    version of the program can't take collateral, and that liquidation is planned.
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
    reading. "Before" is measured by the owner's nonce at submission, not by comparing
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
    until the chain settles it. The record is stored before the transaction is sent, so
    it survives a restart of the app.
23. **A receipt or the nonces settle an unknown transaction.** A transaction is valid for
    one nonce of each signer, and transactions don't expire. With an id, the receipt
    decides. A nonce that moved while no receipt for the id exists means that another
    transaction took the place. Without an id, a moved nonce shows only that the
    transaction isn't waiting any more; the app then says to compare the position.
24. **Waiting can be stopped, with a warning.** A sequencer can lose its queue, and then
    no nonce ever moves. After three minutes the user can stop waiting. The app keeps the
    old transaction in mind: while its nonce is unused, each later action warns that the
    old one may still go through.
25. **The preview is redone at the click.** If the verdict, a warning or the maximum
    changed, or a ratio moved by more than 1 part in 10,000, the new preview is shown and
    nothing is sent. The tolerance is there because the fee moves the ratio every second.
26. **Check and send are not atomic.** The wallet picks the nonce when it sends, and
    `lez_core` has no way to name it. Another client's transaction that lands in the
    moment between the last check and the send is not noticed. The program's own checks
    still apply, and a repayment still can't burn more than was agreed to.
27. **A number that could mean two things is refused.** "1,5" is not 15. Commas are
    accepted only as complete groups of three digits.
28. **Amounts owed are never shortened.** Debt, shortfalls and burns are shown in full.
    Other amounts are shortened, except where a before and after would look the same.
