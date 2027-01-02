use lee_core::account::{AccountId, Actor};
use serde_json::{json, Value};
use stablecoin_core::{
    compute_engine_pda, Engine, ProtocolParameters, RedemptionPriceState, StabilityFeeAccumulator,
    StablecoinState,
};

use super::{
    parse_stablecoin_program_id, DecodeProtocolParametersRequest,
    DecodeRedemptionPriceStateRequest, DecodeStabilityFeeAccumulatorRequest, StablecoinApiError,
    StablecoinResult,
};
use crate::{account::account_id_hex, pins::check_token_program, AccountRead};

/// The engine of `program`, with a token program that may belong to it.
pub(super) fn engine(program: AccountId, read: &AccountRead) -> Result<Engine, StablecoinApiError> {
    let engine = read_engine(program, read)?;
    check_token_program(program, engine.parameters.token_program_id)?;
    Ok(engine)
}

fn read_engine(program: AccountId, read: &AccountRead) -> Result<Engine, StablecoinApiError> {
    let bytes = read.state(Actor::new(compute_engine_pda(program), program))?;
    if bytes.is_empty() {
        return Err(StablecoinApiError::new("not_initialized"));
    }
    if let Some((_, rest)) = split_liquidation(&bytes) {
        return borsh::from_slice(rest).map_err(|_| StablecoinApiError::new("invalid_engine_data"));
    }
    match borsh::from_slice(&bytes) {
        Ok(StablecoinState::Engine(engine)) => Ok(engine),
        _ => Err(StablecoinApiError::new("invalid_engine_data")),
    }
}

/// Who may liquidate, and under which ratio. Set once, and never changed after that.
pub(super) struct Liquidation {
    pub account: AccountId,
    pub program: AccountId,
    pub ratio: u128,
}

/// The engine of a program that has liquidation is stored under a tag of its own, with this
/// before it. The program this repository builds has none, so its types don't know that tag:
/// see RFP-014's `LiquidatableEngine`.
fn split_liquidation(bytes: &[u8]) -> Option<(Liquidation, &[u8])> {
    const LIQUIDATABLE_ENGINE_TAG: u8 = 2;
    let (tag, rest) = bytes.split_first()?;
    let (account, rest) = rest.split_first_chunk::<32>()?;
    let (program, rest) = rest.split_first_chunk::<32>()?;
    let (ratio, rest) = rest.split_first_chunk::<16>()?;
    (*tag == LIQUIDATABLE_ENGINE_TAG).then(|| {
        (
            Liquidation {
                account: AccountId::new(*account),
                program: AccountId::new(*program),
                ratio: u128::from_le_bytes(*ratio),
            },
            rest,
        )
    })
}

/// Of an engine that [`engine`] can read. `None`: it takes no liquidations, and never took one.
pub(super) fn liquidation(
    program: AccountId,
    read: &AccountRead,
) -> Result<Option<Liquidation>, StablecoinApiError> {
    let bytes = read.state(Actor::new(compute_engine_pda(program), program))?;
    Ok(split_liquidation(&bytes).map(|(found, _)| found))
}

pub fn decode_protocol_parameters(request: DecodeProtocolParametersRequest) -> StablecoinResult {
    let program = parse_stablecoin_program_id(&request.stablecoin_program_id)?;
    Ok(parameters_value(
        compute_engine_pda(program),
        &engine(program, &request.engine)?.parameters,
    ))
}

pub fn decode_stability_fee_accumulator(
    request: DecodeStabilityFeeAccumulatorRequest,
) -> StablecoinResult {
    let program = parse_stablecoin_program_id(&request.stablecoin_program_id)?;
    Ok(stability_fee_accumulator_value(
        compute_engine_pda(program),
        &engine(program, &request.engine)?.fee,
    ))
}

pub fn decode_redemption_price_state(
    request: DecodeRedemptionPriceStateRequest,
) -> StablecoinResult {
    let program = parse_stablecoin_program_id(&request.stablecoin_program_id)?;
    Ok(redemption_price_state_value(
        compute_engine_pda(program),
        &engine(program, &request.engine)?.redemption,
    ))
}
fn parameters_value(
    account_id: lee_core::account::AccountId,
    parameters: &ProtocolParameters,
) -> Value {
    json!({
        "accountId": account_id.to_string(),
        "accountIdHex": account_id_hex(account_id),
        "minimumDebtAmount": parameters.minimum_debt_amount.to_string(),
        "debtCeiling": parameters.debt_ceiling.to_string(),
        "tokenProgramId": parameters.token_program_id.to_string(),
        "tokenProgramIdHex": account_id_hex(parameters.token_program_id),
        "adminId": parameters.admin_account_id.to_string(),
        "adminIdHex": account_id_hex(parameters.admin_account_id),
        "freezeAuthorityId": parameters.freeze_authority_account_id.to_string(),
        "freezeAuthorityIdHex": account_id_hex(parameters.freeze_authority_account_id),
        "stablecoinDefinitionId": parameters.stablecoin_definition_id.to_string(),
        "stablecoinDefinitionIdHex": account_id_hex(parameters.stablecoin_definition_id),
        "collateralDefinitionId": parameters.collateral_definition_id.to_string(),
        "collateralDefinitionIdHex": account_id_hex(parameters.collateral_definition_id),
        "marketPriceOracleId": parameters.market_price_oracle_id.to_string(),
        "marketPriceOracleIdHex": account_id_hex(parameters.market_price_oracle_id),
        "marketPriceOracleProgramId": parameters.market_price_oracle_program_id.to_string(),
        "marketPriceOracleProgramIdHex": account_id_hex(parameters.market_price_oracle_program_id),
        "stabilityFeePerMillisecond": parameters.stability_fee_per_millisecond.to_string(),
        "controllerProportionalGain": parameters.controller_proportional_gain.to_string(),
        "controllerIntegralGain": parameters.controller_integral_gain.to_string(),
        "minimumCollateralizationRatio": parameters.minimum_collateralization_ratio.to_string(),
        "minimumMillisecondsBetweenRateUpdates":
            parameters.minimum_milliseconds_between_rate_updates.to_string(),
        "maximumOraclePriceAgeMilliseconds":
            parameters.maximum_oracle_price_age_milliseconds.to_string(),
        "isFrozen": parameters.is_frozen,
    })
}

fn stability_fee_accumulator_value(
    account_id: lee_core::account::AccountId,
    accumulator: &StabilityFeeAccumulator,
) -> Value {
    json!({
        "accountId": account_id.to_string(),
        "accountIdHex": account_id_hex(account_id),
        "totalNormalizedDebtAmount": accumulator.total_normalized_debt.to_string(),
        "accumulatedRateAtLastAccrual":
            accumulator.accumulated_rate_at_last_accrual.to_string(),
        "lastAccruedAt": accumulator.last_accrued_at.to_string(),
    })
}

fn redemption_price_state_value(
    account_id: lee_core::account::AccountId,
    state: &RedemptionPriceState,
) -> Value {
    json!({
        "accountId": account_id.to_string(),
        "accountIdHex": account_id_hex(account_id),
        "redemptionPriceAtLastUpdate": state.redemption_price_at_last_update.to_string(),
        "redemptionRatePerMillisecond": state.redemption_rate_per_millisecond.to_string(),
        "controllerIntegralTerm": state.controller_integral_term.to_string(),
        "lastUpdatedAt": state.last_updated_at.to_string(),
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::api::test_support::{engine as some_engine, id, read, PROGRAM};

    fn stored(bytes: Vec<u8>) -> AccountRead {
        read(Actor::new(compute_engine_pda(PROGRAM), PROGRAM), bytes)
    }

    #[test]
    fn an_engine_with_liquidation_is_read_with_its_settings() {
        let plain = StablecoinState::Engine(some_engine()).encode();
        let mut bytes = vec![2];
        bytes.extend([31; 32]);
        bytes.extend([32; 32]);
        bytes.extend(33_u128.to_le_bytes());
        bytes.extend(&plain[1..]);
        let account = stored(bytes.clone());
        assert_eq!(engine(PROGRAM, &account).unwrap(), some_engine());
        let found = liquidation(PROGRAM, &account).unwrap().unwrap();
        assert_eq!(
            (found.account, found.program, found.ratio),
            (id(31), id(32), 33)
        );
        // Without liquidation nothing of the kind is claimed.
        assert!(liquidation(PROGRAM, &stored(plain.clone()))
            .unwrap()
            .is_none());
        // Cut short, or with something after it, it isn't read at all.
        let longer = [bytes.as_slice(), &[0]].concat();
        for wrong in [
            &bytes[..bytes.len() - 1],
            &bytes[..40],
            &longer[..],
            &[2],
            &[3],
        ] {
            assert!(engine(PROGRAM, &stored(wrong.to_vec())).is_err());
        }
    }
}
