import QtQuick
import QtTest

import "../../qml/parts/StableText.js" as T

TestCase {
    name: "StableText"

    function test_amounts_data() {
        return [
            { tag: "zero", value: "0", shown: "0" },
            { tag: "three digits", value: "999", shown: "999" },
            { tag: "thousand", value: "1000", shown: "1,000" },
            { tag: "600 of a token with 18 decimals", value: "600000000000000000000", shown: "600,000,000,000,000,000,000" },
            { tag: "24 digits in full", value: "123456789012345678901234", shown: "123,456,789,012,345,678,901,234" },
            { tag: "cut, not rounded", value: "1999999999999999999999999", shown: "1.999 × 10²⁴" },
            { tag: "largest u128", value: "340282366920938463463374607431768211455", shown: "3.402 × 10³⁸" }
        ]
    }
    function test_amounts(data) { compare(T.amount(data.value), data.shown) }

    // Naming less than is owed would leave the user short.
    function test_owed_amounts_are_never_cut_data() {
        return [
            { tag: "full", value: "1234567890123", shown: "1,234,567,890,123" },
            { tag: "still full", value: "123456789012345678901234", shown: "123,456,789,012,345,678,901,234" },
            { tag: "rounded up", value: "1234000000000000000000001", shown: "1.235 × 10²⁴" },
            { tag: "exact", value: "1234000000000000000000000", shown: "1.234 × 10²⁴" },
            { tag: "into the next power", value: "9999000000000000000000001", shown: "1.000 × 10²⁵" }
        ]
    }
    function test_owed_amounts_are_never_cut(data) { compare(T.owed(data.value), data.shown) }

    function test_a_small_change_to_a_large_amount_shows() {
        compare(T.pair("1234567890123456789012345", "1234567890123456789012346").join(" "),
                "1,234,567,890,123,456,789,012,345 1,234,567,890,123,456,789,012,346")
        compare(T.pair("1234567890123456789012345", "2234567890123456789012345").join(" "), "1.234 × 10²⁴ 2.234 × 10²⁴")
    }

    // Past 2^53 a number would lose digits; text doesn't.
    function test_large_values_keep_every_digit() {
        compare(T.group("9007199254740993"), "9,007,199,254,740,993")
        compare(T.digitsOf("9,007,199,254,740,993"), "9007199254740993")
    }

    function test_typed_numbers_data() {
        return [
            { tag: "commas", typed: "1,234", digits: "1234" },
            { tag: "spaces", typed: " 1 234 ", digits: "1234" },
            { tag: "two groups", typed: "1,234,567", digits: "1234567" },
            { tag: "decimal comma", typed: "1,5", digits: "" },
            { tag: "less than one", typed: "0,5", digits: "" },
            { tag: "a zero in front of a group", typed: "0,500", digits: "" },
            { tag: "short group", typed: "1,23", digits: "" },
            { tag: "long group", typed: "1,2345", digits: "" },
            { tag: "mixed separators", typed: "1,234 567", digits: "" },
            { tag: "dot as a separator", typed: "1.234", digits: "" },
            { tag: "separator at the end", typed: "1,234,", digits: "" },
            { tag: "leading zeros", typed: "007", digits: "7" },
            { tag: "zero", typed: "0", digits: "0" },
            { tag: "decimal point", typed: "1.5", digits: "" },
            { tag: "negative", typed: "-5", digits: "" },
            { tag: "exponent", typed: "1e5", digits: "" },
            { tag: "letters", typed: "12a", digits: "" },
            { tag: "nothing", typed: "", digits: "" }
        ]
    }
    function test_typed_numbers(data) { compare(T.digitsOf(data.typed), data.digits) }

    // A number has no place to break of its own, and a phone is narrower than 24 digits.
    function test_long_amounts_in_a_sentence_can_wrap() {
        const said = T.objection("deposit", { allowed: false, violation: "insufficient_collateral_balance", shortBy: "90559000000000000000000" })
        verify(said.indexOf("90,\u200b559,\u200b000,") > 0, said)
        verify(said.replace(/\u200b/g, "").indexOf("90,559,000,000,000,000,000,000.") > 0, said)
        compare(T.breakable("Lock it, then mint"), "Lock it, then mint")
    }

    // Someone without a debt can't "repay everything".
    function test_too_little_debt_says_what_to_do_here() {
        const refused = { allowed: false, violation: "debt_below_minimum" }
        verify(T.objection("open", refused).indexOf("leave the amount empty") > 0)
        verify(T.objection("mint", refused).indexOf("Mint more") > 0)
        verify(T.objection("repay", refused).indexOf("Press All") > 0)
        for (const operation of ["open", "mint"])
            verify(T.objection(operation, refused).indexOf("epay") < 0)
    }

    function test_percentages() {
        compare(T.percent("150.00"), "150.00%")
        compare(T.percent("1234.56"), "1,234.56%")
        compare(T.percent("-4.75"), "-4.75%")
        compare(T.percent("123456.00"), "over 100,000%")
        compare(T.percent(undefined), "–")
    }

    function test_the_bar_starts_at_the_minimum() {
        compare(T.barPosition("150.00", "150.00"), 0)
        compare(T.barPosition("120.00", "150.00"), 0)
        compare(T.barPosition("300.00", "150.00"), 1)
        compare(T.barPosition("225.00", "150.00"), 0.5)
    }

    // Every rule the module names has words of its own.
    function test_errors_have_words() {
        for (const code of ["protocol_frozen", "position_undercollateralized", "debt_below_minimum", "debt_ceiling_exceeded",
                            "withdraw_amount_exceeds_collateral", "insufficient_collateral_balance", "insufficient_stablecoin_balance",
                            "redemption_price_zero", "no_debt", "no_collateral", "transaction_reverted", "inclusion_timeout",
                            "wallet_submission_failed", "fee_payer_required", "fee_payer_unread", "fee_payer_short", "repayment_too_small", "would_revert",
                            "preview_changed", "earlier_transaction", "submission_unknown", "restored", "receipt_unavailable",
                            "outcome_unreadable", "aside_failed", "transaction_replaced", "other_chain", "interrupted", "not_recorded",
                            "position_changed", "mint_too_late", "operation_unresolved", "fee_payer_changed", "position_unseen",
                            "holdings_incomplete", "holdings_unread", "still_working", "records_busy"])
            verify(T.explain(code, "").indexOf("Something went wrong") < 0, code)
        verify(T.explain("wallet_submission_failed", "nonce too low").indexOf("nonce too low") > 0)
        const refused = T.explain("fee_payer_short", "wallet FFI error 21")
        verify(refused.indexOf("Nothing was sent") > 0 && refused.indexOf("FFI") < 0, refused)
        compare(T.explain("", ""), "")
    }
}
