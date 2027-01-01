//! The shared sequencer reads, with this module's setting and error type.

use sequencer_reads::{PublicAccountRequest, ReadError, ReceiptRequest};
use serde::Deserialize;

use crate::{
    api::{StablecoinApiError, StablecoinResult},
    pins,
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

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(crate) struct ChainRequest {
    sequencer: String,
}

/// Which chain the sequencer is on, whatever its address.
pub(crate) fn read_chain(request: ChainRequest) -> StablecoinResult {
    sequencer_reads::read_chain(&request.sequencer, WALLET_CONFIG).map_err(stablecoin_error)
}

/// `images` is the host's own list, `address=image id` in hex, separated by commas.
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub(crate) struct ProgramRequest {
    id: String,
    sequencer: String,
    #[serde(default)]
    images: String,
}

/// The program deployed at an account, read part by part and checked against its header. Where its
/// image ID is known, from the host's list or [`crate::pins`], no other is taken.
pub(crate) fn read_program(request: ProgramRequest) -> StablecoinResult {
    let pinned = pins::image_of(&request.id, &request.images)?;
    let account = PublicAccountRequest {
        id: request.id,
        sequencer: request.sequencer,
    };
    sequencer_reads::read_program(&account, pinned, WALLET_CONFIG).map_err(stablecoin_error)
}
