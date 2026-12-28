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
            { tag: "twelve digits in full", value: "123456789012", shown: "123,456,789,012" },
            { tag: "trillion", value: "1234567890123", shown: "1.234 trillion" },
            { tag: "hundreds of trillions", value: "999999999999999", shown: "999.999 trillion" },
            { tag: "cut, not rounded", value: "1999999999999999", shown: "1.999 × 10¹⁵" },
            { tag: "largest u128", value: "340282366920938463463374607431768211455", shown: "3.402 × 10³⁸" }
        ]
    }
    function test_amounts(data) { compare(T.amount(data.value), data.shown) }

    // Past 2^53 a number would lose digits; text doesn't.
    function test_large_values_keep_every_digit() {
        compare(T.group("9007199254740993"), "9,007,199,254,740,993")
        compare(T.digitsOf("9,007,199,254,740,993"), "9007199254740993")
    }

    function test_typed_numbers_data() {
        return [
            { tag: "commas", typed: "1,234", digits: "1234" },
            { tag: "spaces", typed: " 1 234 ", digits: "1234" },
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
                            "wallet_submission_failed", "fee_payer_required"])
            verify(T.explain(code, "").indexOf("Something went wrong") < 0, code)
        verify(T.explain("wallet_submission_failed", "nonce too low").indexOf("nonce too low") > 0)
        compare(T.explain("", ""), "")
    }
}
