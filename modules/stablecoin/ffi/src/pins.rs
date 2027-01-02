//! The programs of the deployment this module knows, by the image IDs published for them.
//!
//! A private transaction runs its programs on this device. A program's code and the header that
//! names its image come from the same node, and a node that lies can serve code of its own with a
//! header to match. The image IDs here come from this repository's `DEPLOYMENTS.md`, so they don't
//! depend on any node.

use lee_core::account::AccountId;
use sequencer_reads::image_id;

use crate::{
    account::{account_id_from_hex, account_id_hex},
    api::StablecoinApiError,
};

/// By program address, the stablecoin first and then the token program it was set up with. The
/// administrator can replace either program. It then needs a new entry here, or in the host's
/// list, and is refused until it has one. The oracle is only read.
const KNOWN: [(&str, &str); 2] = [
    // Logos's public testnet: the stablecoin 6nAHoN…3d8X and the token program FWX7CE…aK2Y.
    (
        "55dc132b2beb4698a71012b38987e2dc415360d91a683c359b370e061b1620e4",
        "8c9650e0e08df96c4470b12ed7d2e84cde20eac5b429a8316beab99811ec8243",
    ),
    (
        "d7938095a321baf0b3acfd5837434c0694e32afeb3a948f1725fe3215997d6c9",
        "f55beffbaebed497c90ad487eab990d9d975987f37e215ec42418aa096536170",
    ),
];

/// The code of the network's clock. It is at the same address on every network, and each network has
/// a build of its own, so there are several.
const CLOCKS: [&str; 2] = [
    // Logos's public testnet, read on 1 January 2027.
    "f867a36a4a5fed88fc460ff86981aeaaa6cbcf5a266c0af66f3f58dd00b5e72d",
    // LEZ v0.4.1 as released, which a local chain runs.
    "64c58dde0d0da8e0a9b8d77e83ed52cb6c9b7e09e71e2313abac6c38278104e3",
];

/// The address of the network's clock program.
pub(crate) fn clock_program() -> String {
    account_id_hex(clock_core::clock_actor().program_account_id)
}

/// The image a program must have, if this module or the host knows it. `images` is the host's own
/// list, `address=image` separated by commas, the image in hex, and goes before the one above.
///
/// # Errors
/// `invalid_program_images` if the host's list can't be read: a typing error must not turn the
/// check off.
pub(crate) fn image_of(
    program: &str,
    images: &str,
) -> Result<Option<[u32; 8]>, StablecoinApiError> {
    let invalid = || StablecoinApiError::new("invalid_program_images");
    let program = account_id_from_hex(program, "program id")
        .map_err(|_| StablecoinApiError::new("invalid_program_id"))?;
    for entry in images
        .split(',')
        .map(str::trim)
        .filter(|entry| !entry.is_empty())
    {
        let (address, image) = entry.split_once('=').ok_or_else(invalid)?;
        let address = address.trim();
        let address = account_id_from_hex(address, "program id")
            .or_else(|_| {
                address
                    .parse::<AccountId>()
                    .map_err(|error| error.to_string())
            })
            .map_err(|_| invalid())?;
        let image = image_id(image.trim()).ok_or_else(invalid)?;
        if address == program {
            return Ok(Some(image));
        }
    }
    KNOWN
        .iter()
        .find(|(address, _)| {
            account_id_from_hex(address, "program id").is_ok_and(|address| address == program)
        })
        .map(|(_, image)| image_id(image).ok_or_else(invalid))
        .transpose()
}

/// The images a private transaction may run `program` by, as [`image_of`] knows them: one, and for
/// the network's clock one of several unless the host names its own.
/// `CLOCK_PROGRAM_ACCOUNT_ID` isn't the clock's program but the account with the time.
///
/// # Errors
/// `program_not_known` for a program without a known image, and as [`image_of`].
pub(crate) fn images_to_run(
    program: &str,
    images: &str,
) -> Result<Vec<[u32; 8]>, StablecoinApiError> {
    if let Some(image) = image_of(program, images)? {
        return Ok(vec![image]);
    }
    if program == clock_program() {
        return Ok(CLOCKS.into_iter().filter_map(image_id).collect());
    }
    Err(StablecoinApiError::new("program_not_known"))
}

/// A known stablecoin goes with the token program it was set up with. Which one that is stands in
/// the stablecoin's own account, and that comes from a node. The network's clock is neither of them,
/// of any deployment.
///
/// # Errors
/// `program_not_known` if the node names another.
pub(crate) fn check_token_program(
    stablecoin: AccountId,
    token: AccountId,
) -> Result<(), StablecoinApiError> {
    let [(known, _), (its_token, _)] = KNOWN;
    let clock = clock_core::clock_actor().program_account_id;
    if token == clock
        || stablecoin == clock
        || account_id_hex(stablecoin) == known && account_id_hex(token) != its_token
    {
        return Err(StablecoinApiError::new("program_not_known"));
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn known_programs_have_one_image_and_the_hosts_list_goes_first() {
        let own = "11".repeat(32);
        for (address, image) in KNOWN {
            assert_eq!(image_of(address, "").unwrap(), image_id(image));
            assert!(image_id(image).is_some());
            let list = format!("{address}={own}");
            assert_eq!(image_of(address, &list).unwrap(), image_id(&own));
        }
        let other = "22".repeat(32);
        assert_eq!(image_of(&other, "").unwrap(), None);
        let list = format!(" {} = {other} , {other}={own},", KNOWN[0].0);
        assert_eq!(image_of(&other, &list).unwrap(), image_id(&own));
        let spelled = account_id_from_hex(&other, "program id").unwrap();
        assert_eq!(
            image_of(&other, &format!("{spelled}={own}")).unwrap(),
            image_id(&own)
        );
    }

    #[test]
    fn a_list_with_a_mistake_does_not_turn_the_check_off() {
        let other = "22".repeat(32);
        for wrong in [
            "x",
            "a=b",
            &format!("{other}=12"),
            &format!("{other}:{other}"),
        ] {
            let error = image_of(&other, wrong).unwrap_err();
            assert_eq!(error.code(), "invalid_program_images", "{wrong}");
        }
    }

    #[test]
    fn a_private_transaction_runs_only_programs_with_a_known_image() {
        let (other, own) = ("22".repeat(32), "11".repeat(32));
        assert_eq!(
            images_to_run(&other, "").unwrap_err().code(),
            "program_not_known"
        );
        let own_image = image_id(&own).unwrap();
        assert_eq!(
            images_to_run(&other, &format!("{other}={own}")).unwrap(),
            [own_image]
        );
        for (address, image) in KNOWN {
            assert_eq!(
                images_to_run(address, "").unwrap(),
                [image_id(image).unwrap()]
            );
        }
        // The clock has one build for each network, and the host can name another.
        let clock = clock_program();
        assert_eq!(
            images_to_run(&clock, "").unwrap(),
            CLOCKS.map(|image| image_id(image).unwrap())
        );
        assert_eq!(
            images_to_run(&clock, &format!("{clock}={own}")).unwrap(),
            [own_image]
        );
        // The account with the time is no program.
        let time = account_id_hex(clock_core::clock_actor().account_id);
        assert_eq!(
            images_to_run(&time, "").unwrap_err().code(),
            "program_not_known"
        );
    }

    #[test]
    fn a_known_stablecoin_has_one_token_program() {
        let id = |hex: &str| account_id_from_hex(hex, "id").unwrap();
        let [(stablecoin, _), (token, _)] = KNOWN;
        let (stablecoin, token, other) = (id(stablecoin), id(token), id(&"22".repeat(32)));
        assert!(check_token_program(stablecoin, token).is_ok());
        for wrong in [other, stablecoin] {
            let error = check_token_program(stablecoin, wrong).unwrap_err();
            assert_eq!(error.code(), "program_not_known");
        }
        // Of somebody's own deployment nothing is known here, but that the clock isn't part of it.
        assert!(check_token_program(other, token).is_ok());
        let clock = clock_core::clock_actor().program_account_id;
        for (program, token) in [(stablecoin, clock), (other, clock), (clock, token)] {
            let error = check_token_program(program, token).unwrap_err();
            assert_eq!(error.code(), "program_not_known");
        }
    }

    /// The list above and the published one can't drift apart.
    #[test]
    fn the_known_images_are_the_published_ones() {
        let file = concat!(env!("CARGO_MANIFEST_DIR"), "/../../../DEPLOYMENTS.md");
        // Not every build has the documents.
        let Ok(published) = std::fs::read_to_string(file) else {
            return;
        };
        for (address, image) in KNOWN {
            let address = account_id_from_hex(address, "program id").unwrap();
            assert!(
                published.contains(&format!("`{address}` | `{image}`")),
                "{address}"
            );
        }
    }
}
