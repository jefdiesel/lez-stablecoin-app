//! Boundaries of the risk arithmetic. Each maximum is checked against the program's
//! own answer at the value and one past it.

use alloy_primitives::U512;
use lee_core::account::Actor;
use serde_json::{json, Value};
use stablecoin_core::{
    bound_redemption_price,
    math::{
        compute_current_accumulated_rate, compute_current_redemption_price_wide,
        MAXIMUM_COMPOUNDING_WINDOW_MILLISECONDS as WINDOW,
    },
    Engine, Position, StablecoinState, FIXED_POINT_ONE as ONE,
};
use twap_oracle_core::{OraclePrice, OracleState};

use super::{
    insight::DEFAULT_ALLOWANCE_MILLISECONDS,
    risk::*,
    test_support::{clock, engine, engine_read, id, read, ORACLE, PROGRAM, TOKEN},
    *,
};
use crate::{account::account_id_hex, AccountRead};

const NOW: u64 = 1_000;
const DAY: u64 = 86_400_000;
/// About 4.8% a year.
const FEE: u128 = ONE + 1_500_000_000_000_000;
/// How long an offered amount holds.
const OFFER: u64 = 1_800_000;

/// The fee on `amount` over the half hour an offer holds, rounded up. [`FEE`] adds
/// 1.5e-12 a millisecond, so 1,800,000 of them add 2.7e-6: 1 in 370,370. Compounding adds
/// 2.7e-6 of that again, which the rounding covers for amounts under 10^11.
fn fee_of_an_offer(amount: u128) -> u128 {
    let fee = U512::from(amount) * U512::from(FEE - ONE) * U512::from(OFFER) / U512::from(ONE);
    u128::try_from(fee).unwrap() + 1
}

fn protocol(ratio: u128, fee: u128, rate: u128) -> Engine {
    let mut e = engine();
    e.parameters.minimum_collateralization_ratio = ratio;
    e.parameters.stability_fee_per_millisecond = fee;
    e.redemption.redemption_rate_per_millisecond = rate;
    e
}

fn held(collateral: u128, normalized_debt: u128) -> Holdings {
    Holdings {
        collateral,
        normalized_debt,
    }
}

fn violation(e: &Engine, h: Holdings, operation: Operation, at: u64) -> Option<&'static str> {
    outcome(e, h, operation, at).unwrap().violation
}

#[test]
fn a_ratio_equal_to_the_minimum_is_healthy_and_one_unit_less_is_not() {
    let e = protocol(ONE * 3 / 2, ONE, ONE);
    let p = prices(&e, NOW).unwrap();
    let at = standing(held(150, 100), p, ONE * 3 / 2).unwrap();
    assert!(at.is_healthy);
    assert_eq!(at.ratio, Some(U512::from(ONE * 3 / 2)));
    assert_eq!(at.price_at_minimum, Some(U512::from(ONE)));
    let under = standing(held(149, 100), p, ONE * 3 / 2).unwrap();
    assert!(!under.is_healthy);
    assert!(under.ratio.unwrap() < U512::from(ONE * 3 / 2));
}

#[test]
fn without_debt_there_is_no_ratio_and_all_collateral_is_free() {
    let mut e = protocol(ONE * 3 / 2, FEE, ONE);
    let s = standing(held(7, 0), prices(&e, NOW).unwrap(), ONE * 3 / 2).unwrap();
    assert_eq!((s.ratio, s.price_at_minimum), (None, None));
    assert!(s.is_healthy && s.debt.is_zero());
    e.parameters.is_frozen = true;
    let most = maximum_withdrawal(&e, held(7, 0), NOW).unwrap();
    assert_eq!((most.amount, most.limit), (7, Limit::None));
    assert_eq!(
        time_to_minimum(&e, held(7, 0), NOW, MAXIMUM_HORIZON_MILLISECONDS).unwrap(),
        None
    );
}

/// Odd sizes, fees and prices, so that every division leaves a remainder.
fn cases() -> Vec<(Engine, Holdings, u64)> {
    let mut all = Vec::new();
    for ratio in [ONE * 11 / 10, ONE * 3 / 2, ONE / 7 * 13] {
        for fee in [ONE, FEE, ONE + 21_965_000_000_000_000] {
            for rate in [
                ONE,
                ONE + 9_999_999_999_999_999,
                ONE - 9_999_999_999_999_999,
            ] {
                for price in [ONE, ONE / 3, ONE * 7 + 13, 1_000_000_007] {
                    for elapsed in [0, 1, 12_345_678, WINDOW, WINDOW * 3] {
                        for debt in [1, 99, 1_000_003, 10_u128.pow(21) + 7] {
                            let mut e = protocol(ratio, fee, rate);
                            e.fee.accumulated_rate_at_last_accrual = ONE * 5 / 4 + 1;
                            e.fee.total_normalized_debt = debt;
                            e.redemption.redemption_price_at_last_update = price;
                            all.push((e, held(debt * 9 + 5, debt), NOW + elapsed));
                        }
                    }
                }
            }
        }
    }
    all
}

#[test]
fn the_price_at_the_minimum_passes_and_the_next_one_does_not() {
    for (e, h, at) in cases() {
        let minimum = e.parameters.minimum_collateralization_ratio;
        let mut p = prices(&e, at).unwrap();
        p.redemption_price = standing(h, p, minimum).unwrap().price_at_minimum.unwrap();
        assert!(standing(h, p, minimum).unwrap().is_healthy);
        p.redemption_price += U512::ONE;
        assert!(!standing(h, p, minimum).unwrap().is_healthy);
    }
}

#[test]
fn the_ratio_agrees_with_the_program_on_every_case() {
    for (e, h, at) in cases() {
        let minimum = e.parameters.minimum_collateralization_ratio;
        let s = standing(h, prices(&e, at).unwrap(), minimum).unwrap();
        assert_eq!(s.is_healthy, s.ratio.unwrap() >= U512::from(minimum));
    }
}

#[test]
fn the_maximum_withdrawal_is_accepted_and_one_more_is_rejected() {
    for (e, h, at) in cases() {
        let amount = maximum_withdrawal(&e, h, at).unwrap().amount;
        if amount == 0 {
            continue;
        }
        assert_eq!(violation(&e, h, Operation::Withdraw { amount }, at), None);
        let past = Operation::Withdraw { amount: amount + 1 };
        assert!(violation(&e, h, past, at).is_some());
    }
}

#[test]
fn the_maximum_mint_is_accepted_and_one_more_is_rejected() {
    let mut accepted = 0;
    for (mut e, h, at) in cases() {
        for ceiling in [u128::MAX, 5_000_000] {
            e.parameters.debt_ceiling = ceiling;
            let most = maximum_mint(&e, h, at).unwrap();
            let past = Operation::Mint {
                amount: most.amount + 1,
            };
            let expected = match most.limit {
                Limit::Ratio => "position_undercollateralized",
                Limit::DebtCeiling => "debt_ceiling_exceeded",
                other => panic!("unexpected {other:?}"),
            };
            // Past the ratio limit the ceiling may be broken as well, and it is
            // checked first.
            let found = violation(&e, h, past, at).unwrap();
            assert!(found == expected || found == "debt_ceiling_exceeded");
            if most.amount != 0 {
                accepted += 1;
                let exact = Operation::Mint {
                    amount: most.amount,
                };
                assert_eq!(violation(&e, h, exact, at), None);
            }
        }
    }
    assert!(accepted > 100, "only {accepted} cases had room to mint");
}

#[test]
fn minting_respects_the_minimum_debt_on_both_sides() {
    let mut e = protocol(ONE * 3 / 2, ONE, ONE);
    e.fee.accumulated_rate_at_last_accrual = ONE * 4 / 3;
    e.parameters.minimum_debt_amount = 100;
    let h = held(1_000, 0);
    let least = lasting_minimum_mint(&e, h, NOW).unwrap();
    assert_eq!(
        violation(&e, h, Operation::Mint { amount: least }, NOW),
        None
    );
    // One unit of normalized debt less.
    let under = Operation::Mint { amount: least - 2 };
    assert_eq!(violation(&e, h, under, NOW), Some("debt_below_minimum"));
    // 149 of collateral supports 99 of debt, one less than allowed.
    let small = maximum_mint(&e, held(149, 0), NOW).unwrap();
    assert_eq!((small.amount, small.limit), (0, Limit::DebtFloor));
    // Once above the floor any top-up will do.
    assert_eq!(lasting_minimum_mint(&e, held(1_000, 80), NOW).unwrap(), 1);
}

#[test]
fn frozen_blocks_the_three_operations_the_program_blocks() {
    let mut e = protocol(ONE * 3 / 2, ONE, ONE);
    e.parameters.is_frozen = true;
    let h = held(1_000, 100);
    let frozen = Some("protocol_frozen");
    let open = Operation::Open {
        collateral: 10,
        mint: 0,
    };
    assert_eq!(violation(&e, held(0, 0), open, NOW), frozen);
    assert_eq!(violation(&e, h, Operation::Mint { amount: 1 }, NOW), frozen);
    assert_eq!(
        violation(&e, h, Operation::Withdraw { amount: 1 }, NOW),
        frozen
    );
    for allowed in [
        Operation::Deposit { amount: 1 },
        Operation::Repay { maximum: 100 },
    ] {
        assert_eq!(violation(&e, h, allowed, NOW), None);
    }
    let free = Operation::Withdraw { amount: 10 };
    assert_eq!(violation(&e, held(10, 0), free, NOW), None);
    assert_eq!(maximum_mint(&e, h, NOW).unwrap().limit, Limit::Frozen);
    assert_eq!(maximum_withdrawal(&e, h, NOW).unwrap().limit, Limit::Frozen);
}

#[test]
fn the_payoff_clears_the_debt_and_one_less_does_not() {
    for (e, h, at) in cases() {
        let cost = payoff(&e, h, at).unwrap().unwrap();
        let full = outcome(&e, h, Operation::Repay { maximum: cost }, at).unwrap();
        assert_eq!(full.after.unwrap().normalized_debt, 0);
        assert_eq!((full.burned, full.violation), (cost, None));
        let more = Operation::Repay { maximum: cost + 9 };
        assert_eq!(outcome(&e, h, more, at).unwrap().burned, cost);
        let less = Operation::Repay { maximum: cost - 1 };
        assert_ne!(
            outcome(&e, h, less, at)
                .unwrap()
                .after
                .unwrap()
                .normalized_debt,
            0
        );
        let debt = standing(h, prices(&e, at).unwrap(), ONE * 2).unwrap().debt;
        assert_eq!(debt, U512::from(cost), "shown debt is the cost to clear it");
    }
}

#[test]
fn the_largest_partial_repayment_keeps_the_minimum_debt() {
    for (mut e, h, at) in cases() {
        e.parameters.minimum_debt_amount = 90;
        let Some(maximum) = maximum_partial_repayment(&e, h, at).unwrap() else {
            assert!(h.normalized_debt <= 99);
            continue;
        };
        assert_eq!(violation(&e, h, Operation::Repay { maximum }, at), None);
        let past = Operation::Repay {
            maximum: maximum + 1,
        };
        assert_eq!(violation(&e, h, past, at), Some("debt_below_minimum"));
    }
}

#[test]
fn impossible_amounts_have_no_after_state() {
    let e = protocol(ONE * 3 / 2, ONE, ONE);
    let too_much = outcome(&e, held(5, 1), Operation::Withdraw { amount: 6 }, NOW).unwrap();
    assert_eq!(too_much.after, None);
    assert_eq!(
        too_much.violation,
        Some("withdraw_amount_exceeds_collateral")
    );
    let full = held(u128::MAX, 0);
    let over = outcome(&e, full, Operation::Deposit { amount: 1 }, NOW).unwrap();
    assert_eq!(over.violation, Some("collateral_amount_overflow"));
}

#[test]
fn the_time_to_the_minimum_is_exact_to_the_millisecond() {
    for (fee, rate, collateral) in [
        (FEE, ONE, 1_501),
        (FEE, ONE, 1_600),
        (ONE, ONE + 3_000_000_000_000_000, 1_550),
        (FEE, ONE - 500_000_000_000_000, 1_520),
        // Well past the first seven days.
        (FEE, ONE + 1_000_000_000_000_000, 2_000),
    ] {
        let e = protocol(ONE * 3 / 2, fee, rate);
        let h = held(collateral * 1_000_000, 1_000_000_000);
        let minimum = ONE * 3 / 2;
        let time = time_to_minimum(&e, h, NOW, MAXIMUM_HORIZON_MILLISECONDS)
            .unwrap()
            .unwrap();
        let healthy = |elapsed| {
            let p = Future::new(&e, NOW).advance_to(NOW + elapsed).unwrap();
            standing(h, p, minimum).unwrap().is_healthy
        };
        assert!(healthy(time - 1) && !healthy(time), "{collateral}: {time}");
        // The search limit is inclusive.
        assert_eq!(time_to_minimum(&e, h, NOW, time).unwrap(), Some(time));
        assert_eq!(time_to_minimum(&e, h, NOW, time - 1).unwrap(), None);
        if time <= WINDOW {
            // Inside the window the program itself agrees, with no assumption.
            assert!(
                !standing(h, prices(&e, NOW + time).unwrap(), minimum)
                    .unwrap()
                    .is_healthy
            );
        }
    }
}

#[test]
fn a_position_below_the_minimum_reaches_it_now_and_a_still_one_never() {
    let e = protocol(ONE * 3 / 2, FEE, ONE);
    let year = 365 * DAY;
    assert_eq!(
        time_to_minimum(&e, held(149, 100), NOW, year).unwrap(),
        Some(0)
    );
    let still = protocol(ONE * 3 / 2, ONE, ONE);
    assert_eq!(
        time_to_minimum(&still, held(150, 100), NOW, year).unwrap(),
        None
    );
}

#[test]
fn the_future_is_the_programs_projection_until_the_window_ends_and_keeps_moving() {
    let e = protocol(ONE * 3 / 2, FEE, ONE + 1_000_000_000_000_000);
    for elapsed in [0, 1, DAY, WINDOW] {
        assert_eq!(
            Future::new(&e, NOW).advance_to(NOW + elapsed).unwrap(),
            prices(&e, NOW + elapsed).unwrap()
        );
    }
    let later = Future::new(&e, NOW).advance_to(NOW + 30 * DAY).unwrap();
    let flat = prices(&e, NOW + 30 * DAY).unwrap();
    assert!(later.accumulator > flat.accumulator);
    assert!(later.redemption_price > flat.redemption_price);

    // With the window long gone, drift restarts now from the paused value.
    let now = NOW + WINDOW * 4;
    let mut paused = Future::new(&e, now);
    assert_eq!(paused.advance_to(now).unwrap(), prices(&e, now).unwrap());
    assert!(paused.advance_to(now + DAY).unwrap().accumulator > flat.accumulator);
}

// The redemption price needs a usable feed to move past seven days; the fee needs only
// anybody's transaction. So a fall that would save the position can't be counted on.
#[test]
fn a_falling_price_is_not_trusted_past_its_window() {
    let minimum = ONE * 3 / 2;
    // About -5.1% a year against a fee of about 4.8%.
    let e = protocol(minimum, FEE, ONE - 1_660_000_000_000_000);
    let h = held(1_550_000_000_000, 1_000_000_000_000);
    let time = time_to_minimum(&e, h, NOW, MAXIMUM_HORIZON_MILLISECONDS)
        .unwrap()
        .expect("the fee alone gets there");

    // The program with a dead feed: the fee accrued weekly, the price never updated.
    let on_chain = |until: u64| {
        let mut chain = e.clone();
        while chain.fee.last_accrued_at + WINDOW < until {
            let at = chain.fee.last_accrued_at + WINDOW;
            chain.fee.accumulated_rate_at_last_accrual =
                u128::try_from(prices(&chain, at).unwrap().accumulator).unwrap();
            chain.fee.last_accrued_at = at;
        }
        standing(h, prices(&chain, until).unwrap(), minimum).unwrap()
    };
    assert!(on_chain(NOW + time - 1).is_healthy && !on_chain(NOW + time).is_healthy);
    assert!(
        (260 * DAY..272 * DAY).contains(&time),
        "{} days",
        time / DAY
    );
    for days in [1, 6, 8, 100, 300] {
        let p = Future::new(&e, NOW).advance_to(NOW + days * DAY).unwrap();
        assert_eq!(standing(h, p, minimum).unwrap(), on_chain(NOW + days * DAY));
    }
}

#[test]
fn a_falling_price_stops_seven_days_after_its_last_update_not_after_now() {
    let minimum = ONE * 3 / 2;
    let h = held(1_550_000_000_000, 1_000_000_000_000);
    for old in [3 * DAY, WINDOW, WINDOW + 5 * DAY] {
        let mut e = protocol(minimum, FEE, ONE - 1_660_000_000_000_000);
        e.fee.last_accrued_at = NOW + old;
        let now = NOW + old;
        let stopped = prices(&e, NOW + WINDOW).unwrap().redemption_price;
        let mut future = Future::new(&e, now);
        let at_stop = future.advance_to(now.max(NOW + WINDOW)).unwrap();
        let later = future.advance_to(now + 60 * DAY).unwrap();
        assert_eq!(at_stop.redemption_price, stopped);
        assert_eq!(later.redemption_price, stopped);
        assert!(later.accumulator > at_stop.accumulator);
        let time = time_to_minimum(&e, h, now, MAXIMUM_HORIZON_MILLISECONDS)
            .unwrap()
            .unwrap();
        let healthy = |elapsed| {
            let p = Future::new(&e, now).advance_to(now + elapsed).unwrap();
            standing(h, p, minimum).unwrap().is_healthy
        };
        assert!(healthy(time - 1) && !healthy(time), "{old}: {time}");
    }
}

#[test]
fn a_position_the_falling_price_lifts_can_still_end_below_the_minimum() {
    let e = protocol(ONE * 3 / 2, FEE, ONE - 3_000_000_000_000_000);
    // At the minimum now. The first week improves it, then only the fee moves.
    let time = time_to_minimum(&e, held(150, 100), NOW, 365 * DAY).unwrap();
    assert!(time.is_some_and(|time| time > WINDOW));
}

#[test]
fn yearly_rates_compound() {
    assert_eq!(annualized(ONE), Some(ONE));
    let fee = annualized(FEE).unwrap();
    // e^(1.5e-12 * 31_536_000_000) = e^0.047304 = 1.04844...
    assert!(fee > ONE / 100_000 * 104_843 && fee < ONE / 100_000 * 104_845);
    assert!(annualized(ONE - 1_500_000_000_000_000).unwrap() < ONE);
    assert_eq!(annualized(u128::MAX), None);
}

#[test]
fn closing_continues_from_whatever_is_left_and_leaves_no_debt() {
    let e = protocol(ONE * 3 / 2, FEE, ONE);
    let start = held(3_000_000_000_000, 1_000_000_000_001);
    let ClosingStep::Repay { maximum } = closing_step(&e, start, NOW, 120_000).unwrap() else {
        panic!("debt comes first");
    };
    // Included anywhere inside the allowance, it clears the debt.
    for later in [0, 1, 60_000, 120_000] {
        let paid = outcome(&e, start, Operation::Repay { maximum }, NOW + later).unwrap();
        assert_eq!(paid.after.unwrap(), held(start.collateral, 0));
        assert!(paid.burned <= maximum);
    }
    let amount = start.collateral;
    assert_eq!(
        closing_step(&e, held(amount, 0), NOW, 0).unwrap(),
        ClosingStep::Withdraw { amount }
    );
    assert_eq!(
        closing_step(&e, held(0, 0), NOW, 0).unwrap(),
        ClosingStep::Close
    );
}

// ---- the JSON surface ----

fn position(h: Holdings) -> AccountRead {
    read(
        Actor::new(id(7), PROGRAM),
        StablecoinState::Position(Position {
            token_program_id: TOKEN,
            collateral_definition_id: id(4),
            collateral_amount: h.collateral,
            normalized_debt_amount: h.normalized_debt,
            pending_burn: None,
        })
        .encode(),
    )
}

fn preview(e: Engine, h: Holdings, operation: &str, amounts: (u128, u128)) -> Value {
    operation_preview(preview_request(e, h, operation, amounts)).unwrap()
}

fn preview_request(
    e: Engine,
    h: Holdings,
    operation: &str,
    amounts: (u128, u128),
) -> OperationPreviewRequest {
    OperationPreviewRequest {
        stablecoin_program_id: account_id_hex(PROGRAM),
        owner_id: account_id_hex(id(7)),
        operation: operation.into(),
        collateral_amount: Some(json!(amounts.0.to_string())),
        stablecoin_amount: Some(json!(amounts.1.to_string())),
        user_collateral_holding_id: None,
        user_collateral_holding: None,
        user_stablecoin_holding_id: None,
        user_stablecoin_holding: None,
        position: if operation == "open" {
            read(Actor::new(id(7), PROGRAM), vec![])
        } else {
            position(h)
        },
        engine: engine_read(e),
        clock: clock(NOW),
        device_time: None,
        warning_margin: None,
        allowance_milliseconds: None,
        shown: None,
    }
}

#[test]
fn a_preview_states_before_after_and_the_broken_rule() {
    let e = protocol(ONE * 3 / 2, ONE, ONE);
    let ok = preview(e.clone(), held(400, 100), "mint", (0, 100));
    assert_eq!(ok["before"]["ratioPercent"], "400.00");
    assert_eq!(ok["after"]["ratioPercent"], "200.00");
    assert_eq!(ok["after"]["marginPercent"], "50.00");
    assert_eq!(ok["after"]["redemptionPriceAtMinimumText"], "1.333333");
    assert_eq!(ok["after"]["redemptionPriceRisePercent"], "33.33");
    assert_eq!(
        (&ok["allowed"], &ok["needsWarning"]),
        (&json!(true), &json!(false))
    );
    let over = preview(e.clone(), held(400, 100), "withdraw", (251, 0));
    assert_eq!(over["violation"], "position_undercollateralized");
    assert_eq!(over["after"]["status"], "below_minimum");
    let open = preview(e, held(0, 0), "open", (300, 100));
    assert_eq!(open["before"], Value::Null);
    assert_eq!(open["after"]["ratioPercent"], "300.00");
    assert_eq!(open["mint"]["exact"], "200");
}

// The program compares the debt with its fraction (core's `collateralization_values`), so
// a debt shown rounded up to whole units would not give the ratio shown beside it.
#[test]
fn the_debt_shown_gives_the_ratio_shown() {
    let mut e = protocol(ONE * 3 / 2, FEE, ONE);
    e.parameters.minimum_debt_amount = 1;
    for (collateral, mint) in [(40_000, 5_000), (30_000, 10_000), (40_000, 26_666), (7, 3)] {
        let after = &preview(e.clone(), held(0, 0), "open", (collateral, mint))["after"];
        let (whole, fraction) = {
            let text = after["debtText"].as_str().unwrap();
            let (whole, fraction) = text.split_once('.').unwrap_or((text, ""));
            (whole.to_owned(), format!("{fraction:0<6}"))
        };
        let millionths: u128 = (whole + &fraction).parse().unwrap();
        let owed: U512 = after["debt"].as_str().unwrap().parse().unwrap();
        assert!(U512::from(millionths) * U512::from(10_u128.pow(21)) >= owed);
        // Price 1, so ratio = collateral / debt, in hundredths of a percent.
        let shown = collateral * 10_000 * 1_000_000 / millionths;
        let ratio = after["ratioPercent"].as_str().unwrap().replace('.', "");
        assert!(ratio.parse::<u128>().unwrap().abs_diff(shown) <= 1);
    }
}

#[test]
fn the_warning_margin_includes_its_own_edge() {
    let e = protocol(ONE * 3 / 2, ONE, ONE);
    let at = preview(e.clone(), held(300, 100), "withdraw", (130, 0));
    assert_eq!(at["after"]["ratioPercent"], "170.00");
    assert_eq!(
        (&at["after"]["status"], &at["needsWarning"]),
        (&json!("warning"), &json!(true))
    );
    let above = preview(e.clone(), held(300, 100), "withdraw", (129, 0));
    assert_eq!(above["needsWarning"], false);
    // Adding collateral to a thin position is not something to warn about.
    let deposit = preview(e, held(160, 100), "deposit", (1, 0));
    assert_eq!(
        (&deposit["after"]["status"], &deposit["needsWarning"]),
        (&json!("warning"), &json!(false))
    );
}

#[test]
fn an_exact_maximum_is_flagged_when_the_fee_will_break_it() {
    let e = protocol(ONE * 3 / 2, FEE, ONE);
    let h = held(1_500 * 10_u128.pow(18), 1);
    let most = maximum_mint(&e, h, NOW).unwrap().amount;
    let exact = preview(e.clone(), h, "mint", (0, most));
    assert_eq!(exact["allowed"], true);
    assert_eq!(exact["violationLater"], "position_undercollateralized");
    let overview = overview(e.clone(), h);
    let suggested = overview["mint"]["suggested"].as_str().unwrap();
    assert_eq!(overview["mint"]["exact"], most.to_string());
    let safe = preview(e, h, "mint", (0, suggested.parse().unwrap()));
    assert_eq!(
        (&safe["allowed"], &safe["violationLater"]),
        (&json!(true), &Value::Null)
    );
}

// At the end of the half hour an offer lasts the position is still at or above minimum
// plus margin, and with one unit more, or for a mint the fee of that time, it would not be.
#[test]
fn the_maximum_with_margin_keeps_the_margin() {
    let e = protocol(ONE * 3 / 2, FEE, ONE);
    let h = held(3_000 * 10_u128.pow(12), 1_000 * 10_u128.pow(12));
    let limits = overview(e.clone(), h);
    for (kind, operation) in [
        (
            "mint",
            (|amount| Operation::Mint { amount }) as fn(u128) -> Operation,
        ),
        ("withdraw", |amount| Operation::Withdraw { amount }),
    ] {
        let amount: u128 = limits[kind]["withMargin"]
            .as_str()
            .unwrap()
            .parse()
            .unwrap();
        let suggested: u128 = limits[kind]["suggested"].as_str().unwrap().parse().unwrap();
        assert!(0 < amount && amount < suggested);
        let ratio = |amount| {
            let later = NOW + OFFER;
            let after = outcome(&e, h, operation(amount), later)
                .unwrap()
                .after
                .unwrap();
            standing(after, prices(&e, later).unwrap(), ONE)
                .unwrap()
                .ratio
                .unwrap()
        };
        assert!(ratio(amount) >= U512::from(ONE * 17 / 10));
        // A mint may run at the start and then bear the fee of that time. The fee on it
        // at its end is 1 in 370,370 (see there), and 1 in 370,370 of that for compounding.
        let fee = if kind == "mint" {
            fee_of_an_offer(amount + fee_of_an_offer(amount))
        } else {
            0
        };
        assert!(ratio(amount + fee + 1) < U512::from(ONE * 17 / 10));
    }
}

// The burn rounds up and the debt it removes rounds down, so a small amount can be
// burned for nothing.
#[test]
fn a_repayment_that_removes_no_debt_is_refused() {
    let mut e = protocol(ONE * 3 / 2, ONE, ONE);
    e.fee.accumulated_rate_at_last_accrual = ONE + 1;
    let p = preview(e.clone(), held(30_000, 10_000), "repay", (0, 1));
    assert_eq!(p["burnedAmount"], "1");
    assert_eq!(
        (&p["allowed"], &p["violation"]),
        (&json!(false), &json!("repayment_too_small"))
    );
    assert_eq!(
        preview(e, held(30_000, 10_000), "repay", (0, 2))["allowed"],
        true
    );
}

// A mint that keeps the margin but falls short of the minimum debt is not suggested.
#[test]
fn nothing_is_suggested_below_the_minimum_debt() {
    let mut e = protocol(ONE * 3 / 2, ONE, ONE);
    e.parameters.minimum_debt_amount = 1_000;
    // 1,600 supports 1,066 at 150% and 941 at 170%.
    let limits = [
        overview(e.clone(), held(1_600, 0))["mint"].clone(),
        preview(e, held(0, 0), "open", (1_600, 0))["mint"].clone(),
    ];
    for limit in limits {
        assert_eq!(limit["suggested"], "1066");
        assert_eq!(limit["withMargin"], "0");
    }
}

fn overview(e: Engine, h: Holdings) -> Value {
    position_overview(PositionOverviewRequest {
        stablecoin_program_id: account_id_hex(PROGRAM),
        owner_id: account_id_hex(id(7)),
        position: position(h),
        engine: engine_read(e),
        clock: clock(NOW),
        device_time: None,
        warning_margin: None,
        allowance_milliseconds: None,
    })
    .unwrap()
}

#[test]
fn an_overview_names_the_reason_for_each_blocked_action() {
    let mut e = protocol(ONE * 3 / 2, ONE, ONE);
    let thin = overview(e.clone(), held(150, 100));
    assert_eq!(
        thin["actions"]["withdraw"]["reason"],
        "position_undercollateralized"
    );
    assert_eq!(
        thin["actions"]["mint"]["reason"],
        "position_undercollateralized"
    );
    assert_eq!(thin["actions"]["repay"]["allowed"], true);
    e.parameters.is_frozen = true;
    let frozen = overview(e.clone(), held(1_000, 100));
    assert_eq!(frozen["actions"]["mint"]["reason"], "protocol_frozen");
    assert_eq!(frozen["actions"]["withdraw"]["reason"], "protocol_frozen");
    assert_eq!(frozen["actions"]["deposit"]["allowed"], true);
    let clear = overview(e, held(1_000, 0));
    assert_eq!(clear["actions"]["withdraw"]["allowed"], true);
    assert_eq!(clear["actions"]["repay"]["reason"], "no_debt");
}

#[test]
fn a_projection_ends_at_its_horizon_and_validates_it() {
    let request = |horizon: u64| PositionProjectionRequest {
        stablecoin_program_id: account_id_hex(PROGRAM),
        owner_id: account_id_hex(id(7)),
        position: position(held(1_600_000_000, 1_000_000_000)),
        engine: engine_read(protocol(ONE * 3 / 2, FEE, ONE)),
        clock: clock(NOW),
        horizon_milliseconds: json!(horizon.to_string()),
        samples: Some(json!("4")),
        warning_margin: None,
    };
    let value = position_projection(request(30 * DAY)).unwrap();
    let points = value["points"].as_array().unwrap();
    assert_eq!(points.len(), 4);
    assert_eq!(points[0]["ratioPercent"], "160.00");
    assert_eq!(points[3]["elapsedMilliseconds"], (30 * DAY).to_string());
    assert_eq!(points[3]["ratioPercent"], value["end"]["ratioPercent"]);
    assert_eq!(value["reachesMinimumWithinHorizon"], false);
    // ln(1.6 / 1.5) / 0.047304 is about 1.36 years.
    assert_eq!(value["timeToMinimumText"], "497 days");
    for bad in [0, MAXIMUM_HORIZON_MILLISECONDS + 1] {
        let error = position_projection(request(bad)).unwrap_err();
        assert_eq!(error.code(), "invalid_horizon");
    }
}

#[test]
fn protocol_state_reports_the_age_of_the_feed_whether_or_not_it_is_stale() {
    let listed = |age: u64, images: &str| {
        let e = protocol(ONE * 3 / 2, FEE, ONE);
        let now = 10_000;
        protocol_state(ProtocolStateRequest {
            stablecoin_program_id: account_id_hex(PROGRAM),
            twap_oracle_program_id: Some(account_id_hex(ORACLE)),
            market_price_oracle: read(
                Actor::new(id(5), ORACLE),
                OracleState::Price(OraclePrice {
                    base_asset: e.parameters.stablecoin_definition_id,
                    quote_asset: id(4),
                    price: 1 << 64,
                    timestamp: now - age,
                    source_id: id(10),
                    confidence_interval: 0,
                })
                .encode(),
            ),
            engine: engine_read(e),
            clock: clock(now),
            images: images.to_owned(),
        })
        .unwrap()
    };
    let state = |age: u64| listed(age, "");
    let fresh = state(50);
    assert_eq!(fresh["programsKnown"], false);
    // Both programs, or a proof still runs one that only the node vouches for.
    let image = "22".repeat(32);
    let token = protocol(ONE * 3 / 2, FEE, ONE).parameters.token_program_id;
    let one = format!("{}={image}", account_id_hex(PROGRAM));
    assert_eq!(listed(50, &one)["programsKnown"], false);
    let both = format!("{one},{}={image}", account_id_hex(token));
    assert_eq!(listed(50, &both)["programsKnown"], true);
    assert_eq!(fresh["priceFeed"]["status"], "fresh");
    assert_eq!(fresh["priceFeed"]["ageMilliseconds"], "50");
    assert_eq!(fresh["priceFeed"]["marketPriceText"], "1");
    assert_eq!(fresh["stabilityFeePerYearPercent"], "4.85");
    assert_eq!(state(51)["priceFeed"]["status"], "stale");
    // A stale feed stops rate updates, not borrowers.
    assert_eq!(state(51)["actions"]["open"]["allowed"], true);
}

#[test]
fn a_second_preview_says_whether_it_still_means_the_same() {
    let e = protocol(ONE * 3 / 2, FEE, ONE);
    let h = held(3_000_000, 1_000_000);
    let shown = preview(e.clone(), h, "mint", (0, 100_000));
    assert_eq!(shown["changed"], false);
    let again = |e: Engine, h, later: u64| {
        let mut request = preview_request(e, h, "mint", (0, 100_000));
        request.clock = clock(NOW + later);
        request.shown = Some(shown.clone());
        operation_preview(request).unwrap()["changed"].clone()
    };
    // The fee of an hour doesn't make it another question.
    assert_eq!(again(e.clone(), h, 3_600_000), false);
    // Somebody minted, repaid or withdrew in the meantime.
    assert_eq!(again(e.clone(), held(3_000_000, 1_000_001), 0), true);
    assert_eq!(again(e.clone(), held(2_999_999, 1_000_000), 0), true);
    // The administrator raised the minimum, or the redemption price jumped.
    let mut raised = e.clone();
    raised.parameters.minimum_collateralization_ratio += 1;
    assert_eq!(again(raised, h, 0), true);
    // Or the fee: the ratio is still the same, but not for long.
    let mut dearer = e.clone();
    dearer.parameters.stability_fee_per_millisecond += 1;
    assert_eq!(again(dearer, h, 0), true);
    let mut jumped = e;
    jumped.redemption.redemption_price_at_last_update += ONE / 1_000;
    assert_eq!(again(jumped, h, 0), true);
}

#[test]
fn a_balance_the_fee_outgrows_is_not_enough() {
    let e = protocol(ONE * 3 / 2, FEE, ONE);
    let h = held(30_000_000_000_000, 10_000_000_000_000);
    let cost = payoff(&e, h, NOW).unwrap().unwrap();
    let pay = |balance: u128| {
        let mut request = preview_request(e.clone(), h, "repay", (0, cost * 2));
        request.user_stablecoin_holding_id = Some(account_id_hex(id(8)));
        request.user_stablecoin_holding = Some(read(
            Actor::new(id(8), TOKEN),
            token_core::TokenState::Holding(token_core::TokenHolding {
                definition_id: e.parameters.stablecoin_definition_id,
                balance,
            })
            .encode(),
        ));
        operation_preview(request).unwrap()
    };
    assert_eq!(
        pay(cost - 1)["violation"],
        "insufficient_stablecoin_balance"
    );
    let exact = pay(cost);
    assert_eq!(exact["violation"], Value::Null);
    assert_eq!(exact["violationLater"], "insufficient_stablecoin_balance");
    assert_eq!(pay(cost + cost / 1_000)["violationLater"], Value::Null);
}

#[test]
fn closing_stops_when_it_is_not_what_the_user_agreed_to() {
    let e = protocol(ONE * 3 / 2, FEE, ONE);
    let next = |h, step: &str, burn: Option<u128>| {
        next_closing_step(ClosingStepRequest {
            stablecoin_program_id: account_id_hex(PROGRAM),
            owner_id: account_id_hex(id(7)),
            position: position(h),
            engine: engine_read(e.clone()),
            clock: clock(NOW),
            device_time: None,
            allowance_milliseconds: None,
            expected_step: Some(step.into()),
            maximum_burn: burn.map(|burn| json!(burn.to_string())),
        })
        .unwrap()
    };
    let h = held(30_000_000, 10_000_000);
    let cost = payoff(&e, h, NOW).unwrap().unwrap();
    let agreed = next(h, "repay", Some(cost));
    assert_eq!(
        (&agreed["isExpected"], &agreed["amount"]),
        (&json!(true), &json!(cost.to_string()))
    );
    // Another client added one unit of debt.
    assert_eq!(
        next(held(30_000_000, 10_000_001), "repay", Some(cost))["isExpected"],
        false
    );
    // It did so after the repayment, when only the collateral was left to take.
    assert_eq!(
        next(held(30_000_000, 5), "withdraw", Some(cost))["isExpected"],
        false
    );
    assert_eq!(
        next(held(30_000_000, 0), "withdraw", Some(cost))["isExpected"],
        true
    );
    assert_eq!(
        next(held(0, 0), "withdraw", Some(cost))["isExpected"],
        false
    );
}

#[test]
fn a_deposit_inside_the_margin_says_it_stays_there() {
    let e = protocol(ONE * 3 / 2, FEE, ONE);
    let close = preview(e.clone(), held(1_550_000, 1_000_000), "deposit", (1_000, 0));
    assert_eq!(
        (&close["staysClose"], &close["needsWarning"]),
        (&json!(true), &json!(false))
    );
    let far = preview(e, held(1_550_000, 1_000_000), "deposit", (1_000_000, 0));
    assert_eq!(far["staysClose"], false);
}

// ---- what is offered at one read is used at a later one ----

/// Sizes at which a block of fee is worth nothing, some units, and very many.
const SIZES: [u128; 5] = [
    20_000,
    1_000_000_000,
    1_000_000_000_000,
    1_000_000_000_000_000_007,
    10_u128.pow(30) + 3,
];
/// Half an hour offered less the fifteen minutes a preview looks ahead.
const USABLE: u64 = OFFER - DEFAULT_ALLOWANCE_MILLISECONDS;

fn sized(debt: u128, rate: u128) -> (Engine, Holdings) {
    let mut e = protocol(ONE * 3 / 2, FEE, rate);
    e.parameters.minimum_debt_amount = 1_000.max(debt / 100);
    e.parameters.debt_ceiling = u128::MAX;
    e.fee.total_normalized_debt = debt;
    (e, held(debt * 3, debt))
}

fn offered(value: &Value) -> u128 {
    value.as_str().unwrap().parse().unwrap()
}

/// Every two seconds at first, then every seventeen, up to the last usable moment.
fn moments() -> impl Iterator<Item = u64> {
    (0..=60_000)
        .step_by(2_000)
        .chain((60_000..USABLE).step_by(17_000))
        .chain([USABLE])
}

fn preview_at(
    (e, h): &(Engine, Holdings),
    operation: &str,
    amounts: (u128, u128),
    later: u64,
) -> Value {
    let mut request = preview_request(e.clone(), *h, operation, amounts);
    request.clock = clock(NOW + later);
    operation_preview(request).unwrap()
}

#[test]
fn a_full_repayment_offered_at_one_read_passes_at_later_ones() {
    for debt in SIZES {
        let at = sized(debt, ONE);
        let offer = overview(at.0.clone(), at.1);
        let amount = offered(&offer["repay"]["fullWithAllowance"]);
        for later in moments() {
            let p = preview_at(&at, "repay", (0, amount), later);
            assert_eq!(
                (&p["allowed"], &p["violationLater"], &p["clearsDebt"]),
                (&json!(true), &Value::Null, &json!(true)),
                "debt {debt}, {later} ms later"
            );
            // Only the debt of that moment is taken, not what was authorised.
            let owed = payoff(&at.0, at.1, NOW + later).unwrap().unwrap();
            assert_eq!(offered(&p["burnedAmount"]), owed);
        }
    }
    // It doesn't hold for ever, and then says so before anything is sent.
    let at = sized(1_000_000_000, ONE);
    let offer = overview(at.0.clone(), at.1);
    let amount = offered(&offer["repay"]["fullWithAllowance"]);
    let old = preview_at(&at, "repay", (0, amount), USABLE + 10_000);
    assert_eq!(
        (&old["allowed"], &old["violationLater"]),
        (&json!(true), &json!("debt_below_minimum"))
    );
}

#[test]
fn a_closing_authorises_what_lasts_until_its_block() {
    for debt in SIZES {
        let (e, h) = sized(debt, ONE);
        let agreed = offered(&overview(e.clone(), h)["repay"]["fullWithAllowance"]);
        for later in moments() {
            let step = next_closing_step(ClosingStepRequest {
                stablecoin_program_id: account_id_hex(PROGRAM),
                owner_id: account_id_hex(id(7)),
                position: position(h),
                engine: engine_read(e.clone()),
                clock: clock(NOW + later),
                device_time: None,
                allowance_milliseconds: None,
                expected_step: Some("repay".into()),
                maximum_burn: Some(json!(agreed.to_string())),
            })
            .unwrap();
            assert_eq!(step["isExpected"], true);
            let maximum = offered(&step["amount"]);
            assert!(maximum <= agreed);
            let block = NOW + later + DEFAULT_ALLOWANCE_MILLISECONDS;
            let paid = outcome(&e, h, Operation::Repay { maximum }, block).unwrap();
            assert_eq!(
                (paid.violation, paid.after.unwrap().normalized_debt),
                (None, 0)
            );
        }
    }
}

#[test]
fn an_offered_mint_or_withdrawal_passes_at_later_reads() {
    // A rising redemption price erodes the ratio as well.
    for rate in [ONE, ONE + 3_000_000_000_000_000] {
        for debt in SIZES {
            let at = sized(debt, rate);
            let offer = overview(at.0.clone(), at.1);
            for later in moments() {
                for limit in ["suggested", "withMargin"] {
                    let mint = offered(&offer["mint"][limit]);
                    let withdraw = offered(&offer["withdraw"][limit]);
                    for p in [
                        preview_at(&at, "mint", (0, mint), later),
                        preview_at(&at, "withdraw", (withdraw, 0), later),
                    ] {
                        assert_eq!(
                            (&p["allowed"], &p["violationLater"]),
                            (&json!(true), &Value::Null),
                            "{} {limit} at {debt}, {later} ms later",
                            p["operation"]
                        );
                        // What keeps the margin when it is offered keeps it when it is sent.
                        assert!(limit == "suggested" || p["needsWarning"] == false);
                    }
                }
            }
        }
    }
}

// The loan of the end-to-end tests: amounts of a token with 18 decimals, where a single
// millisecond of the fee is worth many units.
fn loan() -> (Engine, Holdings) {
    let (mut e, h) = sized(200 * 10_u128.pow(18), ONE);
    e.parameters.minimum_debt_amount = 10 * 10_u128.pow(18);
    (e, h)
}

#[test]
fn an_offer_is_good_until_its_last_millisecond_and_then_refused_before_it_is_sent() {
    let at = loan();
    let offer = overview(at.0.clone(), at.1);
    assert_eq!(offer["withdraw"]["usableText"], "15 minutes");
    let withdraw = offered(&offer["withdraw"]["suggested"]);
    let repay = offered(&offer["repay"]["fullWithAllowance"]);
    for (operation, amounts, code) in [
        ("withdraw", (withdraw, 0), "position_undercollateralized"),
        ("repay", (0, repay), "debt_below_minimum"),
    ] {
        let last = preview_at(&at, operation, amounts, USABLE);
        assert_eq!(
            (&last["allowed"], &last["violationLater"]),
            (&json!(true), &Value::Null),
            "{operation}"
        );
        let late = preview_at(&at, operation, amounts, USABLE + 1);
        assert_eq!(late["violationLater"], code, "{operation}");
    }
    // The program's own check: a withdrawal lands at the end of the half hour, not after.
    let taken = Operation::Withdraw { amount: withdraw };
    assert_eq!(violation(&at.0, at.1, taken, NOW + OFFER), None);
    assert!(violation(&at.0, at.1, taken, NOW + OFFER + 1).is_some());
    let more = Operation::Withdraw {
        amount: withdraw + 1,
    };
    assert!(violation(&at.0, at.1, more, NOW + OFFER).is_some());
    // A mint is offered with the fee on itself held back, so it lasts longer than that.
    let mint = offered(&offer["mint"]["suggested"]);
    for later in [OFFER - 1, OFFER, OFFER + 1] {
        let minted = Operation::Mint { amount: mint };
        assert_eq!(violation(&at.0, at.1, minted, NOW + later), None);
    }
}

// Sent with the largest amount a preview lets through, and carried out at the last
// millisecond it looks ahead.
#[test]
fn the_largest_sendable_amount_lands_at_the_end_of_the_look_ahead_and_one_more_does_not() {
    let at = loan();
    for operation in ["mint", "withdraw"] {
        let amounts = |amount| {
            if operation == "mint" {
                (0, amount)
            } else {
                (amount, 0)
            }
        };
        let passes = |amount| {
            let p = preview_at(&at, operation, amounts(amount), 0);
            p["allowed"] == true && p["violationLater"] == Value::Null
        };
        let (mut most, mut refused) = (1, at.1.collateral);
        assert!(passes(most) && !passes(refused));
        while refused - most > 1 {
            let middle = most + (refused - most) / 2;
            if passes(middle) {
                most = middle;
            } else {
                refused = middle;
            }
        }
        let run = |amount, at_time| {
            let operation = if operation == "mint" {
                Operation::Mint { amount }
            } else {
                Operation::Withdraw { amount }
            };
            violation(&at.0, at.1, operation, at_time)
        };
        let end = NOW + DEFAULT_ALLOWANCE_MILLISECONDS;
        assert_eq!(
            (run(most, NOW), run(most, end)),
            (None, None),
            "{operation}"
        );
        assert!(run(most + 1, end).is_some(), "{operation}");
        // The look-ahead is what refuses it: now it would still pass.
        assert_eq!(run(most + 1, NOW), None, "{operation}");
    }
}

#[test]
fn the_limits_offered_for_an_opening_pass_at_later_reads() {
    for debt in SIZES {
        let at = sized(debt, ONE);
        let collateral = at.1.collateral;
        let offer = preview_at(&at, "open", (collateral, 0), 0);
        for limit in ["minimum", "suggested", "withMargin"] {
            let mint = offered(&offer["mint"][limit]);
            for later in moments() {
                let p = preview_at(&at, "open", (collateral, mint), later);
                assert_eq!(
                    (&p["allowed"], &p["violationLater"]),
                    (&json!(true), &Value::Null),
                    "{limit} at {debt}, {later} ms later"
                );
            }
        }
    }
}

// The largest mint goes up and down by a unit as the fee grows, so checking the first and
// the last moment isn't enough. Seen on a local chain: 13,333,333 offered against
// 20,000,000, and refused two minutes later.
#[test]
fn an_offered_mint_passes_at_every_moment_whatever_the_fee_so_far() {
    let mut refused_between_the_ends = 0;
    for step in 0..400_u128 {
        // As if the fee had run for up to a day, in uneven steps.
        let (mut e, _) = sized(1_000, ONE);
        e.fee.accumulated_rate_at_last_accrual = ONE + step * 324_017_000_000_000_000_003;
        for (collateral, debt) in [(20_000_000, 0), (40_000, 0), (3_000_017, 1_000_003)] {
            let h = held(collateral, debt);
            let until = NOW + OFFER;
            let most = lasting_maximum_mint(&e, h, NOW, until).unwrap().amount;
            let least = lasting_minimum_mint(&e, h, NOW).unwrap();
            let ends = maximum_mint(&e, h, NOW)
                .unwrap()
                .amount
                .min(maximum_mint(&e, h, until).unwrap().amount);
            // Not needlessly low: at most the fee of the window on the largest debt the
            // collateral carries at 150%, and one unit where the units of debt are rounded
            // down. For 20,000,000 that is 13,333,333 / 370,370 = 36, rounded up, and 1.
            let fee = fee_of_an_offer(collateral * 2 / 3);
            assert!(most <= ends && ends - most <= fee + 1, "{ends} - {most}");
            let mut between = false;
            for at in (NOW..=until).step_by(7_000) {
                for amount in [most, least] {
                    let o = outcome(&e, h, Operation::Mint { amount }, at).unwrap();
                    assert_eq!(o.violation, None, "{amount} on {h:?} at {}", at - NOW);
                }
                between |= maximum_mint(&e, h, at).unwrap().amount < ends;
            }
            refused_between_the_ends += u32::from(between);
        }
    }
    // The case this is about does occur here.
    assert!(refused_between_the_ends > 0);
}

// The fee and the redemption price each stop seven days after their last update. When one
// stops inside the half hour and the other goes the other way, the worst moment is
// neither the first nor the last.
#[test]
fn an_offer_holds_when_the_fee_or_the_price_stops_meanwhile() {
    const AT: u64 = NOW + WINDOW * 2;
    const UNTIL: u64 = AT + OFFER;
    const FALLING: u128 = ONE - 21_000_000_000_000_000;
    const RISING: u128 = ONE + 21_000_000_000_000_000;
    let mut inside = 0;
    for rate in [FALLING, RISING, ONE] {
        for fee in [FEE, ONE + 21_965_000_000_000_000] {
            for (fee_left, price_left) in [
                (250_001, 9_000_000),
                (9_000_000, 250_001),
                (90_000, 400_000),
            ] {
                for debt in [
                    20_000,
                    1_000_000_007,
                    10_u128.pow(18) + 9,
                    10_u128.pow(27) + 1,
                ] {
                    let (mut e, _) = sized(debt, rate);
                    e.parameters.stability_fee_per_millisecond = fee;
                    e.parameters.minimum_debt_amount = 1;
                    e.fee.accumulated_rate_at_last_accrual = ONE * 5 / 4 + 1;
                    e.fee.last_accrued_at = AT - WINDOW + fee_left;
                    e.redemption.last_updated_at = AT - WINDOW + price_left;
                    let h = held(debt * 9, debt);
                    let mint = lasting_maximum_mint(&e, h, AT, UNTIL).unwrap().amount;
                    let withdraw = lasting_maximum_withdrawal(&e, h, AT, UNTIL).unwrap().amount;
                    assert!(mint > 0 && withdraw > 0);
                    let most = |at| maximum_withdrawal(&e, h, at).unwrap().amount;
                    inside += u32::from(withdraw < most(AT).min(most(UNTIL)));
                    // Tight: some state and moment allows just that much. Somebody else can
                    // start again what stopped.
                    let mut tight = false;
                    let states = [
                        e.clone(),
                        updated(&e, AT, true, false),
                        updated(&e, AT, false, true),
                        updated(&e, AT, true, true),
                    ];
                    let moments = (AT..=UNTIL)
                        .step_by(10_000)
                        .chain([AT + fee_left, AT + price_left]);
                    for at in moments.filter(|at| *at <= UNTIL) {
                        for operation in [
                            Operation::Mint { amount: mint },
                            Operation::Withdraw { amount: withdraw },
                        ] {
                            assert_eq!(
                                violation(&e, h, operation, at),
                                None,
                                "{operation:?} at {}",
                                at - AT
                            );
                        }
                        tight |= states
                            .iter()
                            .any(|e| maximum_withdrawal(e, h, at).unwrap().amount == withdraw);
                    }
                    assert!(tight, "{withdraw} is lower than it must be");
                }
            }
        }
    }
    assert!(inside > 0);
}

#[test]
fn a_preview_sees_a_stop_inside_its_look_ahead() {
    const AT: u64 = NOW + WINDOW * 2;
    let (mut e, _) = sized(1_000_000_007, ONE - 21_000_000_000_000_000);
    e.parameters.stability_fee_per_millisecond = ONE + 21_965_000_000_000_000;
    e.fee.last_accrued_at = AT - WINDOW + 60_000;
    e.redemption.last_updated_at = AT;
    let h = held(9_000_000_000, 1_000_000_007);
    let most = |at| maximum_withdrawal(&e, h, at).unwrap().amount;
    let amount = most(AT).min(most(AT + DEFAULT_ALLOWANCE_MILLISECONDS));
    assert!(most(AT + 60_000) < amount);
    let mut request = preview_request(e.clone(), h, "withdraw", (amount, 0));
    request.clock = clock(AT);
    let p = operation_preview(request).unwrap();
    assert_eq!(p["allowed"], true);
    assert_eq!(p["violationLater"], "position_undercollateralized");
}

/// The engine after somebody else's transaction at `at`, by the program's own arithmetic.
fn updated(e: &Engine, at: u64, fee: bool, price: bool) -> Engine {
    let mut after = e.clone();
    if fee {
        after.fee.accumulated_rate_at_last_accrual = compute_current_accumulated_rate(
            e.fee.accumulated_rate_at_last_accrual,
            e.parameters.stability_fee_per_millisecond,
            e.fee.last_accrued_at,
            at,
        );
        after.fee.last_accrued_at = at;
    }
    if price {
        after.redemption.redemption_price_at_last_update =
            bound_redemption_price(compute_current_redemption_price_wide(
                e.redemption.redemption_price_at_last_update,
                e.redemption.redemption_rate_per_millisecond,
                e.redemption.last_updated_at,
                at,
            ));
        after.redemption.last_updated_at = at;
    }
    after
}

/// Fifth review, 1: the fee or the price has stopped, or stops soon, and anybody starts it
/// again between the click and the block.
#[test]
fn an_offer_holds_when_somebody_starts_the_fee_or_the_price_again() {
    let minute = 60_000;
    // How long before the snapshot the seven days were over; negative: not yet.
    for stopped_for in [DAY as i64, 0, -(minute as i64), -10 * minute as i64] {
        for (fee, price) in [(true, false), (false, true), (true, true)] {
            for rate in [ONE + 1_500_000_000_000_000, ONE - 1_500_000_000_000_000] {
                let now = NOW + 30 * DAY;
                let last =
                    u64::try_from(i64::try_from(now - WINDOW).unwrap() - stopped_for).unwrap();
                let (mut e, h) = loan();
                e.redemption.redemption_rate_per_millisecond = rate;
                e.fee.last_accrued_at = if fee { last } else { now };
                e.redemption.last_updated_at = if price { last } else { now };
                let o = position_overview(PositionOverviewRequest {
                    stablecoin_program_id: account_id_hex(PROGRAM),
                    owner_id: account_id_hex(id(7)),
                    position: position(h),
                    engine: engine_read(e.clone()),
                    clock: clock(now),
                    device_time: None,
                    warning_margin: None,
                    allowance_milliseconds: None,
                })
                .unwrap();
                let withdraw = offered(&o["withdraw"]["suggested"]);
                let mint = offered(&o["mint"]["suggested"]);
                let repay = offered(&o["repay"]["fullWithAllowance"]);
                for poked_after in [0, 1_000, minute, 12 * minute, 29 * minute] {
                    let after = updated(&e, now + poked_after, fee, price);
                    for later in (0..=30).map(|m| m * minute).filter(|l| *l >= poked_after) {
                        for operation in [
                            Operation::Withdraw { amount: withdraw },
                            Operation::Mint { amount: mint },
                            Operation::Repay { maximum: repay },
                        ] {
                            assert_eq!(
                                violation(&after, h, operation, now + later),
                                None,
                                "{operation:?} stopped {stopped_for} rate {rate} poke {poked_after} at {later}"
                            );
                        }
                    }
                }
            }
        }
    }
}

/// The same for an amount that was typed: a preview fifteen minutes ahead refuses what a
/// restarted fee would break, and closing authorises what clears the debt then.
#[test]
fn a_preview_sees_that_a_stopped_fee_can_start_again() {
    let (mut e, h) = loan();
    let now = NOW + 30 * DAY;
    e.fee.last_accrued_at = now - WINDOW - DAY;
    e.redemption.last_updated_at = now;
    let most = maximum_withdrawal(&e, h, now).unwrap().amount;
    let at = |operation: &str, amounts| {
        let mut request = preview_request(e.clone(), h, operation, amounts);
        request.clock = clock(now);
        operation_preview(request).unwrap()
    };
    let p = at("withdraw", (most, 0));
    assert_eq!(
        (&p["allowed"], &p["violationLater"]),
        (&json!(true), &json!("position_undercollateralized"))
    );
    let cost = payoff(&e, h, now).unwrap().unwrap();
    let p = at("repay", (0, cost));
    assert_eq!(p["violationLater"], "debt_below_minimum");
    let restarted = updated(&e, now, true, false);
    let ClosingStep::Repay { maximum } = closing_step(&e, h, now, OFFER).unwrap() else {
        panic!("there is debt")
    };
    assert_eq!(Some(maximum), payoff(&restarted, h, now + OFFER).unwrap());
    assert!(maximum > cost);
}

/// Sixth review, 1: no block for a while, so the chain's clock stands still. The device's
/// goes on, and the block that ends the pause has its time.
#[test]
fn a_pause_of_the_network_does_not_stop_the_time() {
    let minute = 60_000;
    let (mut e, h) = loan();
    let block = NOW + 30 * DAY;
    e.fee.last_accrued_at = block;
    e.redemption.last_updated_at = block;
    let asked = |operation: &str, amounts, device: u64| {
        let mut request = preview_request(e.clone(), h, operation, amounts);
        request.clock = clock(block);
        request.device_time = Some(json!(device.to_string()));
        operation_preview(request).unwrap()
    };
    let listed = |device: u64| {
        position_overview(PositionOverviewRequest {
            stablecoin_program_id: account_id_hex(PROGRAM),
            owner_id: account_id_hex(id(7)),
            position: position(h),
            engine: engine_read(e.clone()),
            clock: clock(block),
            device_time: Some(json!(device.to_string())),
            warning_margin: None,
            allowance_milliseconds: None,
        })
        .unwrap()
    };
    // An amount a little above the named limit: good until sixteen minutes after the block.
    let most = |at| maximum_withdrawal(&e, h, at).unwrap().amount;
    let typed = most(block + 16 * minute);
    let offered_then = offered(&listed(block)["withdraw"]["suggested"]);
    assert!(typed > offered_then);
    let late = "position_undercollateralized";
    for (amount, sent, refused) in [
        (typed, 0, false),
        (typed, 12, true),
        (offered_then, 0, false),
        (offered_then, 15, false),
        (offered_then, 29, true),
    ] {
        let p = asked("withdraw", (amount, 0), block + sent * minute);
        assert_eq!(p["allowed"], true);
        assert_eq!(
            p["violationLater"],
            if refused { json!(late) } else { Value::Null },
            "sent {sent} minutes after the block"
        );
        // What it lets through holds for fifteen minutes from there.
        assert!(refused || amount <= most(block + (sent + 15) * minute));
    }
    // What is offered during the pause counts from then as well.
    let during = listed(block + 29 * minute);
    let repay = offered(&during["repay"]["fullWithAllowance"]);
    assert_eq!(Some(repay), payoff(&e, h, block + 59 * minute).unwrap());
    let closing = next_closing_step(ClosingStepRequest {
        stablecoin_program_id: account_id_hex(PROGRAM),
        owner_id: account_id_hex(id(7)),
        position: position(h),
        engine: engine_read(e.clone()),
        clock: clock(block),
        device_time: Some(json!((block + 29 * minute).to_string())),
        allowance_milliseconds: None,
        expected_step: None,
        maximum_burn: None,
    })
    .unwrap();
    assert_eq!(offered(&closing["amount"]), repay);
    for operation in ["withdraw", "mint"] {
        let amount = offered(&during[operation]["suggested"]);
        let amounts = if operation == "mint" {
            (0, amount)
        } else {
            (amount, 0)
        };
        let p = asked(operation, amounts, block + 44 * minute);
        assert_eq!(p["violationLater"], Value::Null, "{operation}");
        // A mint's limit is a little stricter than it has to be, so that one holds longer.
        let past = asked(operation, amounts, block + 46 * minute);
        assert!(operation == "mint" || past["violationLater"] == late);
    }
}

/// The device's clock is the user's, and can be wrong.
#[test]
fn a_wrong_device_clock_blocks_nobody() {
    let (mut e, h) = loan();
    let block = NOW + 30 * DAY;
    e.fee.last_accrued_at = block;
    e.redemption.last_updated_at = block;
    let listed = |device: Option<u64>| {
        position_overview(PositionOverviewRequest {
            stablecoin_program_id: account_id_hex(PROGRAM),
            owner_id: account_id_hex(id(7)),
            position: position(h),
            engine: engine_read(e.clone()),
            clock: clock(block),
            device_time: device.map(|device| json!(device.to_string())),
            warning_margin: None,
            allowance_milliseconds: None,
        })
        .unwrap()
    };
    // Behind the last block: that one counts.
    assert_eq!(listed(Some(0)), listed(None));
    assert_eq!(listed(Some(block - 1)), listed(None));
    // Ahead, by a day or by the age of the universe: a day.
    assert_eq!(listed(Some(u64::MAX)), listed(Some(block + DAY)));
    let ahead = listed(Some(u64::MAX));
    for operation in ["withdraw", "mint"] {
        let of = |o: &Value| offered(&o[operation]["suggested"]);
        let (less, usual) = (of(&ahead), of(&listed(None)));
        // A day of a fee of 4.8% a year takes about a seven thousandth of the debt.
        assert!(less < usual && less > usual - usual / 1_000, "{operation}");
        let amounts = if operation == "mint" {
            (0, less)
        } else {
            (less, 0)
        };
        let mut request = preview_request(e.clone(), h, operation, amounts);
        request.clock = clock(block);
        request.device_time = Some(json!(u64::MAX.to_string()));
        let p = operation_preview(request).unwrap();
        assert_eq!(
            (&p["allowed"], &p["violationLater"]),
            (&json!(true), &Value::Null)
        );
    }
    // A full repayment needs a day of the fee more than the debt. Without that, part of it goes.
    let repaying = |amount: u128, balance: u128| {
        let mut request = preview_request(e.clone(), h, "repay", (0, amount));
        request.clock = clock(block);
        request.device_time = Some(json!(u64::MAX.to_string()));
        request.user_stablecoin_holding_id = Some(account_id_hex(id(8)));
        request.user_stablecoin_holding = Some(read(
            Actor::new(id(8), TOKEN),
            token_core::TokenState::Holding(token_core::TokenHolding {
                definition_id: e.parameters.stablecoin_definition_id,
                balance,
            })
            .encode(),
        ));
        let p = operation_preview(request).unwrap();
        p["allowed"] == true && p["violationLater"].is_null()
    };
    let debt = offered(&ahead["repay"]["full"]);
    let all = offered(&ahead["repay"]["fullWithAllowance"]);
    assert!(all > debt && all < debt + debt / 1_000);
    assert!(repaying(all, all));
    assert!(!repaying(all, debt));
    assert!(repaying(debt / 2, debt));
}

/// Sixth review, 4: an account that can't be read is named, and hides no other.
#[test]
fn token_holdings_names_what_it_could_not_read() {
    let e = protocol(ONE * 3 / 2, FEE, ONE);
    let holding = |account: u8, definition, balance| {
        read(
            Actor::new(id(account), TOKEN),
            token_core::TokenState::Holding(token_core::TokenHolding {
                definition_id: definition,
                balance,
            })
            .encode(),
        )
    };
    let mut lost = holding(21, e.parameters.stablecoin_definition_id, 5);
    lost.status = "backend_error".into();
    lost.account = None;
    let listed = token_holdings(TokenHoldingsRequest {
        stablecoin_program_id: account_id_hex(PROGRAM),
        engine: engine_read(e.clone()),
        accounts: vec![
            lost,
            holding(22, e.parameters.collateral_definition_id, 7),
            holding(23, e.parameters.stablecoin_definition_id, 9),
        ],
    })
    .unwrap();
    assert_eq!(listed["collateral"][0]["balance"], "7");
    assert_eq!(listed["stablecoin"][0]["balance"], "9");
    assert_eq!(listed["unreadAccounts"], json!([id(21).to_string()]));
}
