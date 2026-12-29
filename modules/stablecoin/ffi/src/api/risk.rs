//! What a borrower needs to know before acting: the effect of an operation, the
//! largest amounts the program would accept, and where the ratio is heading.
//!
//! Pure functions. Each takes the engine state, a position and the time `at` it is
//! asked about, so the same snapshot always gives the same answer.
//!
//! # Units
//! - Collateral, debt and mint amounts: whole base units of their token.
//! - Rates, ratios and prices: fixed point, `FIXED_POINT_ONE` (`10^27`) is `1.0`. A price is base
//!   units of collateral per base unit of stablecoin.
//! - Times: milliseconds since the epoch. Durations: milliseconds.
//!
//! # Rounding
//! Always against the borrower's optimism. Debt rounds up, a ratio rounds down, a
//! maximum is the largest whole amount that passes, and the price at the minimum is
//! the largest fixed-point price that still passes.
//!
//! Every accept or reject answer comes from `stablecoin_core`'s own functions. The
//! divisions here only find the candidate; the tests check that the program's
//! predicate accepts it and rejects the next one.

use std::panic::{catch_unwind, AssertUnwindSafe};

use alloy_primitives::U512;
use stablecoin_core::{
    bound_redemption_price,
    collateralization::collateralization_values,
    debt_limits::{meets_debt_floor, within_debt_ceiling},
    math::{
        compute_current_accumulated_rate, compute_repayment, mul_div_ceil, try_project_rate_wide,
        FIXED_POINT_ONE, MAXIMUM_COMPOUNDING_WINDOW_MILLISECONDS,
    },
    Engine,
};

use super::StablecoinApiError;

/// Longest horizon a projection accepts, and how far the search for the minimum
/// looks: ten years of 365 days.
pub const MAXIMUM_HORIZON_MILLISECONDS: u64 = 10 * 365 * 24 * 60 * 60 * 1_000;

/// Longest allowance for the time between a snapshot and inclusion: one day.
pub const MAXIMUM_ALLOWANCE_MILLISECONDS: u64 = 24 * 60 * 60 * 1_000;

/// Collateral and normalized debt of one position. Both zero for "no position yet".
#[derive(Clone, Copy, Debug, Default, Eq, PartialEq)]
pub struct Holdings {
    pub collateral: u128,
    pub normalized_debt: u128,
}

/// The two projected multipliers every health answer depends on.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct Prices {
    pub accumulator: U512,
    pub redemption_price: U512,
}

/// How a position stands at one moment.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct Standing {
    /// What is owed, fee included, in fixed point: `normalized_debt x accumulator`. Not
    /// rounded, because the program's collateral check doesn't round it either.
    pub owed: U512,
    /// Cost to clear the debt: `owed` rounded up to whole units, as a repayment is.
    pub debt: U512,
    /// Rounded down. `None` without debt, when there is no ratio to speak of.
    /// `ratio >= minimum` is exactly the program's own answer.
    pub ratio: Option<U512>,
    /// Largest redemption price the position still passes at. `None` without debt.
    pub price_at_minimum: Option<U512>,
    pub is_healthy: bool,
}

/// Why a maximum is not larger.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum Limit {
    /// The whole amount is available.
    None,
    Ratio,
    DebtCeiling,
    /// The most the ratio allows is still under the protocol's minimum debt.
    DebtFloor,
    Frozen,
    /// The projected redemption price is zero and the program rejects the operation.
    PriceZero,
}

impl Limit {
    #[must_use]
    pub const fn code(self) -> &'static str {
        match self {
            Self::None => "none",
            Self::Ratio => "ratio",
            Self::DebtCeiling => "debt_ceiling",
            Self::DebtFloor => "debt_floor",
            Self::Frozen => "protocol_frozen",
            Self::PriceZero => "redemption_price_zero",
        }
    }
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct Maximum {
    pub amount: u128,
    pub limit: Limit,
}

/// One user operation. `Open` includes an optional mint in the same flow.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum Operation {
    Open {
        collateral: u128,
        mint: u128,
    },
    Deposit {
        amount: u128,
    },
    Withdraw {
        amount: u128,
    },
    Mint {
        amount: u128,
    },
    /// `maximum` is a ceiling: the program burns no more than the debt.
    Repay {
        maximum: u128,
    },
}

/// The outcome of an operation at one moment.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct Outcome {
    /// `None` when the amounts themselves are impossible, such as withdrawing more
    /// than there is.
    pub after: Option<Holdings>,
    /// The rule the program would reject the operation for.
    pub violation: Option<&'static str>,
    /// Stablecoins actually burned by a repayment, otherwise zero.
    pub burned: u128,
}

/// Runs the program's own arithmetic, which panics where the guest would revert.
fn program<T>(code: &'static str, operation: impl FnOnce() -> T) -> Result<T, StablecoinApiError> {
    catch_unwind(AssertUnwindSafe(operation)).map_err(|_| StablecoinApiError::new(code))
}

fn projection_overflow() -> StablecoinApiError {
    StablecoinApiError::new("health_projection_overflow")
}

/// The multipliers at `at`, by the program's wide projection.
///
/// # Errors
/// `health_projection_overflow` if an exact value does not fit.
pub fn prices(engine: &Engine, at: u64) -> Result<Prices, StablecoinApiError> {
    Ok(Prices {
        accumulator: try_project_rate_wide(
            engine.fee.accumulated_rate_at_last_accrual,
            engine.parameters.stability_fee_per_millisecond,
            engine.fee.last_accrued_at,
            at,
        )
        .ok_or_else(projection_overflow)?,
        redemption_price: try_project_rate_wide(
            engine.redemption.redemption_price_at_last_update,
            engine.redemption.redemption_rate_per_millisecond,
            engine.redemption.last_updated_at,
            at,
        )
        .ok_or_else(projection_overflow)?,
    })
}

/// The accumulator that minting and repaying are priced with, which the program
/// keeps in `u128`.
fn accumulator(engine: &Engine, at: u64) -> Result<u128, StablecoinApiError> {
    let value = program("debt_pricing_arithmetic_error", || {
        compute_current_accumulated_rate(
            engine.fee.accumulated_rate_at_last_accrual,
            engine.parameters.stability_fee_per_millisecond,
            engine.fee.last_accrued_at,
            at,
        )
    })?;
    if value == 0 {
        return Err(StablecoinApiError::new("debt_pricing_arithmetic_error"));
    }
    Ok(value)
}

fn is_healthy(holdings: Holdings, prices: Prices, minimum_ratio: u128) -> bool {
    collateralization_values(
        holdings.collateral,
        holdings.normalized_debt,
        prices.accumulator,
        prices.redemption_price,
        minimum_ratio,
    )
    .is_collateralized()
}

/// How `holdings` stand against `minimum_ratio` at the given multipliers.
///
/// # Errors
/// `health_arithmetic_overflow` if a requirement does not fit 512 bits.
pub fn standing(
    holdings: Holdings,
    prices: Prices,
    minimum_ratio: u128,
) -> Result<Standing, StablecoinApiError> {
    let overflow = || StablecoinApiError::new("health_arithmetic_overflow");
    let one = U512::from(FIXED_POINT_ONE);
    let owed = U512::from(holdings.normalized_debt)
        .checked_mul(prices.accumulator)
        .ok_or_else(overflow)?;
    let healthy = is_healthy(holdings, prices, minimum_ratio);
    // The operands with one factor replaced isolate that factor by division:
    // a ratio of 1.0 leaves the ratio, a price of one unit leaves the price.
    let at_ratio_one = collateralization_values(
        holdings.collateral,
        holdings.normalized_debt,
        prices.accumulator,
        prices.redemption_price,
        FIXED_POINT_ONE,
    );
    let at_price_unit = collateralization_values(
        holdings.collateral,
        holdings.normalized_debt,
        prices.accumulator,
        U512::ONE,
        minimum_ratio,
    );
    if at_ratio_one.requirement_saturated || at_price_unit.requirement_saturated {
        return Err(overflow());
    }
    let has_debt = holdings.normalized_debt != 0;
    Ok(Standing {
        owed,
        debt: div_ceil(owed, one),
        ratio: if has_debt {
            // At most 128 + 4 * 90 bits, so the product fits.
            (at_ratio_one.collateral_value * one)
                .checked_div(at_ratio_one.required_collateral_value)
        } else {
            None
        },
        price_at_minimum: if has_debt {
            at_price_unit
                .collateral_value
                .checked_div(at_price_unit.required_collateral_value)
        } else {
            None
        },
        is_healthy: healthy,
    })
}

pub(super) fn div_ceil(value: U512, divisor: U512) -> U512 {
    let quotient = value / divisor;
    if (value % divisor).is_zero() {
        quotient
    } else {
        quotient + U512::ONE
    }
}

fn narrow(value: U512) -> u128 {
    u128::try_from(value).unwrap_or(u128::MAX)
}

/// The largest withdrawal the program accepts at `at`.
///
/// Zero for a position already below the minimum. Without debt it is all of the
/// collateral, frozen or not.
///
/// # Errors
/// If the multipliers or the requirement overflow.
pub fn maximum_withdrawal(
    engine: &Engine,
    holdings: Holdings,
    at: u64,
) -> Result<Maximum, StablecoinApiError> {
    if holdings.normalized_debt == 0 {
        return Ok(Maximum {
            amount: holdings.collateral,
            limit: Limit::None,
        });
    }
    let none = |limit| Ok(Maximum { amount: 0, limit });
    if engine.parameters.is_frozen {
        return none(Limit::Frozen);
    }
    let prices = prices(engine, at)?;
    if prices.redemption_price.is_zero() {
        return none(Limit::PriceZero);
    }
    // One unit of collateral gives the scale of the comparison.
    let values = collateralization_values(
        1,
        holdings.normalized_debt,
        prices.accumulator,
        prices.redemption_price,
        engine.parameters.minimum_collateralization_ratio,
    );
    if values.requirement_saturated {
        return none(Limit::Ratio);
    }
    let needed = div_ceil(values.required_collateral_value, values.collateral_value);
    Ok(Maximum {
        amount: u128::try_from(needed)
            .ok()
            .and_then(|needed| holdings.collateral.checked_sub(needed))
            .unwrap_or(0),
        limit: Limit::Ratio,
    })
}

/// The largest mint the program accepts at `at`, before looking at token balances.
///
/// Bounded by the ratio and by what is left under the debt ceiling. Zero with
/// [`Limit::DebtFloor`] when even that would leave less than the minimum debt.
///
/// # Errors
/// If the multipliers overflow.
pub fn maximum_mint(
    engine: &Engine,
    holdings: Holdings,
    at: u64,
) -> Result<Maximum, StablecoinApiError> {
    let none = |limit| Ok(Maximum { amount: 0, limit });
    if engine.parameters.is_frozen {
        return none(Limit::Frozen);
    }
    let accumulator = accumulator(engine, at)?;
    let redemption_price = prices(engine, at)?.redemption_price;
    if redemption_price.is_zero() {
        return none(Limit::PriceZero);
    }
    let per_unit = collateralization_values(
        holdings.collateral,
        1,
        U512::from(accumulator),
        redemption_price,
        engine.parameters.minimum_collateralization_ratio,
    );
    let most_debt = if per_unit.requirement_saturated {
        0
    } else {
        per_unit
            .collateral_value
            .checked_div(per_unit.required_collateral_value)
            .map_or(u128::MAX, narrow)
    };
    let by_ratio = most_debt.saturating_sub(holdings.normalized_debt);
    let one = U512::from(FIXED_POINT_ONE);
    let most_total =
        narrow(U512::from(engine.parameters.debt_ceiling) * one / U512::from(accumulator));
    let by_ceiling = most_total.saturating_sub(engine.fee.total_normalized_debt);
    let (normalized, limit) = if by_ceiling < by_ratio {
        (by_ceiling, Limit::DebtCeiling)
    } else {
        (by_ratio, Limit::Ratio)
    };
    // A mint of `a` adds ceil(a / accumulator), so the largest `a` that adds no more
    // than `normalized` is its floor.
    let amount = narrow(U512::from(normalized) * U512::from(accumulator) / one);
    if amount == 0 {
        return none(limit);
    }
    let added = program("debt_pricing_arithmetic_error", || {
        mul_div_ceil(amount, FIXED_POINT_ONE, accumulator)
    })?;
    let floor = engine.parameters.minimum_debt_amount;
    match holdings.normalized_debt.checked_add(added) {
        Some(debt) if meets_debt_floor(debt, accumulator, floor) => Ok(Maximum { amount, limit }),
        _ => none(Limit::DebtFloor),
    }
}

/// When the fee and the redemption price stop: seven days after their last update.
fn stops(engine: &Engine) -> [u64; 2] {
    [
        engine.fee.last_accrued_at,
        engine.redemption.last_updated_at,
    ]
    .map(|last| last.saturating_add(MAXIMUM_COMPOUNDING_WINDOW_MILLISECONDS))
}

/// `engine` with the fee accrued at `at`, as anybody can have it done. `None` if the program
/// could not store the result.
fn accrued(engine: &Engine, at: u64) -> Option<Engine> {
    let mut next = engine.clone();
    next.fee.accumulated_rate_at_last_accrual =
        u128::try_from(prices(engine, at).ok()?.accumulator).ok()?;
    next.fee.last_accrued_at = at;
    Some(next)
}

/// `engine` with the redemption price updated at `at`. The update also sets a new rate, from a
/// market price nobody knows yet. This keeps the old one, as [`Future`] does.
fn repriced(engine: &Engine, at: u64) -> Option<Engine> {
    let mut next = engine.clone();
    next.redemption.redemption_price_at_last_update =
        bound_redemption_price(prices(engine, at).ok()?.redemption_price);
    next.redemption.last_updated_at = at;
    Some(next)
}

/// The states and moments that decide what holds from `at` to `until`.
///
/// The fee and the redemption price stop seven days after their last update, until the next
/// one. If either has stopped, or does before `until`, both can happen: it stands still, or
/// somebody else's transaction starts it again. An update in between, or one later than `at`,
/// leaves a value between those two. So each counts as it is and as updated at `at`, in every
/// combination.
///
/// The moments are both ends, and the stops between them. From one to the next both values
/// compound at a constant rate, so what a debt requires only rises or only falls.
#[must_use]
pub fn deciding_states(engine: &Engine, at: u64, until: u64) -> Vec<(Engine, u64)> {
    let [fee_stop, price_stop] = stops(engine);
    let mut engines = vec![engine.clone()];
    if at < until && fee_stop < until {
        engines.extend(accrued(engine, at));
    }
    if at < until && price_stop < until {
        let updated: Vec<_> = engines.iter().filter_map(|e| repriced(e, at)).collect();
        engines.extend(updated);
    }
    engines
        .into_iter()
        .flat_map(|engine| {
            let mut moments = vec![at, until];
            moments.extend(stops(&engine).into_iter().filter(|s| at < *s && *s < until));
            moments
                .into_iter()
                .map(move |moment| (engine.clone(), moment))
        })
        .collect()
}

/// The largest withdrawal the program accepts whenever it runs from `at` to `until`.
///
/// # Errors
/// As [`maximum_withdrawal`].
pub fn lasting_maximum_withdrawal(
    engine: &Engine,
    holdings: Holdings,
    at: u64,
    until: u64,
) -> Result<Maximum, StablecoinApiError> {
    let mut least = maximum_withdrawal(engine, holdings, at)?;
    for (state, moment) in deciding_states(engine, at, until) {
        let then = maximum_withdrawal(&state, holdings, moment)?;
        if then.amount < least.amount {
            least = then;
        }
    }
    Ok(least)
}

/// The largest mint the program accepts whenever it runs from `at` to `until`.
///
/// Not the smallest of the maximums at the [`deciding_states`]: a mint is rounded to whole
/// units of normalized debt, so between them its maximum goes up and down by a unit. But
/// the units a mint adds are most at `at`, and the room for them is least at one of them.
///
/// # Errors
/// If the multipliers overflow.
pub fn lasting_maximum_mint(
    engine: &Engine,
    holdings: Holdings,
    at: u64,
    until: u64,
) -> Result<Maximum, StablecoinApiError> {
    let mut least: Option<(u128, Limit)> = None;
    for (state, moment) in deciding_states(engine, at, until) {
        let most = maximum_mint(&state, holdings, moment)?;
        if most.amount == 0 {
            return Ok(most);
        }
        let accumulator = accumulator(&state, moment)?;
        let units = program("debt_pricing_arithmetic_error", || {
            mul_div_ceil(most.amount, FIXED_POINT_ONE, accumulator)
        })?;
        if least.is_none_or(|(room, _)| units < room) {
            least = Some((units, most.limit));
        }
    }
    let (room, limit) = least.unwrap_or((0, Limit::Ratio));
    let amount = narrow(
        U512::from(room) * U512::from(accumulator(engine, at)?) / U512::from(FIXED_POINT_ONE),
    );
    if amount < lasting_minimum_mint(engine, holdings, at)? {
        return Ok(Maximum {
            amount: 0,
            limit: Limit::DebtFloor,
        });
    }
    Ok(Maximum { amount, limit })
}

/// A mint that leaves at least the minimum debt whenever it runs from `at` on: what is
/// missing at `at`. The fee only makes it less. A unit less can pass at `at`, from rounding,
/// and be too little a moment later. At least 1.
///
/// # Errors
/// If the accumulator overflows.
pub fn lasting_minimum_mint(
    engine: &Engine,
    holdings: Holdings,
    at: u64,
) -> Result<u128, StablecoinApiError> {
    let owed = narrow(
        U512::from(holdings.normalized_debt) * U512::from(accumulator(engine, at)?)
            / U512::from(FIXED_POINT_ONE),
    );
    Ok(engine
        .parameters
        .minimum_debt_amount
        .saturating_sub(owed)
        .max(1))
}

/// What it costs to clear all of the debt at `at`: `ceil(debt x accumulator)`.
/// `None` if the cost does not fit a token amount.
///
/// # Errors
/// If the accumulator overflows.
pub fn payoff(
    engine: &Engine,
    holdings: Holdings,
    at: u64,
) -> Result<Option<u128>, StablecoinApiError> {
    let accumulator = accumulator(engine, at)?;
    let repayment = compute_repayment(u128::MAX, holdings.normalized_debt, accumulator);
    Ok(
        (repayment.normalized_debt_decrement == holdings.normalized_debt)
            .then_some(repayment.amount_to_burn),
    )
}

/// What clears the debt whenever it runs from `at` to `until`: the most [`payoff`] comes to.
///
/// # Errors
/// If the accumulator overflows.
pub fn lasting_payoff(
    engine: &Engine,
    holdings: Holdings,
    at: u64,
    until: u64,
) -> Result<Option<u128>, StablecoinApiError> {
    let mut most = Some(0);
    for (state, moment) in deciding_states(engine, at, until) {
        most = most
            .zip(payoff(&state, holdings, moment)?)
            .map(|(most, cost)| most.max(cost));
    }
    Ok(most)
}

/// The largest partial repayment that leaves at least the minimum debt, or `None` if
/// only repaying everything is possible.
///
/// # Errors
/// If the accumulator overflows.
pub fn maximum_partial_repayment(
    engine: &Engine,
    holdings: Holdings,
    at: u64,
) -> Result<Option<u128>, StablecoinApiError> {
    let accumulator = U512::from(accumulator(engine, at)?);
    let one = U512::from(FIXED_POINT_ONE);
    let floor = U512::from(engine.parameters.minimum_debt_amount);
    let kept = div_ceil(floor * one, accumulator);
    let Some(removable) = U512::from(holdings.normalized_debt).checked_sub(kept) else {
        return Ok(None);
    };
    if removable.is_zero() {
        return Ok(None);
    }
    // Largest `a` with floor(a / accumulator) <= removable.
    let amount = (removable + U512::ONE) * accumulator;
    Ok(Some(narrow(div_ceil(amount, one) - U512::ONE)))
}

/// The next of the three transactions that turn a position into nothing.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum ClosingStep {
    /// Authorize this much; the program burns only what the debt costs by then.
    Repay {
        maximum: u128,
    },
    Withdraw {
        amount: u128,
    },
    Close,
}

/// What is left to do to repay in full, take the collateral out and close, read from
/// the position itself. Asking again after an interruption continues where it stopped.
///
/// `allowance` is how much later than `at` the repayment may be included and still
/// clear the debt.
///
/// # Errors
/// `repayment_arithmetic_error` if the cost does not fit a token amount.
pub fn closing_step(
    engine: &Engine,
    holdings: Holdings,
    at: u64,
    allowance: u64,
) -> Result<ClosingStep, StablecoinApiError> {
    if holdings.normalized_debt != 0 {
        let maximum = lasting_payoff(engine, holdings, at, at.saturating_add(allowance))?
            .ok_or_else(|| StablecoinApiError::new("repayment_arithmetic_error"))?;
        return Ok(ClosingStep::Repay { maximum });
    }
    Ok(match holdings.collateral {
        0 => ClosingStep::Close,
        amount => ClosingStep::Withdraw { amount },
    })
}

/// What `operation` does to `holdings` at `at`, and the rule it would break.
///
/// Follows the order of the program's checks, so the first violation is the one the
/// program reports. Token balances are the caller's to check.
///
/// # Errors
/// If the state's own arithmetic overflows.
pub fn outcome(
    engine: &Engine,
    holdings: Holdings,
    operation: Operation,
    at: u64,
) -> Result<Outcome, StablecoinApiError> {
    let changed = |after: Holdings, violation| {
        Ok(Outcome {
            after: Some(after),
            violation,
            burned: 0,
        })
    };
    let impossible = |code| {
        Ok(Outcome {
            after: None,
            violation: Some(code),
            burned: 0,
        })
    };
    let frozen = engine.parameters.is_frozen;
    match operation {
        Operation::Open { collateral, mint } => {
            let opened = Holdings {
                collateral,
                normalized_debt: 0,
            };
            if mint == 0 {
                return changed(opened, frozen.then_some("protocol_frozen"));
            }
            outcome(engine, opened, Operation::Mint { amount: mint }, at)
        }
        Operation::Deposit { amount } => match holdings.collateral.checked_add(amount) {
            Some(collateral) => changed(
                Holdings {
                    collateral,
                    ..holdings
                },
                None,
            ),
            None => impossible("collateral_amount_overflow"),
        },
        Operation::Withdraw { amount } => {
            let Some(collateral) = holdings.collateral.checked_sub(amount) else {
                return impossible("withdraw_amount_exceeds_collateral");
            };
            let after = Holdings {
                collateral,
                ..holdings
            };
            if holdings.normalized_debt == 0 {
                return changed(after, None);
            }
            if frozen {
                return changed(after, Some("protocol_frozen"));
            }
            if amount == 0 {
                return changed(after, None);
            }
            let prices = prices(engine, at)?;
            let violation = if prices.redemption_price.is_zero() {
                Some("redemption_price_zero")
            } else if is_healthy(
                after,
                prices,
                engine.parameters.minimum_collateralization_ratio,
            ) {
                None
            } else {
                Some("position_undercollateralized")
            };
            changed(after, violation)
        }
        Operation::Mint { amount } => mint_outcome(engine, holdings, amount, at),
        Operation::Repay { maximum } => {
            let accumulator = accumulator(engine, at)?;
            let repayment = compute_repayment(maximum, holdings.normalized_debt, accumulator);
            let normalized_debt = holdings.normalized_debt - repayment.normalized_debt_decrement;
            let breaks_floor = repayment.normalized_debt_decrement != 0
                && !meets_debt_floor(
                    normalized_debt,
                    accumulator,
                    engine.parameters.minimum_debt_amount,
                );
            Ok(Outcome {
                after: Some(Holdings {
                    normalized_debt,
                    ..holdings
                }),
                violation: breaks_floor.then_some("debt_below_minimum"),
                burned: repayment.amount_to_burn,
            })
        }
    }
}

fn mint_outcome(
    engine: &Engine,
    holdings: Holdings,
    amount: u128,
    at: u64,
) -> Result<Outcome, StablecoinApiError> {
    let parameters = &engine.parameters;
    let accumulator = accumulator(engine, at)?;
    let delta = program("debt_pricing_arithmetic_error", || {
        mul_div_ceil(amount, FIXED_POINT_ONE, accumulator)
    })?;
    let Some(normalized_debt) = holdings.normalized_debt.checked_add(delta) else {
        return Ok(Outcome {
            after: None,
            violation: Some("normalized_debt_overflow"),
            burned: 0,
        });
    };
    let after = Holdings {
        normalized_debt,
        ..holdings
    };
    let prices = Prices {
        accumulator: U512::from(accumulator),
        redemption_price: prices(engine, at)?.redemption_price,
    };
    let within_ceiling = engine
        .fee
        .total_normalized_debt
        .checked_add(delta)
        .is_some_and(|total| within_debt_ceiling(total, accumulator, parameters.debt_ceiling));
    let violation = if parameters.is_frozen {
        Some("protocol_frozen")
    } else if delta != 0
        && !meets_debt_floor(normalized_debt, accumulator, parameters.minimum_debt_amount)
    {
        Some("debt_below_minimum")
    } else if amount != 0 && !within_ceiling {
        Some("debt_ceiling_exceeded")
    } else if prices.redemption_price.is_zero() {
        Some("redemption_price_zero")
    } else if !is_healthy(after, prices, parameters.minimum_collateralization_ratio) {
        Some("position_undercollateralized")
    } else {
        None
    };
    Ok(Outcome {
        after: Some(after),
        violation,
        burned: 0,
    })
}

/// A rate per millisecond compounded over 365 days, as a multiplier in fixed point.
/// `None` if the program's own compounding cannot represent it.
#[must_use]
pub fn annualized(rate_per_millisecond: u128) -> Option<u128> {
    const YEAR: u64 = 365 * 24 * 60 * 60 * 1_000;
    program("overflow", || {
        // Whole windows, then the rest, as repeated updates would compound it.
        let step = |anchor, elapsed| {
            compute_current_accumulated_rate(anchor, rate_per_millisecond, 0, elapsed)
        };
        let window = MAXIMUM_COMPOUNDING_WINDOW_MILLISECONDS;
        let year = (0..YEAR / window).fold(FIXED_POINT_ONE, |anchor, _| step(anchor, window));
        step(year, YEAR % window)
    })
    .ok()
}

/// One stored value drifting at a constant rate. A rising value is re-anchored whenever
/// the program's seven-day window runs out. A falling one is left to stop there.
struct Track {
    anchor: u128,
    rate: u128,
    anchored_at: u64,
    next_update: u64,
    is_price: bool,
}

impl Track {
    fn new(anchor: u128, rate: u128, anchored_at: u64, now: u64, is_price: bool) -> Self {
        Self {
            anchor,
            rate,
            anchored_at,
            next_update: anchored_at
                .saturating_add(MAXIMUM_COMPOUNDING_WINDOW_MILLISECONDS)
                .max(now),
            is_price,
        }
    }

    fn at(&self, time: u64) -> Result<U512, StablecoinApiError> {
        try_project_rate_wide(self.anchor, self.rate, self.anchored_at, time)
            .ok_or_else(projection_overflow)
    }

    fn update(&mut self) -> Result<(), StablecoinApiError> {
        if self.rate < FIXED_POINT_ONE {
            // From here on the program's own projection stands still.
            self.next_update = u64::MAX;
            return Ok(());
        }
        let value = self.at(self.next_update)?;
        self.anchor = if self.is_price {
            bound_redemption_price(value)
        } else {
            u128::try_from(value).map_err(|_| projection_overflow())?
        };
        self.anchored_at = self.next_update;
        self.next_update = self
            .next_update
            .saturating_add(MAXIMUM_COMPOUNDING_WINDOW_MILLISECONDS);
        Ok(())
    }
}

/// The future of the fee and the redemption price a position has to survive, if neither
/// rate changes.
///
/// The program stops both seven days after their last update. Up to that moment this is
/// the program's exact projection. What happens after it is up to others: anybody can
/// have the fee accrued, but the redemption price also needs a usable price feed. So
/// this takes whichever is worse for the borrower at every moment. A value that rises
/// keeps rising, with an update every seven days (starting now if the window has already
/// run out). A value that falls stops falling when its window ends.
pub struct Future {
    accumulator: Track,
    redemption_price: Track,
}

impl Future {
    #[must_use]
    pub fn new(engine: &Engine, now: u64) -> Self {
        Self {
            accumulator: Track::new(
                engine.fee.accumulated_rate_at_last_accrual,
                engine.parameters.stability_fee_per_millisecond,
                engine.fee.last_accrued_at,
                now,
                false,
            ),
            redemption_price: Track::new(
                engine.redemption.redemption_price_at_last_update,
                engine.redemption.redemption_rate_per_millisecond,
                engine.redemption.last_updated_at,
                now,
                true,
            ),
        }
    }

    fn next_update(&self) -> u64 {
        self.accumulator
            .next_update
            .min(self.redemption_price.next_update)
    }

    fn update(&mut self) -> Result<(), StablecoinApiError> {
        let time = self.next_update();
        for track in [&mut self.accumulator, &mut self.redemption_price] {
            if track.next_update == time {
                track.update()?;
            }
        }
        Ok(())
    }

    fn at(&self, time: u64) -> Result<Prices, StablecoinApiError> {
        Ok(Prices {
            accumulator: self.accumulator.at(time)?,
            redemption_price: self.redemption_price.at(time)?,
        })
    }

    /// The multipliers at `time`. Calls must not go back in time.
    ///
    /// # Errors
    /// `health_projection_overflow` if a value does not fit.
    pub fn advance_to(&mut self, time: u64) -> Result<Prices, StablecoinApiError> {
        while self.next_update() < time {
            self.update()?;
        }
        self.at(time)
    }
}

/// The first millisecond, counted from `now`, at which the program would find the
/// position below the minimum: healthy one millisecond earlier, unhealthy at it.
///
/// Zero if it is below already. `None` without debt, or if it stays healthy for
/// `within` milliseconds. Assumes both rates stay as they are, and the worse of moving
/// on and standing still after seven days, see [`Future`].
///
/// # Errors
/// `health_projection_overflow` if a value on the way does not fit.
pub fn time_to_minimum(
    engine: &Engine,
    holdings: Holdings,
    now: u64,
    within: u64,
) -> Result<Option<u64>, StablecoinApiError> {
    if holdings.normalized_debt == 0 {
        return Ok(None);
    }
    let minimum = engine.parameters.minimum_collateralization_ratio;
    let mut future = Future::new(engine, now);
    let end = now.saturating_add(within);
    if !is_healthy(holdings, future.at(now)?, minimum) {
        return Ok(Some(0));
    }
    let mut healthy_at = now;
    loop {
        // Between two updates (a falling value stopping counts as one) both values compound at a
        // constant rate, so their product moves one way only and the crossing can be found
        // by halving.
        let segment_end = future.next_update().min(end);
        if !is_healthy(holdings, future.at(segment_end)?, minimum) {
            let mut below_at = segment_end;
            while below_at - healthy_at > 1 {
                let middle = healthy_at + (below_at - healthy_at) / 2;
                if is_healthy(holdings, future.at(middle)?, minimum) {
                    healthy_at = middle;
                } else {
                    below_at = middle;
                }
            }
            return Ok(Some(below_at - now));
        }
        if segment_end == end {
            return Ok(None);
        }
        future.update()?;
        healthy_at = segment_end;
    }
}
