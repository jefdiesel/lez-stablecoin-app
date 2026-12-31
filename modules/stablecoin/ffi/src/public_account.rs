//! The shared sequencer reads, with this module's setting and error type.

use lee_core::program::PROGRAM_LOADER_ACCOUNT_ID;
use sequencer_reads::{PublicAccountRequest, ReadError, ReceiptRequest};

use crate::{
    account::{account_id_from_hex, account_id_hex},
    api::{deployed_program, StablecoinApiError, StablecoinResult},
};

const WALLET_CONFIG: &str = "STABLECOIN_WALLET_CONFIG";

fn stablecoin_error(error: ReadError) -> StablecoinApiError {
    StablecoinApiError::new(error.0)
}

/// Used only when the wallet's public-account call returns an ambiguous empty reply.
pub(crate) fn read_public_account(request: PublicAccountRequest) -> StablecoinResult {
    sequencer_reads::read_public_account(&request, WALLET_CONFIG).map_err(stablecoin_error)
}

pub(crate) fn read_receipt(request: ReceiptRequest) -> StablecoinResult {
    sequencer_reads::read_receipt(&request, WALLET_CONFIG).map_err(stablecoin_error)
}

/// The program deployed at an account, read segment by segment.
pub(crate) fn read_program(request: PublicAccountRequest) -> StablecoinResult {
    let program = account_id_from_hex(&request.id, "program id")
        .map_err(|_| StablecoinApiError::new("invalid_program_id"))?;
    let loader = account_id_hex(PROGRAM_LOADER_ACCOUNT_ID);
    deployed_program(program, |account| {
        let read = read_public_account(PublicAccountRequest {
            id: account_id_hex(account),
            sequencer: request.sequencer.clone(),
        })?;
        read["actor_states"]
            .as_array()
            .into_iter()
            .flatten()
            .find(|state| state["program"] == loader.as_str())
            .and_then(|state| hex::decode(state["data"].as_str()?).ok())
            .ok_or_else(|| StablecoinApiError::new("program_header_unavailable"))
    })
}
