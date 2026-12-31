//! The shared sequencer reads, with this module's setting and error type.

use sequencer_reads::{PublicAccountRequest, ReadError, ReceiptRequest};

use crate::api::{StablecoinApiError, StablecoinResult};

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

/// The program deployed at an account, read part by part and checked against its header.
pub(crate) fn read_program(request: PublicAccountRequest) -> StablecoinResult {
    sequencer_reads::read_program(&request, WALLET_CONFIG).map_err(stablecoin_error)
}
