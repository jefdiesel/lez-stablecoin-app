//! Read-only answers for a borrower-facing client: protocol state, one position,
//! a preview of an operation and a projection. The arithmetic is in [`super::risk`];
//! this module reads the snapshot, names things and adds display text.
//!
//! Every number is a decimal string. A `…Text` or `…Percent` field is the same value
//! made short for display, never an input to another calculation.

use alloy_primitives::U512;
use lee_core::account::{AccountId, Actor};
use serde_json::{json, Value};
use stablecoin_core::{math::FIXED_POINT_ONE, Engine, Position, StablecoinState};
use token_core::TokenState;

use super::{
    actors::holding_balance,
    decode::{engine, liquidation},
    display::{
        decimal, decimal_up, duration, percent, percent_difference, percent_up, utc, yearly_percent,
    },
    parse_stablecoin_program_id,
    plan::{parse_account_id, parse_u128, parse_u64},
    position::{identity, validated_position},
    projection::clock_timestamp,
    quote::MarketPriceOracle,
    risk::{
        annualized, closing_step, deciding_states, div_ceil, lasting_maximum_mint,
        lasting_maximum_withdrawal, lasting_minimum_mint, lasting_payoff, maximum_mint,
        maximum_partial_repayment, outcome, payoff, prices, standing, time_to_minimum, ClosingStep,
        Future, Holdings, Maximum, Operation, Prices, MAXIMUM_ALLOWANCE_MILLISECONDS,
        MAXIMUM_HORIZON_MILLISECONDS,
    },
    ClosingStepRequest, OperationPreviewRequest, PositionOverviewRequest,
    PositionProjectionRequest, ProtocolStateRequest, StablecoinApiError, StablecoinResult,
    TokenHoldingsRequest,
};
use crate::{account::account_id_hex, pins::image_of, AccountRead};

/// Warn when the ratio is within 20 percentage points of the minimum.
pub const DEFAULT_WARNING_MARGIN: u128 = FIXED_POINT_ONE / 5;

/// A preview must still hold fifteen minutes from the [`present`]: a transaction can wait
/// that long for its block. Networks have paused for about ten.
pub const DEFAULT_ALLOWANCE_MILLISECONDS: u64 = 900_000;

/// An offered amount holds this many allowances from the [`present`]. It is offered at one
/// read, previewed and sent at later ones, and must pass the allowance from there. With
/// one allowance for both, a large amount would be refused a block after it was offered.
const OFFER_ALLOWANCES: u64 = 2;

/// How far ahead of the last block this device's clock counts. The chain's clock stands
/// still while the network pauses, and a transaction runs at the time of its block. A clock
/// that is wrong by years then costs a day of fee in every limit, and blocks nobody.
const MAXIMUM_DEVICE_LEAD_MILLISECONDS: u64 = 86_400_000;

/// Points of a projection, the first now and the last at the horizon.
const DEFAULT_SAMPLES: u64 = 13;
const MAXIMUM_SAMPLES: u64 = 121;

fn text(value: Option<impl ToString>) -> Value {
    value.map_or(Value::Null, |value| Value::String(value.to_string()))
}

fn optional<T>(
    value: Option<&Value>,
    default: T,
    parse: impl Fn(&Value) -> Result<T, StablecoinApiError>,
) -> Result<T, StablecoinApiError> {
    match value {
        None | Some(Value::Null) => Ok(default),
        Some(value) => parse(value),
    }
}

fn allowance(value: Option<&Value>) -> Result<u64, StablecoinApiError> {
    let value = optional(value, DEFAULT_ALLOWANCE_MILLISECONDS, parse_u64)?;
    if value > MAXIMUM_ALLOWANCE_MILLISECONDS {
        return Err(StablecoinApiError::new("invalid_allowance"));
    }
    Ok(value)
}

/// What time it is, for how long an amount has to hold: the last block's, or this device's
/// if that is later. A device that is behind, or doesn't say, changes nothing.
fn present(block: u64, device: Option<&Value>) -> Result<u64, StablecoinApiError> {
    let device = optional(device, block, parse_u64)?;
    Ok(device.clamp(
        block,
        block.saturating_add(MAXIMUM_DEVICE_LEAD_MILLISECONDS),
    ))
}

/// How long from the [`present`] an amount offered now still holds.
fn offer(allowance: u64) -> u64 {
    allowance.saturating_mul(OFFER_ALLOWANCES)
}

/// How long after it was offered an amount can still be sent: the rest is for its block.
const fn usable(lasting: u64) -> u64 {
    lasting - lasting / OFFER_ALLOWANCES
}

/// One position at one moment, with everything a risk display needs.
fn view(
    holdings: Holdings,
    prices: Prices,
    minimum: u128,
    warning_margin: u128,
) -> Result<Value, StablecoinApiError> {
    let standing = standing(holdings, prices, minimum)?;
    let floor = U512::from(minimum);
    let status = match standing.ratio {
        None if holdings.normalized_debt == 0 => "no_debt",
        _ if !standing.is_healthy => "below_minimum",
        Some(ratio) if ratio <= floor + U512::from(warning_margin) => "warning",
        _ => "healthy",
    };
    let rise = standing
        .price_at_minimum
        .filter(|_| !prices.redemption_price.is_zero())
        .and_then(|price| price.checked_mul(U512::from(FIXED_POINT_ONE)))
        .map(|price| price / prices.redemption_price);
    Ok(json!({
        "collateralAmount": holdings.collateral.to_string(),
        "normalizedDebtAmount": holdings.normalized_debt.to_string(),
        // What the ratio is computed from, and what clearing it costs in whole units.
        "debt": standing.owed.to_string(),
        "debtText": decimal_up(standing.owed),
        "debtAmount": standing.debt.to_string(),
        "ratio": text(standing.ratio),
        "ratioPercent": text(standing.ratio.map(percent)),
        "minimumRatio": minimum.to_string(),
        "minimumRatioPercent": percent_up(floor),
        // Percentage points between the ratio and the minimum.
        "marginPercent": text(standing.ratio.map(|ratio| percent_difference(ratio, floor))),
        "redemptionPrice": prices.redemption_price.to_string(),
        "redemptionPriceText": decimal_up(prices.redemption_price),
        "redemptionPriceAtMinimum": text(standing.price_at_minimum),
        "redemptionPriceAtMinimumText": text(standing.price_at_minimum.map(decimal)),
        // How far the redemption price can rise before the minimum is reached.
        "redemptionPriceRisePercent": text(
            rise.map(|rise| percent_difference(rise, U512::from(FIXED_POINT_ONE)))
        ),
        "isHealthy": standing.is_healthy,
        "status": status,
    }))
}

fn holdings(position: &Position) -> Holdings {
    Holdings {
        collateral: position.collateral_amount,
        normalized_debt: position.normalized_debt_amount,
    }
}

fn snapshot(now: u64) -> Value {
    json!({"timestamp": now.to_string(), "text": utc(now)})
}

/// Protocol state with yearly rates, the age of the price feed, and which borrower
/// actions the program rejects right now and why.
///
/// # Errors
/// If an account cannot be read or a stored rate cannot be projected.
pub fn protocol_state(request: ProtocolStateRequest) -> StablecoinResult {
    let program = parse_stablecoin_program_id(&request.stablecoin_program_id)?;
    let liquidation = liquidation(program, &request.engine)?;
    let engine = engine(program, &request.engine)?;
    let now = clock_timestamp(&request.clock)?;
    let parameters = &engine.parameters;
    let prices = prices(&engine, now)?;
    let oracle = MarketPriceOracle::bound(
        &request.market_price_oracle,
        parameters,
        request.twap_oracle_program_id.as_deref(),
    )?;
    let maximum_age = parameters.maximum_oracle_price_age_milliseconds;
    let mut feed = json!({
        "status": "unavailable",
        "marketPrice": null, "marketPriceText": null,
        "timestamp": null, "ageMilliseconds": null, "ageText": null,
        "maximumAgeMilliseconds": maximum_age.to_string(),
        "maximumAgeText": duration(maximum_age),
    });
    if let MarketPriceOracle::Opaque = oracle {
        // Another program's feed: it may work, but its layout is unknown here.
        feed["status"] = json!("unknown");
    }
    if let MarketPriceOracle::Price { price, timestamp } = oracle {
        let age = now.checked_sub(timestamp);
        feed["status"] = json!(match age {
            None => "future",
            Some(age) if age > maximum_age => "stale",
            Some(_) if price == 0 => "zero",
            Some(_) => "fresh",
        });
        feed["marketPrice"] = json!(price.to_string());
        feed["marketPriceText"] = json!(decimal(U512::from(price)));
        feed["timestamp"] = json!(timestamp.to_string());
        feed["ageMilliseconds"] = text(age);
        feed["ageText"] = text(age.map(duration));
    }
    let fee = annualized(parameters.stability_fee_per_millisecond);
    let rate = annualized(engine.redemption.redemption_rate_per_millisecond);
    let ceiling = U512::from(parameters.debt_ceiling);
    let total = U512::from(engine.fee.total_normalized_debt)
        .checked_mul(prices.accumulator)
        .map(|total| div_ceil(total, U512::from(FIXED_POINT_ONE)));
    let paused = |updated: u64| {
        now.saturating_sub(updated)
            >= stablecoin_core::math::MAXIMUM_COMPOUNDING_WINDOW_MILLISECONDS
    };
    let programs_known = [program, parameters.token_program_id]
        .into_iter()
        .all(|id| matches!(image_of(&account_id_hex(id), &request.images), Ok(Some(_))));
    // Changes whenever something a projection depends on does.
    let revision = [
        parameters.minimum_collateralization_ratio,
        parameters.stability_fee_per_millisecond,
        engine.fee.accumulated_rate_at_last_accrual,
        engine.redemption.redemption_rate_per_millisecond,
        engine.redemption.redemption_price_at_last_update,
        u128::from(engine.redemption.last_updated_at),
    ]
    .map(|value| value.to_string())
    .join("/");
    Ok(json!({
        "snapshot": snapshot(now),
        "programId": program.to_string(),
        "revision": revision,
        "isFrozen": parameters.is_frozen,
        "redemptionPrice": prices.redemption_price.to_string(),
        "redemptionPriceText": decimal_up(prices.redemption_price),
        "redemptionRatePerMillisecond":
            engine.redemption.redemption_rate_per_millisecond.to_string(),
        "redemptionRatePerYear": text(rate),
        "redemptionRatePerYearPercent": text(rate.map(yearly_percent)),
        "redemptionRateUpdatedAt": snapshot(engine.redemption.last_updated_at),
        "stabilityFeePerMillisecond": parameters.stability_fee_per_millisecond.to_string(),
        "stabilityFeePerYear": text(fee),
        "stabilityFeePerYearPercent": text(fee.map(yearly_percent)),
        "minimumRatio": parameters.minimum_collateralization_ratio.to_string(),
        "minimumRatioPercent":
            percent_up(U512::from(parameters.minimum_collateralization_ratio)),
        // Null: this stablecoin takes no liquidations, and never took one.
        "liquidation": liquidation.map(|found| json!({
            "accountId": found.account.to_string(),
            "programId": found.program.to_string(),
            "ratio": found.ratio.to_string(),
            "ratioPercent": percent_up(U512::from(found.ratio)),
        })),
        "minimumDebtAmount": parameters.minimum_debt_amount.to_string(),
        "debtCeiling": parameters.debt_ceiling.to_string(),
        "remainingUnderCeiling": text(total.map(|total| ceiling.saturating_sub(total))),
        // Seven days without an update stop the fee or the price until the next one.
        "isFeePaused": paused(engine.fee.last_accrued_at),
        "isRedemptionPricePaused": paused(engine.redemption.last_updated_at),
        "priceFeed": feed,
        "stablecoinDefinitionId": parameters.stablecoin_definition_id.to_string(),
        "collateralDefinitionId": parameters.collateral_definition_id.to_string(),
        "tokenProgramId": parameters.token_program_id.to_string(),
        // False: the node alone says which code a private transaction runs on this device.
        "programsKnown": programs_known,
        "clockProgramIdHex": crate::pins::clock_program(),
        "defaultWarningMargin": DEFAULT_WARNING_MARGIN.to_string(),
        "defaultWarningMarginPercent": percent(U512::from(DEFAULT_WARNING_MARGIN)),
        "actions": {
            "open": action(parameters.is_frozen.then_some("protocol_frozen")),
        },
    }))
}

fn action(reason: Option<&str>) -> Value {
    json!({"allowed": reason.is_none(), "reason": reason})
}

/// The exact maximum at `at`, one that passes at any time from there until `lasting` after the
/// `present`, and one that then still leaves `warning_margin` above the minimum: the first two put
/// the position at the minimum, and the fee takes it below soon after. `find` gives the largest
/// amount that passes from one time until another.
fn maximum(
    engine: &Engine,
    (at, present): (u64, u64),
    lasting: u64,
    warning_margin: u128,
    find: impl Fn(&Engine, u64, u64) -> Result<Maximum, StablecoinApiError>,
) -> Result<Value, StablecoinApiError> {
    let until = present.saturating_add(lasting);
    let exact = find(engine, at, at)?;
    let suggested = find(engine, at, until)?;
    let mut stricter = engine.clone();
    let minimum = &mut stricter.parameters.minimum_collateralization_ratio;
    *minimum = minimum.saturating_add(warning_margin);
    let with_margin = find(&stricter, at, until)?;
    Ok(json!({
        "exact": exact.amount.to_string(),
        "suggested": suggested.amount.to_string(),
        "withMargin": with_margin.amount.min(suggested.amount).to_string(),
        "marginPercent": percent(U512::from(warning_margin)),
        "limit": suggested.limit.code(),
        // Whether the fee alone takes a position at the limit below the minimum.
        "feeErodesLimit": engine.parameters.stability_fee_per_millisecond > FIXED_POINT_ONE,
        "allowanceMilliseconds": lasting.to_string(),
        "allowanceText": duration(lasting),
        "usableText": duration(usable(lasting)),
    }))
}

/// The limits of a mint: [`maximum`], and the least that leaves the minimum debt.
fn mint_limits(
    engine: &Engine,
    held: Holdings,
    (at, present): (u64, u64),
    lasting: u64,
    warning_margin: u128,
) -> Result<Value, StablecoinApiError> {
    let mut mint = maximum(
        engine,
        (at, present),
        lasting,
        warning_margin,
        |engine, at, until| {
            if at == until {
                maximum_mint(engine, held, at)
            } else {
                lasting_maximum_mint(engine, held, at, until)
            }
        },
    )?;
    mint["minimum"] = json!(lasting_minimum_mint(engine, held, at)?.to_string());
    Ok(mint)
}

/// One position: how it stands, the largest withdraw and mint, what a full repayment
/// costs, and which actions the program rejects and why.
///
/// # Errors
/// If there is no position, an account cannot be read, or the state overflows.
pub fn position_overview(request: PositionOverviewRequest) -> StablecoinResult {
    let program = parse_stablecoin_program_id(&request.stablecoin_program_id)?;
    let owner = parse_account_id(&request.owner_id)?;
    let position = validated_position(program, owner, &request.position)?;
    let engine = engine(program, &request.engine)?;
    let now = clock_timestamp(&request.clock)?;
    let allowance = allowance(request.allowance_milliseconds.as_ref())?;
    let margin = optional(
        request.warning_margin.as_ref(),
        DEFAULT_WARNING_MARGIN,
        parse_u128,
    )?;
    let present = present(now, request.device_time.as_ref())?;
    let lasting = offer(allowance);
    let held = holdings(&position);
    let parameters = &engine.parameters;

    let mut value = identity(program, owner);
    value["snapshot"] = snapshot(now);
    value["standing"] = view(
        held,
        prices(&engine, now)?,
        parameters.minimum_collateralization_ratio,
        margin,
    )?;
    let mint = mint_limits(&engine, held, (now, present), lasting, margin)?;
    let withdraw = maximum(
        &engine,
        (now, present),
        lasting,
        margin,
        |engine, at, until| lasting_maximum_withdrawal(engine, held, at, until),
    )?;
    let has_debt = held.normalized_debt != 0;
    let frozen = parameters.is_frozen.then_some("protocol_frozen");
    let nothing_to_mint = (mint["exact"] == "0").then(|| match mint["limit"].as_str() {
        Some("debt_ceiling") => "debt_ceiling_exceeded",
        Some("debt_floor") => "debt_below_minimum",
        Some("redemption_price_zero") => "redemption_price_zero",
        _ => "position_undercollateralized",
    });
    let nothing_to_withdraw = (withdraw["exact"] == "0").then_some(if held.collateral == 0 {
        "no_collateral"
    } else {
        "position_undercollateralized"
    });
    value["actions"] = json!({
        "deposit": action(None),
        "withdraw": action(frozen.filter(|_| has_debt).or(nothing_to_withdraw)),
        "mint": action(frozen.or(nothing_to_mint)),
        "repay": action((!has_debt).then_some("no_debt")),
        "close": action(None),
    });
    value["mint"] = mint;
    value["withdraw"] = withdraw;
    // The fee keeps accruing, so a full repayment authorizes the cost of a later time.
    // The program burns no more than the debt at inclusion.
    value["repay"] = json!({
        "full": text(payoff(&engine, held, now)?),
        "fullWithAllowance": text(lasting_payoff(&engine, held, now, present.saturating_add(lasting))?),
        "maximumPartial": text(maximum_partial_repayment(&engine, held, now)?),
        "allowanceMilliseconds": lasting.to_string(),
        "allowanceText": duration(lasting),
        "usableText": duration(usable(lasting)),
    });
    Ok(value)
}

struct Balance {
    amount: u128,
    needed: u128,
    error: &'static str,
}

fn token_balance(
    read: Option<&AccountRead>,
    id: Option<&str>,
    token: AccountId,
    definition: AccountId,
    error: &'static str,
) -> Result<Option<u128>, StablecoinApiError> {
    let (Some(read), Some(id)) = (read, id) else {
        return Ok(None);
    };
    let actor = Actor::new(parse_account_id(id)?, token);
    if read.state(actor)?.is_empty() {
        return Ok(Some(0));
    }
    holding_balance(read, actor, definition, error).map(Some)
}

/// Before and after one operation, at a stated moment, with the rule it would break.
///
/// `violation` is what the program would reject it for at the snapshot, or
/// `repayment_too_small`: the program accepts a repayment that burns stablecoins and
/// removes no debt, this does not.
///
/// `violationLater` is what it would be rejected for until the allowance after the later of
/// the last block's time and `deviceTime`, although it passes at the snapshot. Both null means it
/// can be submitted. Balances are checked when the request names the holding.
///
/// # Errors
/// For an unknown operation, a malformed amount, a missing position, or overflow.
pub fn operation_preview(request: OperationPreviewRequest) -> StablecoinResult {
    let program = parse_stablecoin_program_id(&request.stablecoin_program_id)?;
    let owner = parse_account_id(&request.owner_id)?;
    let engine = engine(program, &request.engine)?;
    let now = clock_timestamp(&request.clock)?;
    let present = present(now, request.device_time.as_ref())?;
    let allowance = allowance(request.allowance_milliseconds.as_ref())?;
    let margin = optional(
        request.warning_margin.as_ref(),
        DEFAULT_WARNING_MARGIN,
        parse_u128,
    )?;
    let collateral = optional(request.collateral_amount.as_ref(), 0, parse_u128)?;
    let stablecoin = optional(request.stablecoin_amount.as_ref(), 0, parse_u128)?;
    let opening = request.operation == "open";
    let (before, operation) = if opening {
        if !request
            .position
            .state(Actor::new(owner, program))?
            .is_empty()
        {
            return Err(StablecoinApiError::new("already_initialized"));
        }
        let mint = stablecoin;
        (Holdings::default(), Operation::Open { collateral, mint })
    } else {
        let held = holdings(&validated_position(program, owner, &request.position)?);
        let operation = match request.operation.as_str() {
            "deposit" => Operation::Deposit { amount: collateral },
            "withdraw" => Operation::Withdraw { amount: collateral },
            "mint" => Operation::Mint { amount: stablecoin },
            "repay" => Operation::Repay {
                maximum: stablecoin,
            },
            _ => return Err(StablecoinApiError::new("invalid_operation")),
        };
        (held, operation)
    };

    let result = outcome(&engine, before, operation, now)?;
    let too_small = |result: &super::risk::Outcome| {
        (result.burned != 0 && result.after == Some(before)).then_some("repayment_too_small")
    };
    let balance = balance_needed(&request, &engine, operation, result.burned)?;
    let short = balance
        .as_ref()
        .and_then(|balance| balance.needed.checked_sub(balance.amount))
        .filter(|short| *short != 0);
    let violation = result
        .violation
        .or_else(|| too_small(&result))
        .or_else(|| short.and(balance.as_ref().map(|balance| balance.error)));
    // At the end, where the fee or the redemption price stops before that, and if somebody
    // else starts one again that has stopped.
    let mut violation_later = None;
    for (state, moment) in deciding_states(&engine, now, present.saturating_add(allowance)) {
        if violation.is_some() || violation_later.is_some() {
            break;
        }
        let later = outcome(&state, before, operation, moment)?;
        // The fee can make a repayment cost more than the holding has by then.
        let unpaid = balance_needed(&request, &state, operation, later.burned)?
            .filter(|balance| balance.needed > balance.amount);
        violation_later = later
            .violation
            .or_else(|| too_small(&later))
            .or(unpaid.map(|balance| balance.error));
    }
    let minimum = engine.parameters.minimum_collateralization_ratio;
    let prices = prices(&engine, now)?;
    let after = result
        .after
        .map(|after| view(after, prices, minimum, margin))
        .transpose()?;
    let changes_nothing = match operation {
        Operation::Open { .. } => false,
        _ => result.after == Some(before) && result.burned == 0,
    };
    // Only an operation that lowers the ratio, or takes on debt, needs the warning.
    let lowers_ratio = matches!(
        operation,
        Operation::Open { .. } | Operation::Withdraw { .. } | Operation::Mint { .. }
    );
    let close_to_minimum = after
        .as_ref()
        .is_some_and(|after| after["status"] == "warning" || after["status"] == "below_minimum");
    // Opening asks two questions at once: how much may be minted against this much?
    let mint = if opening {
        let opened = Holdings {
            collateral,
            normalized_debt: 0,
        };
        mint_limits(&engine, opened, (now, present), offer(allowance), margin)?
    } else {
        Value::Null
    };
    let mut preview = json!({
        "mint": mint,
        "operation": request.operation,
        "snapshot": snapshot(now),
        "before": if opening { Value::Null } else { view(before, prices, minimum, margin)? },
        "after": after,
        "violation": violation,
        "violationLater": violation_later,
        "allowed": violation.is_none(),
        "changesNothing": changes_nothing,
        "burnedAmount": result.burned.to_string(),
        "clearsDebt": before.normalized_debt != 0
            && result.after.is_some_and(|after| after.normalized_debt == 0),
        "shortBy": text(short),
        "needsWarning": lowers_ratio && close_to_minimum,
        // A deposit or repayment that helps, and still leaves less than the margin.
        "staysClose": !lowers_ratio && close_to_minimum,
        "warningMarginPercent": percent(U512::from(margin)),
        "allowanceText": duration(allowance),
        "feePerMillisecond": engine.parameters.stability_fee_per_millisecond.to_string(),
    });
    preview["changed"] = json!(request
        .shown
        .as_ref()
        .is_some_and(|shown| differs(shown, &preview)));
    Ok(preview)
}

/// Whether a preview says something else than the one the user was `shown`. The ratio
/// moves with every millisecond of fee, so only a change of more than a ten thousandth
/// of it counts. Everything else must be the same.
fn differs(shown: &Value, now: &Value) -> bool {
    let text = |preview: &Value, path: &str| match preview.pointer(path) {
        None | Some(Value::Null) => String::new(),
        Some(Value::String(text)) => text.clone(),
        Some(other) => other.to_string(),
    };
    let same = [
        "/operation",
        "/before/collateralAmount",
        "/before/normalizedDebtAmount",
        "/after/collateralAmount",
        "/after/status",
        "/after/minimumRatio",
        "/allowed",
        "/violation",
        "/violationLater",
        "/clearsDebt",
        "/needsWarning",
        "/staysClose",
        "/warningMarginPercent",
        "/feePerMillisecond",
    ]
    .iter()
    .all(|path| text(shown, path) == text(now, path));
    let ratio = |preview| {
        let ratio = text(preview, "/after/ratio");
        (!ratio.is_empty()).then(|| U512::from_str_radix(&ratio, 10).unwrap_or(U512::MAX))
    };
    let same_ratio = match (ratio(shown), ratio(now)) {
        (None, None) => true,
        (Some(shown), Some(now)) => shown.abs_diff(now) <= now / U512::from(10_000_u32),
        _ => false,
    };
    !(same && same_ratio)
}

fn balance_needed(
    request: &OperationPreviewRequest,
    engine: &Engine,
    operation: Operation,
    burned: u128,
) -> Result<Option<Balance>, StablecoinApiError> {
    let parameters = &engine.parameters;
    let token = parameters.token_program_id;
    Ok(match operation {
        Operation::Open {
            collateral: needed, ..
        }
        | Operation::Deposit { amount: needed } => token_balance(
            request.user_collateral_holding.as_ref(),
            request.user_collateral_holding_id.as_deref(),
            token,
            parameters.collateral_definition_id,
            "invalid_user_collateral_holding",
        )?
        .map(|amount| Balance {
            amount,
            needed,
            error: "insufficient_collateral_balance",
        }),
        Operation::Repay { .. } => token_balance(
            request.user_stablecoin_holding.as_ref(),
            request.user_stablecoin_holding_id.as_deref(),
            token,
            parameters.stablecoin_definition_id,
            "invalid_user_stablecoin_holding",
        )?
        .map(|amount| Balance {
            amount,
            needed: burned,
            error: "insufficient_stablecoin_balance",
        }),
        Operation::Withdraw { .. } | Operation::Mint { .. } => None,
    })
}

/// The ratio over a horizon if the fee and the redemption rate stay as they are, and
/// the time until it reaches the minimum.
///
/// # Errors
/// For a horizon of zero or above ten years, a sample count outside 2 to 121, a
/// missing position, or overflow.
pub fn position_projection(request: PositionProjectionRequest) -> StablecoinResult {
    let program = parse_stablecoin_program_id(&request.stablecoin_program_id)?;
    let owner = parse_account_id(&request.owner_id)?;
    let held = holdings(&validated_position(program, owner, &request.position)?);
    let engine = engine(program, &request.engine)?;
    let now = clock_timestamp(&request.clock)?;
    let horizon = parse_u64(&request.horizon_milliseconds)?;
    if horizon == 0 || horizon > MAXIMUM_HORIZON_MILLISECONDS {
        return Err(StablecoinApiError::new("invalid_horizon"));
    }
    let samples = optional(request.samples.as_ref(), DEFAULT_SAMPLES, parse_u64)?;
    if !(2..=MAXIMUM_SAMPLES).contains(&samples) {
        return Err(StablecoinApiError::new("invalid_horizon"));
    }
    let minimum = engine.parameters.minimum_collateralization_ratio;
    let margin = optional(
        request.warning_margin.as_ref(),
        DEFAULT_WARNING_MARGIN,
        parse_u128,
    )?;
    let mut future = Future::new(&engine, now);
    let mut points = Vec::new();
    let mut end = Value::Null;
    for index in 0..samples {
        // Ten years times 120 fits u64 with room to spare.
        let elapsed = horizon * index / (samples - 1);
        let prices = future.advance_to(now.saturating_add(elapsed))?;
        let point = standing(held, prices, minimum)?;
        points.push(json!({
            "elapsedMilliseconds": elapsed.to_string(),
            "ratio": text(point.ratio),
            "ratioPercent": text(point.ratio.map(percent)),
            "isHealthy": point.is_healthy,
        }));
        if index == samples - 1 {
            end = view(held, prices, minimum, margin)?;
        }
    }
    let reached = time_to_minimum(&engine, held, now, MAXIMUM_HORIZON_MILLISECONDS)?;
    Ok(json!({
        "snapshot": snapshot(now),
        "horizonMilliseconds": horizon.to_string(),
        "horizonText": duration(horizon),
        "points": points,
        "end": end,
        "endsAt": snapshot(now.saturating_add(horizon)),
        "timeToMinimumMilliseconds": text(reached),
        "timeToMinimumText": text(reached.map(duration)),
        "minimumReachedAt": reached.map(|elapsed| snapshot(now.saturating_add(elapsed))),
        "reachesMinimumWithinHorizon": reached.is_some_and(|elapsed| elapsed <= horizon),
        "searchedMilliseconds": MAXIMUM_HORIZON_MILLISECONDS.to_string(),
        "searchedText": duration(MAXIMUM_HORIZON_MILLISECONDS),
        "assumption": "rates_constant_worse_of_updated_or_stopped",
    }))
}

/// The next transaction of "repay in full and close": `repay`, `withdraw` or `close`,
/// with its amount.
///
/// `isExpected` is false when this isn't the step the caller expects, or when clearing
/// the debt already costs more than the `maximumBurn` the user agreed to. Somebody else
/// changed the position then, and nothing may be sent for it. A repayment never
/// authorizes more than `maximumBurn`.
///
/// # Errors
/// If there is no position, an account cannot be read, or the cost overflows.
pub fn next_closing_step(request: ClosingStepRequest) -> StablecoinResult {
    let program = parse_stablecoin_program_id(&request.stablecoin_program_id)?;
    let owner = parse_account_id(&request.owner_id)?;
    let held = holdings(&validated_position(program, owner, &request.position)?);
    let engine = engine(program, &request.engine)?;
    let now = clock_timestamp(&request.clock)?;
    let present = present(now, request.device_time.as_ref())?;
    let allowance = allowance(request.allowance_milliseconds.as_ref())?;
    let agreed = optional(request.maximum_burn.as_ref(), u128::MAX, parse_u128)?;
    let (step, amount, affordable) = match closing_step(
        &engine,
        held,
        now,
        (present - now).saturating_add(offer(allowance)),
    )? {
        ClosingStep::Repay { maximum } => {
            let cost = payoff(&engine, held, now)?;
            (
                "repay",
                maximum.min(agreed),
                cost.is_some_and(|cost| cost <= agreed),
            )
        }
        ClosingStep::Withdraw { amount } => ("withdraw", amount, true),
        ClosingStep::Close => ("close", 0, true),
    };
    let expected = request
        .expected_step
        .as_deref()
        .is_none_or(|expected| expected == step);
    Ok(json!({
        "step": step,
        "amount": amount.to_string(),
        "isExpected": expected && affordable,
    }))
}

/// Which of the accounts hold the protocol's collateral or its stablecoin, and how much.
/// Accounts without one of the two are left out. `unreadAccounts` names those that could not
/// be read, which may hold one.
///
/// # Errors
/// If the engine could not be read, or an account ID is malformed.
pub fn token_holdings(request: TokenHoldingsRequest) -> StablecoinResult {
    let program = parse_stablecoin_program_id(&request.stablecoin_program_id)?;
    let parameters = engine(program, &request.engine)?.parameters;
    let mut collateral = Vec::new();
    let mut stablecoin = Vec::new();
    let mut unread = Vec::new();
    for read in &request.accounts {
        let account = parse_account_id(&read.id)?;
        let Ok(bytes) = read.state(Actor::new(account, parameters.token_program_id)) else {
            unread.push(account.to_string());
            continue;
        };
        let Ok(TokenState::Holding(holding)) = borsh::from_slice(&bytes) else {
            continue;
        };
        let list = if holding.definition_id == parameters.collateral_definition_id {
            &mut collateral
        } else if holding.definition_id == parameters.stablecoin_definition_id {
            &mut stablecoin
        } else {
            continue;
        };
        list.push(
            json!({"accountId": account.to_string(), "balance": holding.balance.to_string()}),
        );
    }
    Ok(json!({"collateral": collateral, "stablecoin": stablecoin, "unreadAccounts": unread}))
}

/// Whether an account's state at the stablecoin program is a position, for finding
/// a wallet's positions among its accounts.
///
/// # Errors
/// If the account could not be read.
pub fn holds_position(request: super::DecodePositionRequest) -> StablecoinResult {
    let program = parse_stablecoin_program_id(&request.stablecoin_program_id)?;
    let owner = parse_account_id(&request.owner_id)?;
    let bytes = request.position.state(Actor::new(owner, program))?;
    Ok(json!({"holdsPosition": matches!(
        borsh::from_slice(&bytes),
        Ok(StablecoinState::Position(_))
    )}))
}
