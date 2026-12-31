//! The program a private transaction runs is read from the chain in parts.

use std::collections::BTreeMap;

use lee_core::{account::AccountId, program::ProgramHeader};
use program_loader_core::{LoaderActorState as _, ProgramSegment};
use sequencer_reads::{deployed_program, ReadError};
use token_methods::TOKEN_ELF;

#[test]
fn a_deployed_program_is_put_together_and_checked_against_its_header() {
    let binary = risc0_binfmt::ProgramBinary::decode(TOKEN_ELF).expect("the program decodes");
    let image_id = binary.compute_image_id().expect("an image id").into();
    let [program, one, two] = [1, 2, 3].map(|seed| AccountId::new([seed; 32]));
    let header = |image_id| {
        ProgramHeader {
            image_id,
            program_first_segment: one,
            immutable: false,
        }
        .to_loader_actor_state()
    };
    let part = |bytecode: &[u8], next_segment| {
        ProgramSegment {
            bytecode: bytecode.to_vec(),
            next_segment,
        }
        .to_loader_actor_state()
    };
    let (first, last) = binary.user_elf.split_at(1000);
    let load_pinned = |header, last, pinned| {
        let chain = BTreeMap::from([
            (program, header),
            (one, part(first, Some(two))),
            (two, last),
        ]);
        deployed_program(program, pinned, |account| {
            chain
                .get(&account)
                .cloned()
                .ok_or(ReadError("account_read_failed"))
        })
        .map_err(|error| error.0)
    };

    // A node that lies serves a program of its own and the header that fits it.
    let other = Some([7; 8]);
    assert_eq!(
        load_pinned(header(image_id), part(last, None), other),
        Err("program_not_the_pinned_one")
    );
    assert!(load_pinned(header(image_id), part(last, None), Some(image_id)).is_ok());
    let load = |header, last| load_pinned(header, last, None);
    let loaded = load(header(image_id), part(last, None)).expect("the program is whole");
    assert_eq!(loaded["elf"], hex::encode(TOKEN_ELF));
    assert_eq!(
        load(header([7; 8]), part(last, None)),
        Err("program_binary_mismatch")
    );
    // Changed by one byte, or a chain that never ends.
    let mut changed = last.to_vec();
    let middle = changed.len() / 2;
    changed[middle] ^= 1;
    assert!(load(header(image_id), part(&changed, None)).is_err());
    assert_eq!(
        load(header(image_id), part(last, Some(one))),
        Err("program_binary_mismatch")
    );
    assert_eq!(
        load(header(image_id), vec![1, 2]),
        Err("program_header_unavailable")
    );
}
