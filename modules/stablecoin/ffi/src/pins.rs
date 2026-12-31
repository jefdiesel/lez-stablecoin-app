//! The programs of the deployment this module knows, by the image IDs published for them.
//!
//! A private transaction runs its programs on this device. A program's code and the header that
//! names its image come from the same node, and a node that lies can serve code of its own with a
//! header to match. The image IDs here come from this repository's `DEPLOYMENTS.md`, so they don't
//! depend on any node.

use sequencer_reads::image_id;

use crate::{account::account_id_from_hex, api::StablecoinApiError};

/// By program address. The administrator can replace either program. It then needs a new entry
/// here, or in the host's list, and is refused until it has one. A private transaction runs no
/// others: the oracle is only read, and the network's clock runs in public.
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

/// The image a program must have, if this module or the host knows it. `images` is the host's own
/// list, `address=image` in hex separated by commas, and goes before the one above.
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
        let address = account_id_from_hex(address.trim(), "program id").map_err(|_| invalid())?;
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
