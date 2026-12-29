//! Fixed-point values as short decimal text, so that no client has to do arithmetic
//! on them. Text is for showing only; every response carries the exact value too.

use alloy_primitives::U512;
use stablecoin_core::math::FIXED_POINT_ONE;

use super::risk::div_ceil;

/// Hundredths of a percent in 1.0.
const BASIS: u32 = 10_000;

fn hundredths(value: U512) -> String {
    let hundred = U512::from(100u8);
    let rest: u8 = (value % hundred).try_into().unwrap_or(0);
    format!("{}.{rest:02}", value / hundred)
}

/// `1.5` in fixed point as `"150.00"`, rounded down.
pub(super) fn percent(value: U512) -> String {
    value
        .checked_mul(U512::from(BASIS))
        .map_or_else(String::new, |scaled| {
            hundredths(scaled / U512::from(FIXED_POINT_ONE))
        })
}

/// Like [`percent`], rounded up: for a minimum, which must not look lower than it is.
pub(super) fn percent_up(value: U512) -> String {
    let one = U512::from(FIXED_POINT_ONE);
    value
        .checked_mul(U512::from(BASIS))
        .map_or_else(String::new, |scaled| hundredths(div_ceil(scaled, one)))
}

/// `value - reference` as a percentage with its sign, rounded toward minus infinity,
/// so a margin is never shown larger than it is.
pub(super) fn percent_difference(value: U512, reference: U512) -> String {
    if value >= reference {
        return percent(value - reference);
    }
    let one = U512::from(FIXED_POINT_ONE);
    (reference - value)
        .checked_mul(U512::from(BASIS))
        .map_or_else(String::new, |scaled| {
            format!("-{}", hundredths((scaled + one - U512::ONE) / one))
        })
}

/// A yearly multiplier as a signed yearly percentage, rounded toward plus infinity: a
/// fee or a rate that rises costs the borrower, so neither looks lower. A change too small to show
/// reads `<0.01`, not zero.
pub(super) fn yearly_percent(multiplier: u128) -> String {
    let one = U512::from(FIXED_POINT_ONE);
    let change = U512::from(multiplier.abs_diff(FIXED_POINT_ONE));
    let sign = if multiplier < FIXED_POINT_ONE {
        "-"
    } else {
        ""
    };
    let exact = change * U512::from(BASIS);
    if exact < one && !change.is_zero() {
        return format!("{sign}<0.01");
    }
    let scaled = if sign.is_empty() {
        div_ceil(exact, one)
    } else {
        exact / one
    };
    format!("{sign}{}", hundredths(scaled))
}

/// Decimals of a fixed-point value, and how many of them are shown.
const DIGITS: usize = 27;
const SHOWN: usize = 6;

/// Like [`decimal`], rounded up: for a debt or a price that the borrower owes at.
pub(super) fn decimal_up(value: U512) -> String {
    let fraction = value % U512::from(FIXED_POINT_ONE);
    let leading = if value == fraction {
        DIGITS.saturating_sub(fraction.to_string().len())
    } else {
        0
    };
    let dropped = DIGITS.saturating_sub(leading + SHOWN);
    let step = (0..dropped).fold(U512::ONE, |step, _| step * U512::from(10u8));
    decimal(div_ceil(value, step).saturating_mul(step))
}

/// A fixed-point value as a decimal with at least six significant digits after
/// leading zeros, rounded down, without trailing zeros.
pub(super) fn decimal(value: U512) -> String {
    let one = U512::from(FIXED_POINT_ONE);
    let whole = value / one;
    let fraction = format!("{:0>DIGITS$}", (value % one).to_string());
    let leading = if whole.is_zero() {
        fraction.len() - fraction.trim_start_matches('0').len()
    } else {
        0
    };
    let kept = fraction[..DIGITS.min(leading + SHOWN)].trim_end_matches('0');
    if kept.is_empty() {
        whole.to_string()
    } else {
        format!("{whole}.{kept}")
    }
}

/// A duration in the largest unit that keeps it readable, rounded down.
pub(super) fn duration(milliseconds: u64) -> String {
    const UNITS: [(u64, &str); 5] = [
        (365 * 86_400, "year"),
        (86_400, "day"),
        (3_600, "hour"),
        (60, "minute"),
        (1, "second"),
    ];
    let seconds = milliseconds / 1_000;
    // Two of a unit before switching to it: "18 months" is clearer than "1 year".
    let (size, unit) = UNITS
        .into_iter()
        .find(|(size, _)| seconds >= size * 2)
        .unwrap_or((1, "second"));
    let count = seconds / size;
    match (milliseconds, count) {
        (0, _) => "0 seconds".into(),
        (_, 0) => "under a second".into(),
        (_, 1) => format!("1 {unit}"),
        _ => format!("{count} {unit}s"),
    }
}

/// `2026-12-27 18:33 UTC`.
pub(super) fn utc(milliseconds: u64) -> String {
    let minutes = milliseconds / 60_000;
    let (days, minute_of_day) = (minutes / 1_440, minutes % 1_440);
    // Days to a calendar date, counting years from March (Howard Hinnant's method).
    let shifted = days + 719_468;
    let era = shifted / 146_097;
    let day_of_era = shifted % 146_097;
    let year_of_era =
        (day_of_era - day_of_era / 1_460 + day_of_era / 36_524 - day_of_era / 146_096) / 365;
    let day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    let from_march = (5 * day_of_year + 2) / 153;
    let day = day_of_year - (153 * from_march + 2) / 5 + 1;
    let month = if from_march < 10 {
        from_march + 3
    } else {
        from_march - 9
    };
    let year = year_of_era + era * 400 + u64::from(month <= 2);
    format!(
        "{year:04}-{month:02}-{day:02} {:02}:{:02} UTC",
        minute_of_day / 60,
        minute_of_day % 60
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fp(numerator: u128, denominator: u128) -> U512 {
        U512::from(FIXED_POINT_ONE) * U512::from(numerator) / U512::from(denominator)
    }

    #[test]
    fn percentages_never_round_in_the_borrowers_favour() {
        assert_eq!(percent(fp(3, 2)), "150.00");
        assert_eq!(percent(fp(149_999, 100_000)), "149.99");
        assert_eq!(percent_difference(fp(3, 2), fp(3, 2)), "0.00");
        assert_eq!(percent_difference(fp(3, 2) - U512::ONE, fp(3, 2)), "-0.01");
        assert_eq!(percent_up(fp(3, 2)), "150.00");
        assert_eq!(percent_up(fp(3, 2) + U512::ONE), "150.01");
        assert_eq!(percent_difference(fp(17, 10), fp(3, 2)), "20.00");
    }

    #[test]
    fn yearly_change_keeps_its_sign_and_does_not_hide_a_small_one() {
        assert_eq!(yearly_percent(FIXED_POINT_ONE), "0.00");
        assert_eq!(yearly_percent(FIXED_POINT_ONE + 1), "<0.01");
        assert_eq!(yearly_percent(FIXED_POINT_ONE - 1), "-<0.01");
        assert_eq!(yearly_percent(FIXED_POINT_ONE / 100 * 105), "5.00");
        assert_eq!(yearly_percent(FIXED_POINT_ONE / 100 * 98), "-2.00");
        // 4.841% is not shown as 4.84, nor -4.849% as -4.85.
        assert_eq!(yearly_percent(FIXED_POINT_ONE / 100_000 * 104_841), "4.85");
        assert_eq!(yearly_percent(FIXED_POINT_ONE / 100_000 * 95_151), "-4.84");
    }

    #[test]
    fn decimals_keep_small_prices_visible() {
        assert_eq!(decimal(U512::ZERO), "0");
        assert_eq!(decimal(fp(1, 1)), "1");
        assert_eq!(decimal(fp(5, 4)), "1.25");
        assert_eq!(decimal(fp(4, 3)), "1.333333");
        assert_eq!(decimal(U512::ONE), "0.000000000000000000000000001");
        assert_eq!(decimal(fp(1, 3_000)), "0.000333333");
    }

    #[test]
    fn what_is_owed_rounds_up_in_its_last_shown_digit() {
        assert_eq!(decimal_up(U512::ZERO), "0");
        assert_eq!(decimal_up(fp(5_000, 1)), "5000");
        assert_eq!(decimal_up(fp(5_000, 1) + U512::ONE), "5000.000001");
        assert_eq!(decimal_up(fp(4, 3)), "1.333334");
        assert_eq!(decimal_up(fp(1, 3_000)), "0.000333334");
        assert_eq!(decimal_up(U512::ONE), "0.000000000000000000000000001");
        // Rounding up may carry into the whole part.
        assert_eq!(decimal_up(fp(2, 1) - U512::ONE), "2");
        assert_eq!(decimal_up(fp(1, 1) - U512::ONE), "1");
    }

    #[test]
    fn durations_and_dates_read_naturally() {
        assert_eq!(duration(0), "0 seconds");
        assert_eq!(duration(999), "under a second");
        assert_eq!(duration(1_000), "1 second");
        assert_eq!(duration(119_999), "119 seconds");
        assert_eq!(duration(120_000), "2 minutes");
        assert_eq!(duration(36 * 3_600_000), "36 hours");
        assert_eq!(duration(48 * 3_600_000), "2 days");
        assert_eq!(duration(u64::MAX), "584942417 years");
        assert_eq!(utc(0), "1970-01-01 00:00 UTC");
        assert_eq!(utc(951_782_400_000), "2000-02-29 00:00 UTC");
        assert_eq!(utc(1_798_396_380_000), "2026-12-27 18:33 UTC");
    }
}
