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
   confirmed with the program's own health check, so a rounding difference cannot
   offer an amount the program refuses.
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
   lowers the ratio into that margin: adding collateral never asks for caution.
8. **Projections assume both rates stay as they are** and that the protocol is updated
   at least once every seven days. Without the second assumption, the fee pauses and
   a long projection would look better than it is. The search for the time to the
   minimum stops at ten years.
9. **Repay and close is a sequence the chain drives.** The program has one operation
   per transaction. Before each step the module reads the position and picks the
   next: repay, withdraw, close. Stopping halfway leaves a valid position, and the
   same button continues from there.
10. **Repaying in full authorises the debt as it will be in two minutes.** The program
    burns only what is owed when the transaction runs. If the account holds less, the
    app says how much is missing before anything is sent.
11. **A receipt decides, not inclusion.** An included transaction can still have
    been rejected by the program. The app asks the sequencer for the receipt, treats a
    rejection as a failure, and reads the position again. After three minutes without
    a receipt it says that it does not know, and does not send again.
12. **A stale price feed is explained and disables nothing.** No borrower operation
    reads the feed. It only holds back changes of the redemption rate. Disabling
    actions would claim a rule the program does not have.
13. **Frozen disables opening, minting, and withdrawing while there is debt,** the
    three things the program rejects.
14. **Preview on the page, no second dialog.** The preview sits between the amount and
    the button, and the button stays off until the preview is for exactly the amounts
    shown. A dialog would repeat the same numbers.
15. **The fee estimate is the wallet's dry run** of the first transaction of an action.
    Later ones can't be simulated, because they depend on the earlier ones.
16. **Amounts are whole base units.** The token program stores no decimals, so the app
    does not invent a decimal point.
17. **Risk wording names what can happen, in order of what the borrower can't
    control:** the fee, the redemption price, the administrator. It says that this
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
    reading. A position counts as closed only after a confirmed close that a later
    read agrees with; an account that couldn't be read is reported as that.
21. **A failed trial run blocks.** If the wallet's dry run says that the program would
    reject the transaction, the app shows the reason and doesn't offer to send it.
