//! What the private way to a position needs besides the position's own messages: what accounts
//! hold, plans that move tokens to and from the position's owner, and the deployed programs
//! themselves, which a private transaction runs on this device.

use lee_core::{
    account::{AccountId, Actor},
    native_token::{self, NATIVE_TOKEN_PROGRAM_ID},
    program::{ProgramHeader, ProgramId},
};
use program_loader_core::{LoaderActorState, ProgramSegment, MAX_PROGRAM_SEGMENTS};
use risc0_binfmt::ProgramBinary;
use risc0_zkos_v1compat::V1COMPAT_ELF;
use serde_json::{json, Value};
use stablecoin_core::ProtocolParameters;
use token_core::{TokenHolding, TokenState};

use super::{
    actors::{holding_balance, Plan},
    decode::engine,
    parse_stablecoin_program_id,
    plan::{parse_account_id, parse_u128},
    request::Asset,
    AccountFundsRequest, HoldingPlanRequest, StablecoinApiError, StablecoinResult,
    TransferPlanRequest,
};
use crate::AccountRead;

impl Asset {
    /// The token's program and definition; the native token has no definition.
    const fn token(self, parameters: &ProtocolParameters) -> Option<(AccountId, AccountId)> {
        match self {
            Self::Native => None,
            Self::Collateral => Some((
                parameters.token_program_id,
                parameters.collateral_definition_id,
            )),
            Self::Stablecoin => Some((
                parameters.token_program_id,
                parameters.stablecoin_definition_id,
            )),
        }
    }
}

fn native_balance(read: &AccountRead, account: AccountId) -> Result<u128, StablecoinApiError> {
    native_token::decode_balance(&read.state(Actor::native_balance(account))?)
        .map_err(|_| StablecoinApiError::new("account_read_failed"))
}

/// For each account that could be read: its id, native balance, and collateral and stablecoin
/// balances, null where it has no such holding. `canHold` says that it has no token state yet, so
/// a holding can still be made on it. The others are named in `unreadAccounts`.
///
/// # Errors
/// If the protocol can't be read.
pub fn account_funds(request: AccountFundsRequest) -> StablecoinResult {
    let program = parse_stablecoin_program_id(&request.stablecoin_program_id)?;
    let parameters = engine(program, &request.engine)?.parameters;
    let (mut accounts, mut unread) = (Vec::new(), Vec::new());
    for read in &request.accounts {
        let id = parse_account_id(&read.id)?;
        let token = Actor::new(id, parameters.token_program_id);
        let (Ok(native), Ok(bytes)) = (native_balance(read, id), read.state(token)) else {
            unread.push(id.to_string());
            continue;
        };
        let holds = |definition: AccountId| match borsh::from_slice(&bytes) {
            Ok(TokenState::Holding(TokenHolding {
                definition_id,
                balance,
            })) if definition_id == definition => Value::String(balance.to_string()),
            _ => Value::Null,
        };
        accounts.push(json!({
            "accountId": id.to_string(),
            "native": native.to_string(),
            "collateral": holds(parameters.collateral_definition_id),
            "stablecoin": holds(parameters.stablecoin_definition_id),
            "canHold": bytes.is_empty(),
        }));
    }
    Ok(json!({"accounts": accounts, "unreadAccounts": unread}))
}

/// The plan for an empty holding of the collateral or the stablecoin.
///
/// # Errors
/// `holding_exists` if the account already has token state, of this token or another.
pub fn holding_plan(request: HoldingPlanRequest) -> StablecoinResult {
    let program = parse_stablecoin_program_id(&request.stablecoin_program_id)?;
    let parameters = engine(program, &request.engine)?.parameters;
    let (token, definition) = request
        .asset
        .token(&parameters)
        .ok_or_else(|| StablecoinApiError::new("bad_request"))?;
    let holding = Actor::new(parse_account_id(&request.account.id)?, token);
    if !request.account.state(holding)?.is_empty() {
        return Err(StablecoinApiError::new("holding_exists"));
    }
    let mut plan = Plan::new(holding.account_id, token, true);
    plan.add(Actor::new(definition, token), false);
    plan.encoded(&token_core::Message::InitializeHolding { definition })
}

/// The plan for a transfer.
///
/// # Errors
/// If the sender holds less, or the recipient can't take it.
pub fn transfer_plan(request: TransferPlanRequest) -> StablecoinResult {
    let program = parse_stablecoin_program_id(&request.stablecoin_program_id)?;
    let parameters = engine(program, &request.engine)?.parameters;
    let from = parse_account_id(&request.from.id)?;
    let to = parse_account_id(&request.to.id)?;
    let amount = parse_u128(&request.amount)?;
    if amount == 0 || from == to {
        return Err(StablecoinApiError::new("bad_request"));
    }
    let Some((token, definition)) = request.asset.token(&parameters) else {
        if native_balance(&request.from, from)? < amount {
            return Err(StablecoinApiError::new("insufficient_native_balance"));
        }
        native_balance(&request.to, to)?;
        let mut plan = Plan::new(from, NATIVE_TOKEN_PROGRAM_ID, true);
        plan.add(Actor::native_balance(to), false);
        return plan.encoded(&native_token::Message::Transfer { to, amount });
    };
    let (invalid, short) = if request.asset == Asset::Collateral {
        (
            "invalid_user_collateral_holding",
            "insufficient_collateral_balance",
        )
    } else {
        (
            "invalid_user_stablecoin_holding",
            "insufficient_stablecoin_balance",
        )
    };
    if holding_balance(&request.from, Actor::new(from, token), definition, invalid)? < amount {
        return Err(StablecoinApiError::new(short));
    }
    holding_balance(&request.to, Actor::new(to, token), definition, invalid)?;
    let mut plan = Plan::new(from, token, true);
    plan.add(Actor::new(to, token), false);
    plan.encoded(&token_core::Message::Transfer { to, amount })
}

/// The program deployed at `program`, as the wallet takes it: `{imageIdHex, elf}` in hex. `state`
/// reads the loader's state of an account. What it returns is put together again and must have the
/// image ID its header names, so that a damaged or invented program is never run.
///
/// # Errors
/// `program_header_unavailable`, or `program_binary_mismatch` if the parts don't make that program.
pub fn deployed_program(
    program: AccountId,
    mut state: impl FnMut(AccountId) -> Result<Vec<u8>, StablecoinApiError>,
) -> StablecoinResult {
    let header = ProgramHeader::from_loader_actor_state(&state(program)?)
        .ok_or_else(|| StablecoinApiError::new("program_header_unavailable"))?;
    let mismatch = || StablecoinApiError::new("program_binary_mismatch");
    let mut bytecode = Vec::new();
    let mut next = Some(header.program_first_segment);
    for _ in 0..MAX_PROGRAM_SEGMENTS {
        let Some(segment) = next else { break };
        let segment = ProgramSegment::from_loader_actor_state(&state(segment)?)
            .ok_or_else(|| StablecoinApiError::new("program_header_unavailable"))?;
        bytecode.extend_from_slice(&segment.bytecode);
        next = segment.next_segment;
    }
    if next.is_some() {
        return Err(mismatch());
    }
    let binary = ProgramBinary::new(&bytecode, V1COMPAT_ELF);
    let image_id: ProgramId = binary
        .compute_image_id()
        .map(Into::into)
        .map_err(|_| mismatch())?;
    if image_id != header.image_id {
        return Err(mismatch());
    }
    Ok(json!({
        "imageIdHex": hex::encode(image_id.map(u32::to_le_bytes).concat()),
        "elf": hex::encode(binary.encode()),
    }))
}

#[cfg(test)]
mod tests {
    use serde_json::json;

    use super::*;
    use crate::{
        account::account_id_hex,
        api::test_support::{engine, engine_read, id, read, PROGRAM, TOKEN},
    };

    fn holding(account: AccountId, definition_id: AccountId, balance: u128) -> AccountRead {
        let state = TokenState::Holding(TokenHolding {
            definition_id,
            balance,
        });
        read(Actor::new(account, TOKEN), state.encode())
    }

    fn native(account: AccountId, balance: u128) -> AccountRead {
        read(
            Actor::native_balance(account),
            borsh::to_vec(&balance).unwrap(),
        )
    }

    fn transfer(
        asset: Asset,
        from: AccountRead,
        to: AccountRead,
        amount: &str,
    ) -> StablecoinResult {
        transfer_plan(TransferPlanRequest {
            stablecoin_program_id: account_id_hex(PROGRAM),
            engine: engine_read(engine()),
            asset,
            from,
            to,
            amount: json!(amount),
        })
    }

    #[test]
    fn funds_name_each_token_and_what_could_not_be_read() {
        let parameters = engine().parameters;
        let mut lost = native(id(9), 1);
        lost.status = "backend_error".into();
        let funds = account_funds(AccountFundsRequest {
            stablecoin_program_id: account_id_hex(PROGRAM),
            engine: engine_read(engine()),
            accounts: vec![
                holding(id(7), parameters.collateral_definition_id, 5),
                holding(id(8), parameters.stablecoin_definition_id, 6),
                holding(id(10), id(99), 7),
                native(id(11), 8),
                lost,
            ],
        })
        .unwrap();
        let row = |native: &str, collateral: Value, stablecoin: Value, can_hold: bool, seed| {
            json!({"accountId": id(seed).to_string(), "native": native, "collateral": collateral,
                "stablecoin": stablecoin, "canHold": can_hold})
        };
        assert_eq!(
            funds,
            json!({
                "accounts": [
                    row("0", json!("5"), Value::Null, false, 7),
                    row("0", Value::Null, json!("6"), false, 8),
                    row("0", Value::Null, Value::Null, false, 10),
                    row("8", Value::Null, Value::Null, true, 11),
                ],
                "unreadAccounts": [id(9).to_string()],
            })
        );
    }

    #[test]
    fn a_token_moves_between_two_holdings_of_it_only() {
        let parameters = engine().parameters;
        let collateral =
            |seed, balance| holding(id(seed), parameters.collateral_definition_id, balance);
        let plan = transfer(Asset::Collateral, collateral(7, 5), collateral(8, 0), "5").unwrap();
        assert_eq!(plan["signingRequirements"], json!([true, false]));
        assert_eq!(
            plan["message"],
            json!(borsh::to_vec(&token_core::Message::Transfer {
                to: id(8),
                amount: 5
            })
            .unwrap())
        );
        let refused = |from, to, amount| {
            transfer(Asset::Collateral, from, to, amount)
                .unwrap_err()
                .code()
        };
        assert_eq!(
            refused(collateral(7, 5), collateral(8, 0), "6"),
            "insufficient_collateral_balance"
        );
        assert_eq!(
            refused(collateral(7, 5), native(id(8), 1), "5"),
            "invalid_user_collateral_holding"
        );
        assert_eq!(
            refused(collateral(7, 5), collateral(7, 5), "5"),
            "bad_request"
        );
        assert_eq!(
            refused(collateral(7, 5), collateral(8, 5), "0"),
            "bad_request"
        );
    }

    #[test]
    fn the_native_token_reaches_any_account() {
        let empty = read(Actor::native_balance(id(8)), vec![]);
        let plan = transfer(Asset::Native, native(id(7), 5), empty.clone(), "5").unwrap();
        assert_eq!(
            plan["actorProgramIds"],
            json!([
                account_id_hex(NATIVE_TOKEN_PROGRAM_ID),
                account_id_hex(NATIVE_TOKEN_PROGRAM_ID)
            ])
        );
        assert_eq!(
            transfer(Asset::Native, native(id(7), 5), empty, "6")
                .unwrap_err()
                .code(),
            "insufficient_native_balance"
        );
    }

    #[test]
    fn a_holding_is_made_once_and_never_over_another_token() {
        let plan = |account| {
            holding_plan(HoldingPlanRequest {
                stablecoin_program_id: account_id_hex(PROGRAM),
                engine: engine_read(engine()),
                asset: Asset::Stablecoin,
                account,
            })
        };
        let definition = engine().parameters.stablecoin_definition_id;
        assert_eq!(
            plan(native(id(7), 5)).unwrap()["accountIds"],
            json!([account_id_hex(id(7)), account_id_hex(definition)])
        );
        for other in [definition, id(99)] {
            assert_eq!(
                plan(holding(id(7), other, 0)).unwrap_err().code(),
                "holding_exists"
            );
        }
    }
}
