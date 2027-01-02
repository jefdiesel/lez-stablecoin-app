.pragma library

// Text only. Every amount, ratio and time arrives as a decimal string and stays one:
// these functions insert separators, cut and join, and never calculate.

function clean(value) {
    return String(value === undefined || value === null ? "" : value)
}

// What a person may type as a whole number: "1234567", or "1,234,567" with one kind of
// separator between groups of three. Anything else is empty: "1,5" is not 15, and
// "1.234" could be a decimal.
function digitsOf(typed) {
    var text = clean(typed).trim()
    if (!/^[0-9]+$/.test(text)) {
        if (!/^[1-9][0-9]{0,2}([,_' \u00a0\u202f][0-9]{3})+$/.test(text))
            return ""
        var separators = text.replace(/[0-9]/g, "")
        if (separators.split(separators[0]).join("") !== "")
            return ""
        text = text.replace(/[^0-9]/g, "")
    }
    return text.replace(/^0+(?=[0-9])/, "")
}

function isZero(value) {
    return /^0*$/.test(clean(value))
}

function group(value) {
    var text = clean(value)
    var dot = text.indexOf(".")
    var whole = dot < 0 ? text : text.slice(0, dot)
    return whole.replace(/\B(?=(\d{3})+(?!\d))/g, ",") + (dot < 0 ? "" : text.slice(dot))
}

var SUPERSCRIPT = ["⁰", "¹", "²", "³", "⁴", "⁵", "⁶", "⁷", "⁸", "⁹"]

function scaled(digits, length) {
    var power = String(length - 1).split("").map(function(d) { return SUPERSCRIPT[Number(d)] })
    return digits[0] + "." + digits.slice(1, 4) + " × 10" + power.join("")
}

// Up to 24 digits in full, because amounts beside each other must be easy to compare, and
// a token with 18 decimals needs 19 for one of it. Longer ones are cut (not rounded) to four
// digits: 1.234 × 10²⁵. The whole value is one copy away.
function amount(value) {
    var text = clean(value)
    return isShortened(text) ? scaled(text, text.length) : group(text)
}

// An amount owed or missing: in full as long as it can be read, and then rounded up. A
// cut one would name less than it takes.
function owed(value) {
    var text = clean(value)
    if (!isShortened(text))
        return group(text)
    if (/^[0-9]{4}0*$/.test(text))
        return scaled(text, text.length)
    // The four digits shown, counted one up.
    var head = String(Number(text.slice(0, 4)) + 1)
    return scaled(head, text.length + head.length - 4)
}

// Two amounts to compare. Shortened they can look the same although they differ; then
// both are shown in full.
function pair(before, after) {
    var a = clean(before), b = clean(after)
    return a !== b && amount(a) === amount(b) ? [group(a), group(b)] : [amount(a), amount(b)]
}

// The same text, which may go on to the next line after a separator.
function breakable(text) {
    return clean(text).replace(/,(?=[0-9])/g, ",\u200b")
}

function isShortened(value) {
    return /^[0-9]{25,}$/.test(clean(value))
}

function percent(value) {
    var text = clean(value)
    if (text === "")
        return "–"
    var whole = text.replace("-", "").split(".")[0]
    return whole.length > 5 ? qsTr("over 100,000%") : group(text) + "%"
}

function shortId(id) {
    var text = clean(id)
    return text.length > 13 ? text.slice(0, 6) + "…" + text.slice(-4) : text
}

function plural(count, one, many) {
    return clean(count) === "1" ? one : many
}

// The rule behind an error code, in words a first-time borrower can act on.
function explain(code, reason) {
    switch (clean(code)) {
    case "": return ""
    case "protocol_frozen":
        return qsTr("The protocol is frozen. Opening, minting, and withdrawing while you have debt are switched off until it is unfrozen. You can still deposit, repay and close.")
    case "position_undercollateralized":
        return qsTr("This would put the position below the minimum ratio. Use a smaller amount, or add collateral first.")
    case "debt_below_minimum":
        return qsTr("A position's debt must be either zero or at least the protocol's minimum debt. Change the amount, or repay everything.")
    case "debt_ceiling_exceeded":
        return qsTr("The protocol has reached the most it may lend in total. Use a smaller amount or try later.")
    case "withdraw_amount_exceeds_collateral":
        return qsTr("That is more collateral than the position holds.")
    case "insufficient_collateral_balance":
        return qsTr("The account you are paying from doesn't hold that much collateral.")
    case "insufficient_stablecoin_balance":
        return qsTr("The account you are repaying from doesn't hold enough stablecoins. The fee makes a full repayment cost a little more than you minted.")
    case "redemption_price_zero":
        return qsTr("The redemption price has fallen to zero, so the program refuses this operation.")
    case "no_debt": return qsTr("There is no debt to repay.")
    case "no_collateral": return qsTr("There is no collateral to withdraw.")
    case "already_initialized": return qsTr("This account already has a position.")
    case "collateral_amount_overflow":
    case "normalized_debt_overflow":
    case "stablecoin_supply_overflow":
        return qsTr("That amount is larger than the program can store.")
    case "repayment_too_small":
        return qsTr("That is too little to lower the debt: the program would take the stablecoins and leave the debt as it is. Use a larger amount.")
    case "invalid_numeric_value": return qsTr("Enter a whole number, digits only.")
    case "wallet_unavailable": return qsTr("Connect your wallet first.")
    case "fee_payer_unread":
        return qsTr("The network didn't answer when the app asked for your balances, so it doesn't know yet whether the account that pays the network fee has enough. Nothing was sent. It asks again within half a minute.")
    case "fee_payer_read":
        return qsTr("The app has read your balances now. Nothing was sent. Press the button again.")
    case "fee_payer_required":
        return qsTr("No public account in this wallet can pay the network fee. Fund one, then choose it as the fee payer in the wallet menu.")
    case "program_header_unavailable":
    case "program_binary_mismatch":
    case "program_not_the_pinned_one":
        return qsTr("The program's code couldn't be read from the network, or isn't the code this app knows it by. The app doesn't run it, and nothing was sent.")
    case "program_not_known":
        return qsTr("This app doesn't know one of the programs here, so it doesn't run it for a private transaction. Nothing was sent.")
    case "clock_not_known":
        return qsTr("The network runs another version of its clock program than this app knows, so nothing was sent. Actions from private accounts that ask it for the time wait for an update of this app. The public way still works.")
    case "invalid_program_images":
        return qsTr("The list of program images set on this computer can't be read. Nothing was sent.")
    case "wallet_submission_failed":
        return clean(reason) !== ""
            ? qsTr("The wallet tested the transaction and did not send it: %1").arg(reason)
            : qsTr("The wallet did not send the transaction, and gave no reason.")
    case "fee_payer_short":
        return qsTr("The account that pays the network fee doesn't hold what the network sets aside for it now. Either it holds too little, or the network got busier and the price of its fee rose after the estimate. The network sets aside more than the fee usually comes to, and gives the rest back. Nothing was sent. Add to that account, choose another fee payer in the wallet menu, or wait until the network is less busy and try again.")
    case "preview_changed":
        return qsTr("Something changed since you saw this: the position, the protocol's rules or the price. Nothing was sent. Look at the new numbers, then press the button again.")
    case "earlier_transaction":
        return qsTr("An earlier transaction you stopped waiting for has been settled since: it went through, or another one took its place. Nothing new was sent. Look at the position as it is now, then press the button again.")
    case "earlier_elsewhere":
        return qsTr("Something was sent for this position before and has no result yet. This app has no note of it, so another app sent it or the note is gone. Nothing was sent now. Try again when fifteen minutes have passed since it was sent.")
    case "earlier_give_up":
        return qsTr("Something was sent for this position more than fifteen minutes ago and has no result. This app has no note of it. It may still go through. Nothing was sent now. Press again to send this one in its place. Right before it does, the app looks whether the earlier one went through, and then sends nothing.")
    case "earlier_went_first":
        return qsTr("The earlier transaction for this position most likely went through after all. So this one was not sent, or can no longer go through.")
            + (clean(reason) !== "" ? " " + qsTr("The earlier one is %1.").arg(breakable(clean(reason))) : "") + " " + qsTr("Check the position, then start what is left if you still want it.")
    case "earlier_settled":
        return qsTr("Nothing new was sent. A transaction you stopped waiting for isn't waiting any more. Read the notice about it first.")
    case "earlier_waiting":
        return qsTr("An earlier transaction you stopped waiting for can still go through. Nothing new was sent. Read the notice about it, then press the button again if you want to go on.")
    case "records_unread":
        return qsTr("The app can't tell yet whether an earlier transaction is still on its way, so it sends nothing. It needs the network's address, the program and its own notes on this device for that, and keeps trying.")
    case "records_damaged":
        return qsTr("The app's notes about sent transactions on this device are damaged: %1. One may still be on its way. Compare your positions with what you last did, and wait a few minutes if you sent something recently. When you go on, the app keeps the damaged file under another name and takes over what it can still read.").arg(clean(reason))
    case "records_denied":
        return qsTr("The app isn't allowed to read its notes about sent transactions: %1. Until it can, it can't tell whether one is still on its way, so it sends nothing. Give your user permission to read and write that file and its folder. The app tries again by itself.").arg(clean(reason))
    case "aside_failed":
        return qsTr("That didn't work, and nothing was changed: the app couldn't keep a copy of the damaged file and write a new one. Check that the disk isn't full and that the app may write to this file and its folder: %1. Then try again.").arg(clean(reason))
    case "records_busy":
        return qsTr("Another running copy of this app is using the notes about sent transactions. Nothing was sent from here. Try again in a moment.")
    case "stopped_elsewhere":
        return qsTr("You stopped waiting for this in another running copy of the app, so the steps that were left are not sent. Look at the position, then go on from there if you still want to.")
    case "check_unanswered":
        return qsTr("The network didn't answer when the app checked this just before sending it, so nothing was sent for it. Check the connection, look at the position, then try again.")
    case "records_taken":
        return qsTr("Another running copy of this app just sent a transaction that isn't settled yet. Nothing was sent from here. Wait until it is settled, then look at the position again.")
    case "fee_payer_changed":
        return qsTr("The account that pays the network fee changed while the app was checking. Nothing was sent. The wallet menu shows the one that pays now. Press the button again if that is right.")
    case "position_unseen":
        return qsTr("The opening is confirmed, but the network hasn't shown the new position to the app yet. So this step wasn't sent, and nothing was minted. Wait until the position is in the list, then mint from its page.")
    case "holdings_incomplete":
        return qsTr("Some of your token accounts couldn't be read, so one you have may be missing here. The app uses those it could read, and keeps trying.")
    case "holdings_unread":
        return qsTr("Some of your token accounts couldn't be read, so the app can't tell whether you already have one for this stablecoin. Nothing was sent. It keeps trying.")
    case "holding_found":
        return qsTr("The app has now found your account for this stablecoin and will use it. Nothing was sent. Look at the preview, then press the button again.")
    case "trial_failed":
    case "would_revert":
        return qsTr("The wallet tried this out and the program refused it, so it wasn't sent and cost nothing.")
            + (clean(reason) !== "" ? " " + qsTr("The program said: %1").arg(clean(reason)) : "")
    case "transaction_reverted":
        return qsTr("The transaction was included but the program rejected it, so nothing changed. The network fee was still charged.")
    case "submission_unknown":
        return qsTr("The wallet didn't say whether the transaction was sent. It may still go through. The app keeps checking, and sends nothing else until it knows.")
    case "inclusion_timeout":
        return qsTr("No confirmation yet. The network doesn't answer, or it hasn't taken the transaction for unusually long. It was sent and may still go through. The app keeps checking, and sends nothing else until it knows.")
    case "still_working":
        return qsTr("This computer is still making the proof for this, from before the app was closed. Nothing is sent before the proof is done. The app waits for it, and sends nothing else until then.")
    case "restored":
        return qsTr("This was sent earlier, and the app has no result for it yet. It is checking what became of it, and sends nothing else until it knows.")
    case "untouched":
        return qsTr("Most likely this was never sent. At least ten blocks have come since, and none of the accounts that sign it has sent anything. You can press \"Stop waiting\" and do it again with the same accounts. Right before it sends, the app looks whether the first one went through after all.")
    case "receipt_unavailable":
        return qsTr("This wallet runs its own sequencer, which can't be asked whether a transaction succeeded. The app can only see when it is no longer waiting.")
    case "outcome_unreadable":
        return qsTr("The transaction is probably no longer waiting: it went through, failed, or was replaced by another one from the same account. The app can't tell which, and it may still go through. Check the position's numbers before you try again, so that you don't do it twice.")
    case "transaction_replaced":
        return qsTr("Another transaction from the same account probably went first, so this one can no longer go through. Check the position before you try again.")
    case "other_chain":
        return qsTr("The account is at an earlier state here than when this was sent. Either the wallet is on another network now, or the network started over. The app keeps its note and keeps checking.")
    case "interrupted":
        return qsTr("That transaction went through. The steps after it are not sent from here: the confirmation came more than fifteen minutes after it was sent, or it was sent before the app was restarted or by another running copy of it. Such a copy may still send them. Check the position first, then start what is left if you still want it.")
    case "not_recorded":
        return qsTr("The app couldn't write down what it was about to send, so it sent nothing. Without that note it couldn't tell later whether it went through. Check that the disk isn't full and that the app may write to this file and its folder: %1").arg(clean(reason))
    case "mint_too_late":
        return qsTr("The blocks before this step took so long that the mint would now be too close to a limit, so it wasn't sent. The position is open. Mint a little less from its page.")
    case "withdraw_too_late":
        return qsTr("Making the proof took so long that the withdrawal would now be too close to a limit, so it wasn't sent. Withdraw a little less.")
    case "position_changed":
        return qsTr("The position is not what this step was for: something else changed it. Nothing was sent for this step. Look at its current state, then continue.")
    case "account_read_failed":
        return qsTr("An account could not be read from the network. Check the connection and try again.")
    case "config_missing":
        return qsTr("This app doesn't know which stablecoin program to use. Set STABLECOIN_PROGRAM_ID for Basecamp and restart it.")
    case "not_initialized":
        return qsTr("The stablecoin program is deployed but has not been set up yet.")
    case "position_not_found": return qsTr("This position no longer exists.")
    case "private_native_none":
        return qsTr("None of your private accounts holds enough of the network's token for a fee. Open the Privacy page and move some there first.")
    case "private_native_short":
        return qsTr("Your private accounts don't hold enough of the network's token for the fees of this position.") + " "
            + (clean(reason) !== "" && !isZero(reason) ? qsTr("Move at least %1 more there on the Privacy page, all at once.").arg(breakable(owed(reason)))
                                                       : qsTr("Move some there on the Privacy page."))
    case "not_worth_moving":
        return qsTr("Moving this to a private account costs more than there is, or no private account can pay for it. From your wallet you can send it to another public account for a small fee. That shows both are yours.")
    case "more_than_there_is": return qsTr("That is more than this account has.")
    case "a_fee_stays":
        return qsTr("No private account can pay the fee, so the fee has to stay here. At most %1 can move.").arg(amount(reason))
    case "private_collateral_short":
        return qsTr("Your private accounts don't hold that much collateral.") + shortText(reason)
    case "private_stablecoin_short":
        return qsTr("Your private accounts don't hold enough stablecoins. The fee makes a full repayment cost a little more than you minted.") + shortText(reason)
    case "owner_in_use":
        return qsTr("This position was opened from public accounts, and its account can't take collateral from private ones. Use your public accounts for it.")
    case "account_not_made": return qsTr("The wallet could not create the accounts this needs. Nothing was sent.")
    case "private_estimate_failed":
        return qsTr("The wallet couldn't work out the fee. Most often no single private account holds enough of the network's token: one account has to hold a whole fee. Nothing was sent. Move some there on the Privacy page, or try again.")
    case "private_trial_failed":
        return qsTr("The wallet tried this step out and couldn't do it, so nothing was sent for it. Most often the private account that pays the fee holds too little. Move some of the network's token to private on the Privacy page, then continue.")
    case "wallet_cannot_sign":
        return qsTr("The Logos wallet module in this Basecamp can't sign this yet. Nothing was sent. It needs a newer version.")
    case "opening_is_private":
        return qsTr("This opening has had something from your private accounts. Finish it from there, or take it back first.")
    case "fee_rose":
        return qsTr("The fee, or the number of transactions, went up since it was shown. Nothing was sent. Look at the new numbers and confirm again.")
    case "fees_went_up":
        return qsTr("Network fees went up while this ran: by more than a quarter, or so that the position's account no longer has enough for the rest. Nothing was sent for this step, and what is done stays. Continue from here: the app first shows the new numbers.")
    case "position_is_private":
        return qsTr("This position was opened from private accounts. Doing this from public ones would show that both are yours, so it wasn't sent. The page is being read again and then offers the private way.")
    case "may_be_private":
        return qsTr("The app doesn't know whether these accounts belonged to a position from private accounts: %1. That happens after a wallet was restored, and with accounts from other apps. Used in public now, they show that they, and everything they did before, are yours. Nothing was sent. You can also choose another fee payer in the wallet menu.").arg((reason || []).map(shortId).join(", "))
    case "liquidations_unread":
        return qsTr("This position is empty, and the app can't tell whether it was liquidated: the Liquidations app isn't here, isn't set to this stablecoin, or hasn't read all blocks. If it was, some collateral may still be yours. You can claim it after closing too, but a private account then has to give this one the fee again. Nothing was sent.")
    case "position_unsure":
        return qsTr("The app couldn't read yet whether this position was opened from private accounts. It keeps trying, so that it doesn't show a public account of yours by mistake.")
    case "holding_is_private":
        return qsTr("The chosen token account belongs to a position from private accounts. Using it here would show that both are yours. Nothing was sent.")
    case "fee_payer_private":
        return qsTr("The chosen fee payer belongs to a position from private accounts. Paying from it would show that both are yours. Nothing was sent. Choose another fee payer in the wallet menu.")
    case "nothing_to_claim": return qsTr("Nothing is left to claim from this auction. Nothing was sent.")
    case "auction_running": return qsTr("This auction is still running. What is left can be claimed once its debt is covered. Nothing was sent.")
    case "claim_payer_changed": return qsTr("Another account would pay the fee now than the one shown. Nothing was sent. Look at the new one, then claim again.")
    case "claim_changed": return qsTr("The auction isn't what was shown any more. Nothing was sent. Look at the new numbers, then claim again.")
    case "claim_refused":
        return qsTr("The program refused this claim, so nothing was sent.") + (clean(reason) ? " " + qsTr("Its words: %1").arg(clean(reason)) : "")
    case "claim_first":
        return qsTr("Collateral from the liquidation of this position isn't claimed yet. Claim it first: closing takes away the fees that pays with. Nothing was sent.")
    case "no_collateral_account":
        return qsTr("None of your public accounts can hold this collateral yet. Nothing was sent.")
    case "liquidations_missing": return qsTr("The Liquidations app isn't installed any more. Nothing was sent.")
    case "wallet_busy": return qsTr("The wallet is busy with something else. Nothing was sent. Try again in a minute.")
    case "estimate_unavailable": return qsTr("The wallet couldn't work out the fee. Nothing was sent. Try again.")
    case "notes_newer": return qsTr("A newer version of this app wrote the notes about your private positions on this device. Nothing was sent. Update the app.")
    case "notes_unread":
    case "notes_nowhere": return qsTr("The app can't read its notes about your private positions on this device, so it can't tell which accounts belong to them. Nothing was sent. Try again in a moment.")
    case "owner_used": return qsTr("This account was used before, so a private position can't start on it. Choose a new one. Nothing was sent.")
    case "account_not_in_wallet": return qsTr("An account this needs isn't in the open wallet. Nothing was sent.")
    case "action_not_found": return qsTr("Something else went on with this meanwhile. Nothing more was sent from here. Look at the position, then start again if you still want to.")
    case "operation_running": return qsTr("Another action is still running.")
    case "operation_unresolved": return qsTr("The last transaction isn't settled yet. Wait until it is, or stop waiting for it first.")
    default: return qsTr("Something went wrong (%1).").arg(code)
    }
}

function shortText(missing) {
    return clean(missing) !== "" && !isZero(missing) ? " " + qsTr("You are short by %1.").arg(breakable(owed(missing))) : ""
}

// What a finished action left on the public account it was about, in the network's token.
function leftBehind(flow, funds) {
    if (!flow || flow.state !== "done" || (flow.kind !== "close" && flow.kind !== "hide"))
        return ""
    const rows = funds && funds.exposed ? funds.exposed : []
    for (let i = 0; i < rows.length; ++i)
        if (rows[i].id === flow.ownerId && !isZero(rows[i].native))
            return qsTr("%1 of the network's token is still on the public account %2. The Privacy page can move it if it is worth more than the fee. From your wallet you can also send it to another public account for a small fee, but that shows both are yours.")
                .arg(amount(rows[i].native)).arg(shortId(rows[i].id))
    return ""
}

function assetName(asset) {
    switch (clean(asset)) {
    case "native": return qsTr("Network token")
    case "collateral": return qsTr("Collateral")
    case "stablecoin": return qsTr("Stablecoins")
    default: return ""
    }
}

// Before the first proof here nobody knows how fast this computer is.
function proofTime(proofs, seconds) {
    var minutes = Math.max(1, Math.round(proofs * (seconds > 0 ? seconds : 300) / 60))
    return minutes === 1 ? qsTr("about 1 minute") : qsTr("about %1 minutes").arg(minutes)
}

// What anybody can read in the step afterwards. Checked against the transactions themselves:
// see DECISIONS.md.
function becomesPublic(name) {
    switch (clean(name)) {
    case "fund": return qsTr("Public: the position's new account and the amount it gets. Not where it came from.")
    case "keep": return qsTr("Public: the position's account can now hold the collateral token.")
    case "supply": return qsTr("Public: how much collateral the position's account gets. Not where it came from.")
    case "open": return qsTr("Public: the position and its collateral.")
    case "purse":
    case "back": return qsTr("Public: that the position's account paid for a private account. Not which one.")
    case "mint": return qsTr("Public: the amount, and the position's private account for stablecoins it goes to, the same one each time.")
    case "till": return qsTr("Public: a second account, paid for by the position's.")
    case "settle": return qsTr("Public: the amount set ready for the repayment. Not where it came from.")
    case "repay": return qsTr("Public: the repayment.")
    case "deposit": return qsTr("Public: the added collateral.")
    case "withdraw": return qsTr("Public: the amount, and the position's private account for collateral it goes to, the same one each time.")
    case "close": return qsTr("Public: that the position is closed.")
    case "claim": return qsTr("Public: the amount, and that it goes to the position's own account.")
    case "sweep":
    case "hidecoins":
    case "unlock":
    case "refund": return qsTr("Public: the amount, and the private account it goes to.")
    default: return ""
    }
}

// Why an amount the program would take now isn't sent, and what helps. More of it helps a
// repayment that would fall short, less of it a mint or a withdrawal.
function explainLater(operation, preview) {
    const within = clean(preview.allowanceText)
    const code = clean(preview.violationLater)
    const paying = operation === "repay" || operation === "close"
    if (code === "insufficient_stablecoin_balance")
        return qsTr("You have just enough now, but the fee would outgrow it within %1, before the transaction is sure to land. Repay part of the debt, or get a few more stablecoins.").arg(within)
    if (code === "debt_below_minimum" && paying)
        return qsTr("This covers the whole debt now, but the fee would outgrow it within %1, before the transaction is sure to land. The rest would be less than the minimum debt, and the program refuses that.").arg(within)
            + " " + (operation === "close" ? qsTr("The app takes a new amount that covers it.") : qsTr("Press All for an amount that covers it."))
    if (code === "repayment_too_small")
        return qsTr("This lowers the debt now, but within %1, before the transaction is sure to land, it would be too little to. Use a little more.").arg(within)
    if (code === "position_undercollateralized" || code === "debt_ceiling_exceeded")
        return qsTr("This is within the limit now, but the fee or the redemption price would break it within %1, before the transaction is sure to land. Use a little less.").arg(within)
    return explain(code)
}

// What stands in the way of an operation as previewed, or empty.
function objection(operation, preview) {
    if (!preview)
        return ""
    if (preview.allowed)
        return clean(preview.violationLater) === "" ? "" : explainLater(operation, preview)
    const code = clean(preview.violation) || clean(preview.violationLater)
    if (code === "debt_below_minimum" && operation === "close")
        return qsTr("The debt has grown past the amount the app had worked out. It takes a new one.")
    if (code === "debt_below_minimum" && operation === "repay")
        return qsTr("What is left of the debt must be at least the protocol's minimum debt, or nothing. Press All to repay everything, or use a smaller amount.")
    if (code === "debt_below_minimum" && operation === "open")
        return qsTr("A debt must be at least the protocol's minimum debt. Mint more, or leave the amount empty to only lock collateral.")
    if (code === "debt_below_minimum" && operation === "mint")
        return qsTr("A debt must be at least the protocol's minimum debt. Mint more.")
    return explain(code)
        + (preview.shortBy && !isZero(preview.shortBy) ? " " + qsTr("You are short by %1.").arg(breakable(owed(preview.shortBy))) : "")
}

// The answer to a click that sent nothing.
function refusal(operation, result) {
    const why = clean(result.error) === "preview_changed" ? objection(operation, result.preview) : ""
    return why === "" ? explain(result.error, clean(result.error) === "may_be_private" ? result.accounts : result.reason) : qsTr("Nothing was sent.") + " " + why
}

// The part of an estimate that the user agrees to.
function priceOf(estimate) {
    return { estimatedFee: clean(estimate.estimatedFee), feeEach: clean(estimate.feeEach), gasPrice: clean(estimate.gasPrice), setAside: clean(estimate.setAside) || "0",
             transactions: clean(estimate.transactions), limits: estimate.limits || ({}) }
}

// What became of a transaction the user stopped waiting for.
function settledTitle(entry) {
    return entry.settled === "applied" ? qsTr("The transaction you stopped waiting for went through")
        : entry.settled === "reverted" ? qsTr("The transaction you stopped waiting for was refused")
        : entry.followed ? qsTr("One of your transactions went through")
        : qsTr("The transaction you stopped waiting for probably went through")
}
function settledText(entry) {
    return entry.settled === "applied" ? qsTr("The network has carried it out. If you do it again, it comes on top.")
        : entry.settled === "reverted" ? qsTr("It was in a block, but the program refused it. No tokens moved, and only the network fee is gone.")
        : (entry.followed ? qsTr("It was this one or one you sent after it, from the same account. The app can't tell which.")
            : qsTr("The account has moved on since. The app has no receipt for it."))
            + " " + qsTr("Compare your positions and balances before you do it again: it would come on top.")
}

function operationTitle(operation) {
    switch (clean(operation)) {
    case "open": return qsTr("Open a position")
    case "deposit": return qsTr("Add collateral")
    case "withdraw": return qsTr("Withdraw collateral")
    case "mint": return qsTr("Mint stablecoins")
    case "repay": return qsTr("Repay debt")
    case "close": return qsTr("Repay all and close")
    case "hide": return qsTr("Move to private")
    case "claim": return qsTr("Claim the collateral")
    default: return ""
    }
}

function stepTitle(name) {
    switch (clean(name)) {
    case "open": return qsTr("Open the position and lock the collateral")
    case "holding": return qsTr("Prepare your account to hold stablecoins")
    case "mint": return qsTr("Mint the stablecoins")
    case "deposit": return qsTr("Add the collateral")
    case "withdraw": return qsTr("Return the collateral to you")
    case "repay": return qsTr("Repay the debt")
    case "close": return qsTr("Close the empty position")
    case "claim": return qsTr("Bring back the collateral that wasn't sold")
    case "fund": return qsTr("Give the position's account its fees")
    case "keep": return qsTr("Prepare the position's account for collateral")
    case "supply": return qsTr("Bring the collateral from a private account")
    case "purse": return qsTr("Prepare a private account for stablecoins")
    case "back": return qsTr("Prepare a private account for collateral")
    case "till": return qsTr("Prepare an account to repay from")
    case "settle": return qsTr("Bring stablecoins from a private account")
    case "sweep":
    case "hidecoins": return qsTr("Move the stablecoins to a private account")
    case "unlock": return qsTr("Move the collateral to a private account")
    case "refund": return qsTr("Move the network token to a private account")
    default: return clean(name)
    }
}

// Whether a step is a private transaction. Minting and withdrawing are, for a private position only.
function isPrivateStep(name, privatePosition) {
    switch (clean(name)) {
    case "fund": case "supply": case "purse": case "back": case "settle":
    case "sweep": case "hidecoins": case "unlock": case "refund":
        return true
    case "mint": case "withdraw":
        return privatePosition === true
    default:
        return false
    }
}

// A copy of a wallet that doesn't know what another copy did makes the same private accounts
// again. The sequencer takes such a transaction and never puts it in a block, without a word.
function stuckPrivately() {
    return qsTr("Not confirmed after three blocks or more. If this wallet is also used on another computer, or was put back from an older copy, this payment can't go through, and trying again won't help. In that case your money hasn't left the wallet and this payment cost no fee: restore the wallet from its recovery phrase, or use the newest copy. Otherwise it can still go through.")
}

// Never "safe": the margin is a number, and it moves.
function statusTitle(standing) {
    switch (clean(standing.status)) {
    case "healthy": return qsTr("%1 points above minimum").arg(group(standing.marginPercent))
    case "warning": return qsTr("Close to minimum")
    case "below_minimum": return qsTr("Below minimum")
    case "no_debt": return qsTr("No debt")
    default: return ""
    }
}

// Drawing only: where a ratio falls on a bar that runs from the minimum to twice the
// minimum. The numbers beside the bar are the module's own text.
function barPosition(ratioPercent, minimumPercent) {
    var minimum = parseFloat(minimumPercent)
    var ratio = parseFloat(ratioPercent)
    if (!(minimum > 0) || isNaN(ratio))
        return 1
    return Math.max(0, Math.min(1, (ratio / minimum - 1)))
}

// An amount as the chain has it. One that wasn't given is unknown, and never 0.
function fromChain(value) {
    return /^[0-9]+$/.test(clean(value)) ? amount(value) : qsTr("unknown")
}

// Milliseconds since 1970, as the chain's clock writes them.
function moment(milliseconds) {
    const at = /^[0-9]{1,15}$/.test(clean(milliseconds)) ? new Date(Number(clean(milliseconds))) : null
    return at === null || at.getTime() <= 0 ? qsTr("unknown") : at.toISOString().slice(0, 16).replace("T", " ") + " UTC"
}
