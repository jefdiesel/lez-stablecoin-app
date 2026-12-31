//! A position paid for and paid out privately: the owner is a fresh public account, so that
//! anyone can liquidate it, and only the money's origin and destination are private.
//!
//! Each step is proven, then settled minutes later, as with a real proof, and the bytes of its
//! transaction are searched for the private accounts' ids.

#[expect(dead_code, reason = "shared harness")]
#[path = "stablecoin/harness.rs"]
mod harness;

use clock_core::{clock_account_id, clock_actor};
use harness::*;
use integration_tests::{
    account, key,
    private::{PrivateAccount, PrivateCall},
    TestSigner,
};
use lee::V03State;
use lee_core::account::{AccountId, Actor};
use stablecoin_core::Message;
use stablecoin_methods::STABLECOIN_ELF;
use token_core::{TokenHolding, TokenState};
use token_methods::TOKEN_ELF;

const COLLATERAL: u128 = 150_000_000;
const DEBT: u128 = 50_000_000;
const PROOF: u64 = 600_000;

type Outcome = (Vec<u8>, Result<(), lee::error::LeeError>);

fn catalog(w: &World) -> Vec<(AccountId, &'static [u8])> {
    let clock: &'static [u8] = Box::leak(programs::clock().elf().to_vec().into_boxed_slice());
    vec![
        (w.stablecoin, STABLECOIN_ELF),
        (w.token, TOKEN_ELF),
        (clock_account_id(), clock),
    ]
}

fn holding(definition_id: AccountId, balance: u128) -> Vec<u8> {
    TokenState::Holding(TokenHolding { definition_id, balance }).encode()
}

fn names(seen: &[u8], id: AccountId) -> bool {
    seen.windows(32).any(|window| window == id.as_ref())
}

/// Checks that the step settled, and whether everyone can read `account`'s id in it.
#[track_caller]
fn check(step: &str, outcome: &Outcome, account: &PrivateAccount, named: bool) {
    report(step, outcome, &[("the private account", account)]);
    assert!(outcome.1.is_ok(), "{step}: {:?}", outcome.1);
    assert_eq!(names(&outcome.0, account.id()), named, "{step}: names the private account");
}

fn report(step: &str, outcome: &Outcome, private: &[(&str, &PrivateAccount)]) {
    let result = match &outcome.1 {
        Ok(()) => "ACCEPTED".to_owned(),
        Err(error) => format!("refused: {error:?}").chars().take(220).collect(),
    };
    let named: Vec<&str> = private
        .iter()
        .filter(|(_, account)| names(&outcome.0, account.id()))
        .map(|(name, _)| *name)
        .collect();
    println!("RESULT {step}: {result}; {} bytes; names {named:?}", outcome.0.len());
}

/// A private account with an empty holding of `definition`.
fn private_holding(w: &mut World, byte: u8, definition: AccountId) -> PrivateAccount {
    let mut to = PrivateAccount::new(byte);
    let programs = catalog(w);
    let call = PrivateCall::to(
        token(w, to.id()),
        &token_core::Message::InitializeHolding { definition },
    )
    .authorized(&to)
    .public(token(w, definition))
    .blinded();
    let outcome = call.submit_seen(&mut w.state, &programs);
    check("a private holding is made", &outcome, &to, false);
    to.settle(&w.state, w.token, holding(definition, 0));
    to
}

/// Tokens from a public holding to a private one, applied in the transaction.
fn shield(w: &World, state: &mut V03State, from: &TestSigner, to: &PrivateAccount, amount: u128, at: u64) -> Outcome {
    PrivateCall::to(
        token(w, account(from)),
        &token_core::Message::Transfer { to: to.id(), amount },
    )
    .public(token(w, account(from)))
    .signer(from)
    .witnessed(to)
    .promote(to)
    .settled_at(at)
    .submit_seen(state, &catalog(w))
}

/// Tokens from a private holding to a public one, whose key signs too: its nonce moves, so of two
/// such transactions made at the same nonce only one can settle.
fn unshield(w: &World, state: &mut V03State, from: &PrivateAccount, to: &TestSigner, amount: u128, at: u64) -> Outcome {
    let recipient = to;
    let to = account(recipient);
    PrivateCall::to(
        token(w, from.id()),
        &token_core::Message::Transfer { to, amount },
    )
    .authorized(from)
    .public(token(w, to))
    .signer(recipient)
    .blinded()
    .settled_at(at)
    .submit_seen(state, &catalog(w))
}

/// A message at `owner`'s position, naming the private account `with`.
fn at_position(
    w: &World,
    state: &mut V03State,
    owner: &TestSigner,
    message: &Message,
    past_root: &[Actor],
    with: &PrivateAccount,
    spends: bool,
    at: u64,
) -> Outcome {
    let root = stablecoin(w, account(owner));
    let mut call = PrivateCall::to(root, message).public(root).signer(owner);
    for actor in past_root {
        call = call.public(*actor);
    }
    call = if spends {
        call.authorized(with)
    } else {
        call.witnessed(with).promote(with)
    };
    call.settled_at(at).submit_seen(state, &catalog(w))
}

#[test]
#[expect(clippy::too_many_lines, reason = "one position, from beginning to end")]
fn a_position_paid_for_and_paid_out_privately() {
    let mut w = world();
    initialize(&mut w);
    let (collateral, stable) = (w.collateral_definition, definition_id(&w));
    let owner = key(30);
    let id = account(&owner);
    let user = User { owner: owner.clone(), collateral: owner.clone(), stable: key(32) };
    let mut now = T0;

    // Somebody's savings, private.
    let mut savings = private_holding(&mut w, 110, collateral);
    let mut state = w.state.clone();
    now += PROOF;
    let outcome = shield(&w, &mut state, &collateral_holder(), &savings, 400_000_000, now);
    check("public tokens to a private holding", &outcome, &savings, true);
    w.state = state;
    savings.settle(&w.state, w.token, holding(collateral, 400_000_000));

    // Straight from the private holding into the position.
    let vault = token(&w, vault_id(&w, id));
    let mut state = w.state.clone();
    let direct = at_position(
        &w, &mut state, &owner,
        &Message::OpenPosition { collateral_holding: savings.id(), initial_collateral_amount: COLLATERAL },
        &[stablecoin(&w, engine_id(&w)), vault, token(&w, collateral)],
        &savings, true, now + PROOF,
    );
    // It works, but names the savings: why the owner has a holding of its own.
    check("open directly from a private holding", &direct, &savings, true);

    // Through the fresh owner's own holding.
    initialize_holding(&mut w, &owner, collateral);
    let mut state = w.state.clone();
    now += PROOF;
    let outcome = unshield(&w, &mut state, &savings, &owner, COLLATERAL, now);
    check("private tokens to the fresh owner", &outcome, &savings, false);
    w.state = state;
    savings.settle(&w.state, w.token, holding(collateral, 400_000_000 - COLLATERAL));
    let root = stablecoin(&w, id);
    let past_root = [
        stablecoin(&w, engine_id(&w)), vault, token(&w, collateral), token(&w, id),
    ];
    send(&mut w, root, &past_root, &[&owner],
        &Message::OpenPosition { collateral_holding: id, initial_collateral_amount: COLLATERAL })
        .expect("the owner opens");

    // Stablecoins straight to a private holding.
    let mut coins = private_holding(&mut w, 140, stable);
    let minting = [
        stablecoin(&w, engine_id(&w)), clock_actor(), token(&w, stable), token(&w, surplus_id(&w)),
    ];
    let generate = Message::GenerateDebt { to: coins.id(), amount: DEBT };
    for wait in [0, 1_000, 60_000, PROOF, 6 * PROOF] {
        let mut state = w.state.clone();
        let outcome = at_position(&w, &mut state, &owner, &generate, &minting, &coins, false, now + wait);
        check(&format!("mint to a private holding, settled {wait} ms later"), &outcome, &coins, true);
    }
    let mut state = w.state.clone();
    now += PROOF;
    let outcome = at_position(&w, &mut state, &owner, &generate, &minting, &coins, false, now);
    outcome.1.expect("the mint settles");
    w.state = state;
    coins.settle(&w.state, w.token, holding(stable, DEBT));

    // More of them, from somebody else's loan: enough for the fee on top.
    let other = harness::user(&mut w, 60, COLLATERAL);
    open_position(&mut w, &other, COLLATERAL).expect("another position opens");
    harness::generate(&mut w, &other, DEBT).expect("another loan");
    let mut state = w.state.clone();
    let outcome = shield(&w, &mut state, &other.stable, &coins, DEBT, now);
    check("more stablecoins to the private holding", &outcome, &coins, true);
    w.state = state;
    coins.settle(&w.state, w.token, holding(stable, 2 * DEBT));

    // Repaying straight from it. A given amount settles whenever the proof is done. "All" is
    // known only when it settles, and the burn was proven with another number.
    for (all, amount) in [(false, DEBT / 2), (true, u128::MAX)] {
        for wait in [0, 1_000, 60_000, PROOF] {
            let mut state = w.state.clone();
            let outcome = at_position(
                &w, &mut state, &owner,
                &Message::RepayDebt { stablecoin_holding: coins.id(), maximum_amount: amount },
                &minting, &coins, true, now + wait,
            );
            let step = format!("repay {amount} from a private holding, settled {wait} ms later");
            if all && wait > 0 {
                report(&step, &outcome, &[("coins", &coins)]);
                assert!(outcome.1.is_err(), "{step}: settled");
            } else {
                check(&step, &outcome, &coins, true);
            }
        }
    }

    // Collateral back to a private holding, with debt and settled late.
    let mut back = private_holding(&mut w, 170, collateral);
    let withdrawing = [stablecoin(&w, engine_id(&w)), clock_actor(), vault];
    let amount = 1_000_000;
    for wait in [0, 1_000, 60_000, PROOF, 6 * PROOF] {
        let mut state = w.state.clone();
        let outcome = at_position(
            &w, &mut state, &owner,
            &Message::WithdrawCollateral { to: back.id(), amount },
            &withdrawing, &back, false, now + wait,
        );
        check(&format!("withdraw to a private holding, settled {wait} ms later"), &outcome, &back, true);
    }

    // The whole debt is repaid through a public account of its own.
    let till = key(40);
    initialize_holding(&mut w, &till, stable);
    let paid = DEBT + DEBT / 2;
    let mut state = w.state.clone();
    now += PROOF;
    let outcome = unshield(&w, &mut state, &coins, &till, paid, now);
    check("private stablecoins to the paying account", &outcome, &coins, false);
    w.state = state;
    coins.settle(&w.state, w.token, holding(stable, 2 * DEBT - paid));
    repay_from(&mut w, &user, &till, u128::MAX).expect("the debt is repaid");
    assert_eq!(position(&w, id).expect("the position").normalized_debt_amount, 0);

    // And another user's withdrawal, taken from a position without debt.
    let clean = key(50);
    initialize_holding(&mut w, &clean, collateral);
    transfer(&mut w, &collateral_holder(), account(&clean), 10_000_000).expect("funded");
    let clean_vault = token(&w, vault_id(&w, account(&clean)));
    let root = stablecoin(&w, account(&clean));
    let past_root = [
        stablecoin(&w, engine_id(&w)), clean_vault, token(&w, collateral), token(&w, account(&clean)),
    ];
    send(&mut w, root, &past_root, &[&clean],
        &Message::OpenPosition { collateral_holding: account(&clean), initial_collateral_amount: 10_000_000 })
        .expect("a second position opens");
    let mut state = w.state.clone();
    now += PROOF;
    let outcome = at_position(
        &w, &mut state, &clean,
        &Message::WithdrawCollateral { to: back.id(), amount: 10_000_000 },
        &[stablecoin(&w, engine_id(&w)), clock_actor(), clean_vault], &back, false, now,
    );
    check("everything out of a position without debt", &outcome, &back, true);
    w.state = state;
    back.settle(&w.state, w.token, holding(collateral, 10_000_000));

    // Private from there on: the account that was named receives nothing more, and what it
    // spends no longer names it.
    let mut state = w.state.clone();
    let outcome = unshield(&w, &mut state, &back, &clean, 1, now + PROOF);
    check("the returned collateral is spent", &outcome, &back, false);
}

/// The program a private transaction runs is read from the chain in parts.
#[test]
fn a_deployed_program_is_put_together_and_checked_against_its_header() {
    use std::collections::BTreeMap;

    use lee_core::program::ProgramHeader;
    use program_loader_core::{LoaderActorState as _, ProgramSegment};
    use stablecoin_ffi::{api::deployed_program, StablecoinApiError};

    let binary = risc0_binfmt::ProgramBinary::decode(TOKEN_ELF).expect("the program decodes");
    let image_id = binary.compute_image_id().expect("an image id").into();
    let [program, one, two] = [1, 2, 3].map(|seed| AccountId::new([seed; 32]));
    let header = |image_id| {
        ProgramHeader { image_id, program_first_segment: one, immutable: false }.to_loader_actor_state()
    };
    let part = |bytecode: &[u8], next_segment| {
        ProgramSegment { bytecode: bytecode.to_vec(), next_segment }.to_loader_actor_state()
    };
    let (first, last) = binary.user_elf.split_at(1000);
    let load = |header, last| {
        let chain = BTreeMap::from([(program, header), (one, part(first, Some(two))), (two, last)]);
        deployed_program(program, |account| {
            chain.get(&account).cloned().ok_or_else(|| StablecoinApiError::new("account_read_failed"))
        })
        .map_err(|error| error.code())
    };
    let loaded = load(header(image_id), part(last, None)).expect("the program is whole");
    assert_eq!(loaded["elf"], hex::encode(TOKEN_ELF));
    assert_eq!(load(header([7; 8]), part(last, None)), Err("program_binary_mismatch"));
    // Changed by one byte, or a chain that never ends.
    let mut changed = last.to_vec();
    let middle = changed.len() / 2;
    changed[middle] ^= 1;
    assert!(load(header(image_id), part(&changed, None)).is_err());
    assert_eq!(load(header(image_id), part(last, Some(one))), Err("program_binary_mismatch"));
    assert_eq!(load(header(image_id), vec![1, 2]), Err("program_header_unavailable"));
}
