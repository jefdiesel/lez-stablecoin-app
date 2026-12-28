.pragma library

// Text only. Every amount, ratio and time arrives as a decimal string and stays one:
// these functions insert separators, cut and join, and never calculate.

function clean(value) {
    return String(value === undefined || value === null ? "" : value)
}

// What a person may type as a whole number: "1,234 567" is 1234567.
function digitsOf(typed) {
    var text = clean(typed).replace(/[\s,_'\u00a0\u202f]/g, "")
    return /^[0-9]+$/.test(text) ? text.replace(/^0+(?=[0-9])/, "") : ""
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

// Up to 12 digits in full, longer ones cut (not rounded) to four digits:
// 1,234,567 · 1.234 trillion · 1.234 × 10¹⁸. The whole value is one copy away.
function amount(value) {
    var text = clean(value)
    if (!/^[0-9]+$/.test(text) || text.length <= 12)
        return group(text)
    if (text.length <= 15) {
        var head = text.length - 12
        return text.slice(0, head) + "." + text.slice(head, head + 3) + qsTr(" trillion")
    }
    var power = String(text.length - 1).split("").map(function(d) { return SUPERSCRIPT[Number(d)] })
    return text[0] + "." + text.slice(1, 4) + " × 10" + power.join("")
}

function isShortened(value) {
    return /^[0-9]{13,}$/.test(clean(value))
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
    case "invalid_numeric_value": return qsTr("Enter a whole number, digits only.")
    case "wallet_unavailable": return qsTr("Connect your wallet first.")
    case "fee_payer_required":
        return qsTr("No public account in this wallet can pay the network fee. Fund one, then choose it as the fee payer in the wallet menu.")
    case "wallet_submission_failed":
        return clean(reason) !== ""
            ? qsTr("The wallet tested the transaction and did not send it: %1").arg(reason)
            : qsTr("The wallet did not send the transaction, and gave no reason.")
    case "trial_failed":
        return qsTr("The wallet tried this out and the program refused it, so it wasn't sent and cost nothing.")
            + (clean(reason) !== "" ? " " + qsTr("The program said: %1").arg(clean(reason)) : "")
    case "transaction_reverted":
        return qsTr("The transaction was included but the program rejected it, so nothing changed. The network fee was still charged.")
    case "inclusion_timeout":
        return qsTr("No confirmation after three minutes. The transaction may still go through. Check the position before you try again.")
    case "receipt_unavailable":
        return qsTr("This wallet runs its own sequencer, which can't be asked whether a transaction succeeded.")
    case "position_changed":
        return qsTr("The position changed while this was running. Look at its current state, then continue.")
    case "account_read_failed":
        return qsTr("An account could not be read from the network. Check the connection and try again.")
    case "config_missing":
        return qsTr("This app doesn't know which stablecoin program to use. Set STABLECOIN_PROGRAM_ID for Basecamp and restart it.")
    case "not_initialized":
        return qsTr("The stablecoin program is deployed but has not been set up yet.")
    case "position_not_found": return qsTr("This position no longer exists.")
    case "operation_running": return qsTr("Another action is still running.")
    default: return qsTr("Something went wrong (%1).").arg(code)
    }
}

function operationTitle(operation) {
    switch (clean(operation)) {
    case "open": return qsTr("Open a position")
    case "deposit": return qsTr("Add collateral")
    case "withdraw": return qsTr("Withdraw collateral")
    case "mint": return qsTr("Mint stablecoins")
    case "repay": return qsTr("Repay debt")
    case "close": return qsTr("Repay all and close")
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
    default: return clean(name)
    }
}

function statusTitle(status) {
    switch (clean(status)) {
    case "healthy": return qsTr("Safe")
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
