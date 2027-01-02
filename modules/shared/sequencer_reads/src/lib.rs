//! What a core module asks a sequencer itself, because `lez_core` can't answer it: whether a
//! transaction was included, and whether an account doesn't exist or couldn't be read. For the
//! FFI crate of any core module; it knows no program.
//!
//! The code of a deployed program is read here too: a private transaction runs its programs on this
//! device, and `lez_core` wants them from its caller.
//!
//! The requests and replies are JSON, ready to pass through a module's C interface.
//! `wallet_config` names the environment variable that may hold the path of the wallet's
//! configuration. Without it the wallet's usual place counts. Credentials in there are sent only
//! to the sequencer they are for.

use std::{env, fmt, fs::File, io::BufReader, path::PathBuf, time::Duration};

use base64::{engine::general_purpose::STANDARD, Engine as _};
use lee_core::{
    account::{Account, AccountId},
    program::{ProgramHeader, ProgramId, PROGRAM_LOADER_ACCOUNT_ID},
};
use program_loader_core::{LoaderActorState as _, ProgramSegment, MAX_PROGRAM_SEGMENTS};
use reqwest::{
    blocking::{Client, RequestBuilder},
    header::{HeaderValue, AUTHORIZATION},
    redirect::Policy,
    Url,
};
use risc0_binfmt::ProgramBinary;
use risc0_zkos_v1compat::V1COMPAT_ELF;
use serde::Deserialize;
use serde_json::{json, value::RawValue, Value};

/// A code to show or to act on: `account_read_failed`, `invalid_account_id`,
/// `invalid_transaction_id`, `program_header_unavailable`, `program_binary_mismatch` or
/// `program_not_the_pinned_one`.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct ReadError(pub &'static str);

impl fmt::Display for ReadError {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter.write_str(self.0)
    }
}

impl std::error::Error for ReadError {}

pub type ReadResult = Result<Value, ReadError>;

const READ_FAILED: ReadError = ReadError("account_read_failed");
const NO_PROGRAM: ReadError = ReadError("program_header_unavailable");
const OTHER_PROGRAM: ReadError = ReadError("program_binary_mismatch");
const NOT_PINNED: ReadError = ReadError("program_not_the_pinned_one");

const SECOND_BLOCK: u64 = 2;
const ANSWER_TIME: Duration = Duration::from_secs(5);
/// A part of a program has some 100 KB, and a busy network sends it slowly.
const PROGRAM_TIME: Duration = Duration::from_secs(60);

/// `id` is 64 lowercase hexadecimal characters.
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct PublicAccountRequest {
    pub id: String,
    pub sequencer: String,
}

/// The accounts that signed a transaction, each as 64 lowercase hexadecimal characters.
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct NoncesRequest {
    pub ids: Vec<String>,
    pub sequencer: String,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct AccountResponse {
    jsonrpc: String,
    id: u32,
    result: Box<RawValue>,
}

#[derive(Deserialize)]
struct WalletConfig {
    sequencer: SequencerConfig,
}

#[derive(Deserialize)]
struct SequencerConfig {
    sequencer_addr: String,
    basic_auth: Option<BasicAuth>,
}

#[derive(Deserialize)]
struct BasicAuth {
    username: String,
    password: Option<String>,
}

fn wallet_config(variable: &str) -> Option<WalletConfig> {
    let path = env::var_os(variable)
        .filter(|path| !path.is_empty())
        .map(PathBuf::from)
        .or_else(|| {
            let home = env::var_os("LEE_WALLET_HOME_DIR")
                .filter(|path| !path.is_empty())
                .map(PathBuf::from)
                .or_else(|| env::home_dir().map(|home| home.join(".lee").join("wallet")))?;
            Some(home.join("wallet_config.json"))
        })?;
    serde_json::from_reader(BufReader::new(File::open(path).ok()?)).ok()
}

fn account_query(
    client: &Client,
    mut endpoint: Url,
    wallet: Option<WalletConfig>,
) -> Result<RequestBuilder, ReadError> {
    let explicit = wallet
        .map(|wallet| wallet.sequencer)
        .filter(|config| Url::parse(&config.sequencer_addr).ok().as_ref() == Some(&endpoint))
        .and_then(|config| config.basic_auth);
    // The wallet encodes URL credentials as written, without percent decoding.
    let inline = endpoint
        .password()
        .map(|pwd| (endpoint.username().to_owned(), pwd.to_owned()));
    endpoint.set_password(None).map_err(|()| READ_FAILED)?;
    endpoint.set_username("").map_err(|()| READ_FAILED)?;
    let query = client.post(endpoint);
    let Some(auth) = explicit else {
        return Ok(match inline {
            Some((user, pwd)) => query.basic_auth(user, Some(pwd)),
            None => query,
        });
    };
    // WalletCore::client_from_config gives the explicit header priority.
    let mut value = format!("Basic {}", auth.username);
    if let Some(password) = auth.password {
        value.push(':');
        value.push_str(&password);
    }
    let mut header = HeaderValue::from_str(&value).map_err(|_| READ_FAILED)?;
    header.set_sensitive(true);
    Ok(query.header(AUTHORIZATION, header))
}

fn snapshot(response: AccountResponse) -> ReadResult {
    if response.jsonrpc != "2.0" || response.id != 1 {
        return Err(READ_FAILED);
    }
    // An explicit null is the sequencer's answer for an account that does not exist.
    // Keep u128 nonces intact by deserializing the raw result directly into Account.
    let Some(account) =
        serde_json::from_str::<Option<Account>>(response.result.get()).map_err(|_| READ_FAILED)?
    else {
        return Ok(json!({"exists": false, "nonce": "0", "actor_states": []}));
    };
    let actors: Vec<_> = account
        .data
        .actor_states
        .iter()
        .map(|(program, data)| {
            json!({"program": hex::encode(program.into_value()), "data": hex::encode(data.as_ref())})
        })
        .collect();
    Ok(json!({"exists": true, "nonce": account.nonce.0.to_string(), "actor_states": actors}))
}

/// `{exists, nonce, actor_states}` of a public account. `exists` is false only when the sequencer
/// says so. For when the wallet's own read returns an empty reply, which can mean either.
///
/// # Errors
/// `invalid_account_id`, or `account_read_failed` when there is no usable answer.
pub fn read_public_account(request: &PublicAccountRequest, wallet_config: &str) -> ReadResult {
    read_account(request, self::wallet_config(wallet_config))
}

/// `{nonces}`: each account's nonce as decimal text, by the id it was asked for; 0 for an account
/// that doesn't exist. A transaction is good for one nonce of each signer, so these tell when one
/// can't be waiting any more. All or none: a missing one could hide that.
///
/// # Errors
/// As [`read_public_account`], for the first account that fails.
pub fn read_nonces(request: &NoncesRequest, wallet_config: &str) -> ReadResult {
    let mut nonces = serde_json::Map::new();
    for id in &request.ids {
        let account = PublicAccountRequest {
            id: id.clone(),
            sequencer: request.sequencer.clone(),
        };
        let mut read = read_public_account(&account, wallet_config)?;
        nonces.insert(id.clone(), read["nonce"].take());
    }
    Ok(json!({ "nonces": nonces }))
}

fn account_id(value: &str) -> Option<AccountId> {
    let lowercase = value
        .bytes()
        .all(|byte| byte.is_ascii_digit() || (b'a'..=b'f').contains(&byte));
    let mut bytes = [0_u8; 32];
    (lowercase && hex::decode_to_slice(value, &mut bytes).is_ok()).then(|| AccountId::new(bytes))
}

fn read_account(request: &PublicAccountRequest, config: Option<WalletConfig>) -> ReadResult {
    let account = account_id(&request.id).ok_or(ReadError("invalid_account_id"))?;
    snapshot(rpc(
        &request.sequencer,
        config,
        "getAccount",
        &json!([account]),
        ANSWER_TIME,
    )?)
}

/// The program deployed at `program`, as the wallet takes it: `{imageIdHex, elf, pinned}`, in hex.
/// `state` reads the loader's state of an account. What it returns is put together again and must
/// have the image ID its header names, so that a damaged program is never run.
///
/// The header comes from the same node as the parts, so a node that lies can make the two agree.
/// `pinned` is the image ID the caller knows this program by, from somewhere else: any other is
/// refused before its parts are read. Without one the header is taken on the node's word, and only
/// the network is left to refuse a private transaction that ran other code.
///
/// # Errors
/// `program_header_unavailable`, `program_not_the_pinned_one`, or `program_binary_mismatch` if the
/// parts don't make the program of the header.
pub fn deployed_program(
    program: AccountId,
    pinned: Option<ProgramId>,
    state: impl FnMut(AccountId) -> Result<Vec<u8>, ReadError>,
) -> ReadResult {
    checked_program(program, pinned.as_ref().map(core::slice::from_ref), state)
}

/// [`deployed_program`] if its image is one of `images`, for a program that has another build on
/// each network. Without any image it is always refused.
///
/// # Errors
/// As [`deployed_program`].
pub fn deployed_program_of(
    program: AccountId,
    images: &[ProgramId],
    state: impl FnMut(AccountId) -> Result<Vec<u8>, ReadError>,
) -> ReadResult {
    checked_program(program, Some(images), state)
}

fn checked_program(
    program: AccountId,
    images: Option<&[ProgramId]>,
    mut state: impl FnMut(AccountId) -> Result<Vec<u8>, ReadError>,
) -> ReadResult {
    let header = ProgramHeader::from_loader_actor_state(&state(program)?).ok_or(NO_PROGRAM)?;
    if images.is_some_and(|images| !images.contains(&header.image_id)) {
        return Err(NOT_PINNED);
    }
    let mut bytecode = Vec::new();
    let mut next = Some(header.program_first_segment);
    for _ in 0..MAX_PROGRAM_SEGMENTS {
        let Some(segment) = next else { break };
        let segment =
            ProgramSegment::from_loader_actor_state(&state(segment)?).ok_or(NO_PROGRAM)?;
        bytecode.extend_from_slice(&segment.bytecode);
        next = segment.next_segment;
    }
    if next.is_some() {
        return Err(OTHER_PROGRAM);
    }
    let binary = ProgramBinary::new(&bytecode, V1COMPAT_ELF);
    let image_id: ProgramId = binary
        .compute_image_id()
        .map(Into::into)
        .map_err(|_| OTHER_PROGRAM)?;
    if image_id != header.image_id {
        return Err(OTHER_PROGRAM);
    }
    Ok(json!({
        "imageIdHex": hex::encode(image_id.map(u32::to_le_bytes).concat()),
        "elf": hex::encode(binary.encode()),
        "pinned": images.is_some(),
    }))
}

/// [`deployed_program`] from a sequencer, part by part.
///
/// # Errors
/// As [`deployed_program`], and as [`read_public_account`] for a part that can't be read.
pub fn read_program(
    request: &PublicAccountRequest,
    pinned: Option<ProgramId>,
    wallet_config: &str,
) -> ReadResult {
    let images = pinned.as_ref().map(core::slice::from_ref);
    read_checked_program(request, images, wallet_config)
}

/// [`deployed_program_of`] from a sequencer, part by part.
///
/// # Errors
/// As [`read_program`].
pub fn read_program_of(
    request: &PublicAccountRequest,
    images: &[ProgramId],
    wallet_config: &str,
) -> ReadResult {
    read_checked_program(request, Some(images), wallet_config)
}

fn read_checked_program(
    request: &PublicAccountRequest,
    images: Option<&[ProgramId]>,
    wallet_config: &str,
) -> ReadResult {
    let program = account_id(&request.id).ok_or(ReadError("invalid_account_id"))?;
    checked_program(program, images, |account| {
        let response = rpc(
            &request.sequencer,
            self::wallet_config(wallet_config),
            "getAccount",
            &json!([account]),
            PROGRAM_TIME,
        )?;
        let account = serde_json::from_str::<Option<Account>>(response.result.get())
            .map_err(|_| READ_FAILED)?
            .ok_or(NO_PROGRAM)?;
        Ok(account
            .data
            .actor_state(PROGRAM_LOADER_ACCOUNT_ID)
            .as_ref()
            .to_vec())
    })
}

/// Which chain a sequencer is on, as `{chainId}` in hex: the hash of its second block. The first
/// holds only what the chain was set up with, so that two of them can share it. The second has the
/// time it was made at, and stays the same whichever node is asked. For telling notes about one
/// chain from those about another, not for trusting a node.
///
/// # Errors
/// `account_read_failed` when there is no usable answer, also from a chain with one block.
pub fn read_chain(sequencer: &str, wallet_config: &str) -> ReadResult {
    let response = rpc(
        sequencer,
        self::wallet_config(wallet_config),
        "getBlock",
        &json!([SECOND_BLOCK]),
        PROGRAM_TIME,
    )?;
    if response.jsonrpc != "2.0" || response.id != 1 {
        return Err(READ_FAILED);
    }
    let block = serde_json::from_str::<Option<String>>(response.result.get())
        .ok()
        .flatten()
        .ok_or(READ_FAILED)?;
    // A block begins with its number, the hash of the one before and its own. These 72 bytes are
    // 96 characters.
    let start = block
        .get(..96)
        .and_then(|start| STANDARD.decode(start).ok())
        .ok_or(READ_FAILED)?;
    let (number, hash) = (&start[..8], &start[40..72]);
    if number != SECOND_BLOCK.to_le_bytes() || hash.iter().all(|byte| *byte == 0) {
        return Err(READ_FAILED);
    }
    Ok(json!({ "chainId": hex::encode(hash) }))
}

/// An image ID from its 64 lowercase hexadecimal characters.
#[must_use]
pub fn image_id(value: &str) -> Option<ProgramId> {
    let bytes = account_id(value)?.into_value();
    let mut words = [0_u32; 8];
    for (word, bytes) in words.iter_mut().zip(bytes.chunks_exact(4)) {
        *word = u32::from_le_bytes(bytes.try_into().ok()?);
    }
    Some(words)
}

fn rpc(
    sequencer: &str,
    config: Option<WalletConfig>,
    method: &str,
    params: &Value,
    time: Duration,
) -> Result<AccountResponse, ReadError> {
    let endpoint = Url::parse(sequencer).map_err(|_| READ_FAILED)?;
    let client = Client::builder()
        .timeout(time)
        .redirect(Policy::none())
        .build()
        .map_err(|_| READ_FAILED)?;
    let payload = json!({"jsonrpc": "2.0", "id": 1, "method": method, "params": params});
    let response = account_query(&client, endpoint, config)?
        .json(&payload)
        .send()
        .map_err(|_| READ_FAILED)?;
    if !response.status().is_success() {
        return Err(READ_FAILED);
    }
    response.json().map_err(|_| READ_FAILED)
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct ReceiptRequest {
    pub id: String,
    pub sequencer: String,
}

/// The part of the sequencer's receipt a client needs. A reverted transaction is
/// included and its fee is charged.
#[derive(Deserialize)]
struct Receipt {
    success: bool,
    fee: ReceiptFee,
}

#[derive(Deserialize)]
struct ReceiptFee {
    fee_base: u128,
    tip: u128,
}

/// `{transactionStatus, feePaid}` of a transaction: `pending`, `applied` or `reverted`. Pending is
/// all the sequencer says about one it doesn't know, lost ones included.
///
/// # Errors
/// `invalid_transaction_id`, or `account_read_failed` when there is no usable answer.
pub fn read_receipt(request: &ReceiptRequest, wallet_config: &str) -> ReadResult {
    let hash = &request.id;
    if hash.len() != 64 || !hash.bytes().all(|byte| byte.is_ascii_hexdigit()) {
        return Err(ReadError("invalid_transaction_id"));
    }
    receipt(&rpc(
        &request.sequencer,
        self::wallet_config(wallet_config),
        "getTransactionReceipt",
        &json!([hash]),
        ANSWER_TIME,
    )?)
}

fn receipt(response: &AccountResponse) -> ReadResult {
    if response.jsonrpc != "2.0" || response.id != 1 {
        return Err(READ_FAILED);
    }
    let receipt =
        serde_json::from_str::<Option<Receipt>>(response.result.get()).map_err(|_| READ_FAILED)?;
    Ok(receipt.map_or_else(
        || json!({"transactionStatus": "pending", "feePaid": null}),
        |receipt| {
            json!({
                "transactionStatus": if receipt.success { "applied" } else { "reverted" },
                "feePaid": receipt.fee.fee_base.saturating_add(receipt.fee.tip).to_string(),
            })
        },
    ))
}

#[cfg(test)]
mod tests {
    use std::{
        io::{BufRead as _, Read as _, Write as _},
        net::TcpListener,
        thread,
    };

    use super::*;

    fn config(endpoint: &str) -> WalletConfig {
        serde_json::from_value(json!({
            "sequencer": {
                "sequencer_addr": endpoint,
                "basic_auth": {"username": "test", "password": "secret"}
            }
        }))
        .unwrap()
    }

    /// A node that answers every question with `result`.
    fn node(result: &'static str, questions: usize) -> (String, thread::JoinHandle<()>) {
        let listener = TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let address = format!("http://{}", listener.local_addr().unwrap());
        let answers = thread::spawn(move || {
            for _ in 0..questions {
                let (mut socket, _) = listener.accept().unwrap();
                let mut input = BufReader::new(&socket);
                let length = input
                    .by_ref()
                    .lines()
                    .map(Result::unwrap)
                    .take_while(|line| !line.is_empty())
                    .filter_map(|line| {
                        let (name, value) = line.split_once(':')?;
                        name.eq_ignore_ascii_case("content-length")
                            .then(|| value.trim().parse().unwrap())
                    })
                    .last()
                    .unwrap_or(0);
                let mut body = vec![0; length];
                input.read_exact(&mut body).unwrap();
                let asked = serde_json::from_slice::<Value>(&body).unwrap();
                assert_eq!(asked["method"], "getBlock");
                assert_eq!(asked["params"], json!([2]));
                let answer = format!(r#"{{"jsonrpc":"2.0","id":1,"result":{result}}}"#);
                write!(
                    socket,
                    "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: {}\r\n\r\n{answer}",
                    answer.len()
                )
                .unwrap();
            }
        });
        (address, answers)
    }

    /// How block 2 of the public testnet begins, and the same with another hash.
    const PUBLIC: &str = r#""AgAAAAAAAADs9yQrmfYcVihsAAfRMYncqHPxQvRkh6PEX33+/zcJbrVSy6ip4wXCNOSmiIlF3fbhaMTaA31BiD+HEhnTFGD68eleLqIBAAAC""#;
    const OTHER: &str = r#""AgAAAAAAAADs9yQrmfYcVihsAAfRMYncqHPxQvRkh6PEX33+/zcJbrVSy6ip4wXCNOSmiIlF3fbhaMTaA31BiD+HEhnTFGD78eleLqIBAAAC""#;

    #[test]
    fn two_nodes_of_one_chain_give_the_same_chain_and_another_chain_differs() {
        let chain = |result| {
            let (address, answers) = node(result, 1);
            let read = read_chain(&address, "NO_SUCH_SETTING").unwrap();
            answers.join().unwrap();
            read["chainId"].as_str().unwrap().to_owned()
        };
        let first = chain(PUBLIC);
        assert_eq!(
            first,
            "b552cba8a9e305c234e4a6888945ddf6e168c4da037d41883f871219d31460fa"
        );
        assert_eq!(chain(PUBLIC), first);
        assert_ne!(chain(OTHER), first);
    }

    #[test]
    fn what_is_no_second_block_names_no_chain() {
        for result in [
            "null",
            r#""""#,
            r#""AgAA""#,
            "7",
            // Block 1, and a block 2 without a hash.
            r#""AQAAAAAAAADs9yQrmfYcVihsAAfRMYncqHPxQvRkh6PEX33+/zcJbrVSy6ip4wXCNOSmiIlF3fbhaMTaA31BiD+HEhnTFGD6""#,
            r#""AgAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA""#,
        ] {
            let (address, answers) = node(result, 1);
            assert_eq!(read_chain(&address, "NO_SUCH_SETTING"), Err(READ_FAILED));
            answers.join().unwrap();
        }
    }

    #[test]
    fn credentials_require_the_same_sequencer_url() {
        let configured = "https://sample.invalid/api?zone=one";
        let canonical = Url::parse("https://SAMPLE.invalid:443/api?zone=one").unwrap();
        let client = Client::new();
        let request = |url, cfg| {
            account_query(&client, url, cfg).and_then(|req| req.build().map_err(|_| READ_FAILED))
        };
        let matched = request(canonical, Some(config(configured))).unwrap();
        assert_eq!(matched.headers()[AUTHORIZATION], "Basic test:secret");
        let login = "https://user:pass@sample.invalid/api";
        let inline = request(Url::parse(login).unwrap(), None).unwrap();
        assert_eq!(inline.headers()[AUTHORIZATION], "Basic dXNlcjpwYXNz");
        let escaped = Url::parse("https://u:p%40q@sample.invalid/api").unwrap();
        let escaped = request(escaped, None).unwrap();
        assert_eq!(escaped.headers()[AUTHORIZATION], "Basic dTpwJTQwcQ==");
        assert!(escaped.url().password().is_none());

        let user_only = Url::parse("https://user@sample.invalid/api").unwrap();
        let user_only = request(user_only, None).unwrap();
        assert!(!user_only.headers().contains_key(AUTHORIZATION));
        assert!(user_only.url().username().is_empty());

        let explicit = request(Url::parse(login).unwrap(), Some(config(login))).unwrap();
        assert_eq!(explicit.headers().get_all(AUTHORIZATION).iter().count(), 1);
        assert_eq!(explicit.headers()[AUTHORIZATION], "Basic test:secret");
        for other in [
            "http://sample.invalid/api?zone=one",
            "https://else.invalid/api?zone=one",
            "https://sample.invalid:8443/api?zone=one",
            "https://sample.invalid/other?zone=one",
            "https://sample.invalid/api?zone=two",
        ] {
            let other = request(Url::parse(other).unwrap(), Some(config(configured))).unwrap();
            assert!(!other.headers().contains_key(AUTHORIZATION));
        }
    }

    #[test]
    fn retries_ambiguous_wallet_reads_with_the_wallets_authentication() {
        let listener = TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let base = format!("http://{}", listener.local_addr().unwrap());
        let endpoint = format!("{base}/wallet");
        let request = |url: &str| PublicAccountRequest {
            id: "01".repeat(32),
            sequencer: url.to_owned(),
        };
        let server = thread::spawn(move || {
            let missing = r#"{"jsonrpc":"2.0","id":1,"result":null}"#;
            for (path, auth, status, location) in [
                ("/wallet", true, "200 OK", ""),
                ("/wallet", true, "401 Unauthorized", ""),
                ("/other", false, "401 Unauthorized", ""),
                (
                    "/wallet",
                    true,
                    "307 Temporary Redirect",
                    "Location: /other\r\n",
                ),
                ("/open", false, "200 OK", ""),
            ] {
                let (mut socket, _) = listener.accept().unwrap();
                let mut input = BufReader::new(&socket);
                let mut line = String::new();
                input.read_line(&mut line).unwrap();
                assert_eq!(line.trim_end(), format!("POST {path} HTTP/1.1"));
                let mut authorization = None;
                let mut length = 0;
                for header in input.by_ref().lines().map(Result::unwrap) {
                    if header.is_empty() {
                        break;
                    }
                    let (name, value) = header.split_once(':').unwrap();
                    if name.eq_ignore_ascii_case("authorization") {
                        authorization = Some(value.trim().to_owned());
                    } else if name.eq_ignore_ascii_case("content-length") {
                        length = value.trim().parse().unwrap();
                    }
                }
                let mut body = vec![0; length];
                input.read_exact(&mut body).unwrap();
                assert_eq!(
                    serde_json::from_slice::<Value>(&body).unwrap()["method"],
                    "getAccount"
                );
                assert_eq!(
                    authorization.as_deref(),
                    auth.then_some("Basic test:secret")
                );
                write!(
                    socket,
                    "HTTP/1.1 {status}\r\n{location}Connection: close\r\nContent-Length: {}\r\n\r\n{missing}",
                    missing.len()
                ).unwrap();
            }
        });
        let empty = json!({"exists":false,"nonce":"0","actor_states":[]});
        assert_eq!(
            read_account(&request(&endpoint), Some(config(&endpoint))).unwrap(),
            empty
        );
        let failure = ReadError("account_read_failed");
        assert_eq!(
            read_account(&request(&endpoint), Some(config(&endpoint))),
            Err(failure)
        );
        assert_eq!(
            read_account(&request(&format!("{base}/other")), Some(config(&endpoint))),
            Err(failure)
        );
        assert_eq!(
            read_account(&request(&endpoint), Some(config(&endpoint))),
            Err(failure)
        );
        assert_eq!(
            read_account(&request(&format!("{base}/open")), None).unwrap(),
            empty
        );
        server.join().unwrap();
    }

    #[test]
    fn nonces_come_by_the_id_asked_for_and_all_or_none() {
        let known = "01".repeat(32);
        let missing = "02".repeat(32);
        let listener = TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let sequencer = format!("http://{}", listener.local_addr().unwrap());
        let server = thread::spawn(move || {
            for reply in [
                r#"{"jsonrpc":"2.0","id":1,"result":{"nonce":340282366920938463463374607431768211455,"data":{"actor_states":{}}}}"#,
                r#"{"jsonrpc":"2.0","id":1,"result":null}"#,
                r#"{"jsonrpc":"2.0","id":1,"result":null}"#,
                r#"{"jsonrpc":"2.0","id":1,"error":{"code":-32000,"message":"unavailable"}}"#,
            ] {
                let (mut socket, _) = listener.accept().unwrap();
                let mut input = BufReader::new(&socket);
                let mut length = 0;
                for header in input.by_ref().lines().map(Result::unwrap) {
                    if header.is_empty() {
                        break;
                    }
                    if let Some(value) = header.to_ascii_lowercase().strip_prefix("content-length:")
                    {
                        length = value.trim().parse().unwrap();
                    }
                }
                input.read_exact(&mut vec![0; length]).unwrap();
                write!(
                    socket,
                    "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: {}\r\n\r\n{reply}",
                    reply.len()
                )
                .unwrap();
            }
        });
        let request = NoncesRequest {
            ids: vec![known.clone(), missing.clone()],
            sequencer,
        };
        // No such variable, and the wallet's own configuration is for another sequencer.
        let read = || read_nonces(&request, "SEQUENCER_READS_TEST_CONFIG");
        assert_eq!(
            read().unwrap(),
            json!({"nonces": {known: "340282366920938463463374607431768211455", missing: "0"}})
        );
        assert_eq!(read(), Err(READ_FAILED));
        server.join().unwrap();
        let invalid = NoncesRequest {
            ids: vec!["AB".repeat(32)],
            sequencer: String::new(),
        };
        assert_eq!(
            read_nonces(&invalid, ""),
            Err(ReadError("invalid_account_id"))
        );
    }

    #[test]
    fn only_a_successful_null_reply_can_represent_a_missing_account() {
        let response = serde_json::from_str(r#"{"jsonrpc":"2.0","id":1,"result":null}"#).unwrap();
        assert_eq!(
            snapshot(response).unwrap(),
            json!({"exists":false,"nonce":"0","actor_states":[]})
        );
        let present = serde_json::from_str(
            r#"{"jsonrpc":"2.0","id":1,"result":{"nonce":0,"data":{"actor_states":{}}}}"#,
        )
        .unwrap();
        assert_eq!(snapshot(present).unwrap()["exists"], true);
        for failure in [
            r#"{"jsonrpc":"2.0","id":1,"error":{"code":-32000,"message":"unavailable"}}"#,
            r#"{"jsonrpc":"2.0","id":1}"#,
        ] {
            assert!(serde_json::from_str::<AccountResponse>(failure).is_err());
        }
    }

    #[test]
    fn a_receipt_tells_pending_applied_and_reverted_apart() {
        let status = |result: &str| {
            let raw = format!(r#"{{"jsonrpc":"2.0","id":1,"result":{result}}}"#);
            receipt(&serde_json::from_str(&raw).unwrap())
        };
        let with = |success: bool| {
            status(&format!(
                r#"{{"success":{success},"fee":{{"gas_exec":1,"gas_stor":2,"fee_base":40,"tip":2,"refund":9}}}}"#
            ))
            .unwrap()
        };
        assert_eq!(status("null").unwrap()["transactionStatus"], "pending");
        assert_eq!(with(true)["transactionStatus"], "applied");
        assert_eq!(with(false)["transactionStatus"], "reverted");
        assert_eq!(with(false)["feePaid"], "42");
        // An unknown shape is a failed read, never a success.
        assert_eq!(status("{}"), Err(READ_FAILED));
    }

    #[test]
    fn preserves_large_nonces_from_existing_accounts() {
        let response = serde_json::from_str(
            r#"{"jsonrpc":"2.0","id":1,"result":{"nonce":340282366920938463463374607431768211455,"data":{"actor_states":{}}}}"#,
        ).unwrap();
        assert_eq!(
            snapshot(response).unwrap()["nonce"],
            "340282366920938463463374607431768211455"
        );
    }

    /// The smallest program there is: a RISC-V executable of one instruction.
    fn tiny_program() -> Vec<u8> {
        let half = |value: u16| value.to_le_bytes().to_vec();
        let word = |value: u32| value.to_le_bytes().to_vec();
        [
            vec![0x7f, b'E', b'L', b'F', 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0],
            [
                half(2),
                half(243),
                word(1),
                word(0x0020_0000),
                word(52),
                word(0),
                word(0),
            ]
            .concat(),
            [half(52), half(32), half(1), half(0), half(0), half(0)].concat(),
            [word(1), word(84), word(0x0020_0000), word(0x0020_0000)].concat(),
            [word(4), word(4), word(5), word(4), word(0x0000_0073)].concat(),
        ]
        .concat()
    }

    #[test]
    fn a_programs_code_is_put_together_from_its_parts_or_refused() {
        let elf = tiny_program();
        let image_id: ProgramId = ProgramBinary::new(&elf, V1COMPAT_ELF)
            .compute_image_id()
            .expect("a program")
            .into();
        let id = |byte| AccountId::new([byte; 32]);
        let part = |bytecode: &[u8], next_segment| ProgramSegment {
            bytecode: bytecode.to_vec(),
            next_segment,
        };
        let header = |image_id| ProgramHeader {
            image_id,
            program_first_segment: id(2),
            immutable: true,
        };
        let states = |header: ProgramHeader, second: ProgramSegment| {
            let states = [
                (id(1), header.to_loader_actor_state()),
                (id(2), part(&elf[..60], Some(id(3))).to_loader_actor_state()),
                (id(3), second.to_loader_actor_state()),
            ];
            if std::env::var_os("SHOW_PROGRAM").is_some() {
                println!("{states:?}");
            }
            move |account| {
                let found = states.iter().find(|(id, _)| *id == account);
                Ok(found.map(|(_, state)| state.clone()).unwrap_or_default())
            }
        };
        let read_pinned =
            |header, second, pinned| deployed_program(id(1), pinned, states(header, second));
        let read = |header, second| read_pinned(header, second, None);
        let program = read(header(image_id), part(&elf[60..], None)).expect("the program");
        let expected = hex::encode(ProgramBinary::new(&elf, V1COMPAT_ELF).encode());
        assert_eq!(program["elf"], expected);

        // Another program than the header names, a changed byte, a part that is missing.
        assert_eq!(
            read(header([7; 8]), part(&elf[60..], None)),
            Err(OTHER_PROGRAM)
        );
        let mut changed = elf[60..].to_vec();
        *changed.last_mut().expect("bytes") ^= 1;
        assert_eq!(
            read(header(image_id), part(&changed, None)),
            Err(OTHER_PROGRAM)
        );
        assert_eq!(
            read(header(image_id), part(&elf[60..], Some(id(4)))),
            Err(NO_PROGRAM)
        );
        // A node that serves another program, with a header that fits it.
        let known = Some([7; 8]);
        assert_eq!(
            read_pinned(header(image_id), part(&elf[60..], None), known),
            Err(NOT_PINNED)
        );
        let pinned = read_pinned(header(image_id), part(&elf[60..], None), Some(image_id));
        assert_eq!(pinned.expect("the program")["pinned"], true);
        assert_eq!(program["pinned"], false);
        // Of several builds one is enough, and none known means none is taken.
        let read_of = |images: &[ProgramId]| {
            deployed_program_of(
                id(1),
                images,
                states(header(image_id), part(&elf[60..], None)),
            )
        };
        let one = read_of(&[[7; 8], image_id]).expect("the program");
        assert_eq!(
            (&one["elf"], &one["pinned"]),
            (&program["elf"], &json!(true))
        );
        for others in [&[][..], &[[7; 8], [8; 8]][..]] {
            assert_eq!(read_of(others), Err(NOT_PINNED));
        }
        let text = program["imageIdHex"].as_str().expect("text");
        assert_eq!(super::image_id(text), Some(image_id));
        // Parts in a circle end.
        assert_eq!(
            read(header(image_id), part(&elf[60..], Some(id(2)))),
            Err(OTHER_PROGRAM)
        );
    }

    #[test]
    #[ignore = "needs a network: SEQUENCER and PROGRAM, in hexadecimal"]
    fn reads_a_deployed_program_from_a_network() {
        let request = PublicAccountRequest {
            id: env::var("PROGRAM").unwrap(),
            sequencer: env::var("SEQUENCER").unwrap(),
        };
        let read = read_program(&request, None, "NO_WALLET_CONFIG").unwrap();
        println!(
            "{} {}",
            read["imageIdHex"],
            read["elf"].as_str().unwrap().len() / 2
        );
    }
}
