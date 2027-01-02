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

/// The program deployed at an account, read part by part and checked against its header. Only
/// an image known for it is taken, from the host's list or [`crate::pins`].
///
/// # Errors
/// `clock_not_known` if the network has another clock than the ones known here.
pub(crate) fn read_program(request: ProgramRequest) -> StablecoinResult {
    let images = pins::images_to_run(&request.id, &request.images)?;
    let account = PublicAccountRequest {
        id: request.id,
        sequencer: request.sequencer,
    };
    sequencer_reads::read_program_of(&account, &images, WALLET_CONFIG)
        .map_err(|error| refusal(&account.id, stablecoin_error(error)))
}

/// Another build of the clock is a network that moved on, and that is said apart.
fn refusal(program: &str, error: StablecoinApiError) -> StablecoinApiError {
    if error.code() == "program_not_the_pinned_one" && program == pins::clock_program() {
        return StablecoinApiError::new("clock_not_known");
    }
    error
}

#[cfg(test)]
mod tests {
    use lee_core::account::AccountId;

    use super::*;
    use crate::account::account_id_hex;

    #[test]
    fn another_clock_than_the_known_ones_is_refused() {
        let clock = pins::clock_program();
        let code = |program: &str, error| refusal(program, StablecoinApiError::new(error)).code();
        assert_eq!(
            code(&clock, "program_not_the_pinned_one"),
            "clock_not_known"
        );
        let other = "22".repeat(32);
        for (program, error) in [
            (&other, "program_not_the_pinned_one"),
            (&clock, "account_read_failed"),
        ] {
            assert_eq!(code(program, error), error);
        }
    }

    /// Reads every program of the private way from a real node, by the list an app starts with.
    /// To be run before each release, see the README of the module.
    #[test]
    #[ignore = "asks the public testnet"]
    fn the_testnets_programs_may_run() {
        let sequencer = std::env::var("SEQUENCER").unwrap();
        for (name, id) in [
            ("stablecoin", "6nAHoNcC2DJhWKXe8zSx7uZHiM2XmavNN4jZPTE43d8X"),
            ("token", "FWX7CEBW3fkYDYgrJUVvuhDgEP1XEk7QmnVkAjAbaK2Y"),
            (
                "clock",
                &clock_core::clock_actor().program_account_id.to_string(),
            ),
        ] {
            let read = read_program(ProgramRequest {
                id: account_id_hex(id.parse::<AccountId>().unwrap()),
                sequencer: sequencer.clone(),
                images: String::new(),
            });
            match read {
                Ok(read) => println!("{name} {id} {}", read["imageIdHex"]),
                Err(error) => panic!("{name} {id} {}", error.code()),
            }
        }
    }
}
