# On the public testnet

Two runs against Logos's own stablecoin: [one loan from public accounts](#one-loan-from-public-accounts) in
December 2026, and [one position from private accounts](#one-position-from-private-accounts) in January 2027.

## One loan from public accounts

On 29 December 2026 (UTC) this app took one loan from opening to closing on the public Logos testnet (`https://testnet.lez.logos.co`), against Logos's own stablecoin program there. It took 11 transactions in blocks 34000 to 34025, about 34 minutes and 14,802,984 units in fees. None reverted and none was sent twice.

The first three transactions prepared the wallet and were sent from the command line. The other eight were sent by the app, running in headless Basecamp 0.4.2 and driven by [`tests/loan.mjs`](tests/loan.mjs).

![The position after minting, on the testnet](docs/testnet-mint.png)

### The loan

| Action | After it | Block | Fee | Transaction |
|---|---|---|---|---|
| Claim 10,000 collateral from the faucet | 10,000 collateral | 34000 | 1,856,720 | `f1a2c26d2a08f2789831bd68ca091bcc92903a57c9e85350fa20831b1092313a` |
| Create the stablecoin account | empty account | 34002 | 339,720 | `ea440e72c3427488731e33fc67fb183cda8384d03cc07e8949564d25178c36b3` |
| Swap 1 collateral for stablecoins | 0.987158 stablecoins | 34005 | 1,628,784 | `30b16986ea3544aafbf57811818f1283304ee19b37b66389f5ef36af8e856cb7` |
| Open a position with 600 collateral | 600 locked | 34007 | 1,312,280 | `1a719fefd5a0570420092b0e73e8cc045014fec5d7dec563e7df9888ef1f7c1f` |
| Mint 200 | 200 owed | 34009 | 1,981,280 | `a5dad0c42c1478967d91f370db8f5014a05f0cf12154dd0d29adbdbf212f6e4f` |
| Deposit 60 | 660 locked | 34014 | 585,384 | `0a9018bcc32562f942feab5f2e3bad54548dc1fdc3dd38494582219115f6692d` |
| Repay 50 | about 150 owed | 34016 | 2,257,280 | `a7a0e032ac95f38b56fc0c4fa292edc7453d8fafb81e04bc83ff6ac2ca4f4ce6` |
| Withdraw 100 | 560 locked | 34018 | 1,669,136 | `b3f6d314f2377c8890cb9cb4686a08deb3481d56c1b6b040901b7fc3d6222192` |
| Close: repay the whole debt | nothing owed | 34021 | 2,193,288 | `2db8784056797d9095ff41662734aedfa5fa63de0010712569293fae5cfeb47e` |
| Close: return the collateral | 560 back in the wallet | 34022 | 830,056 | `cd13aa14c9be8ffbe0eb00bb28797181cc0d1ca7ea8674d11abc073cbf1e7dfc` |
| Close: close the position | position gone | 34025 | 149,056 | `3124f385183cacccc3c79c48db7ce12634a689c5bb57ebb9713ec32203aef4b1` |

The wallet ended with 9,999 collateral, which is the 10,000 it claimed minus the 1 it swapped, and with 0.986847527514562578 stablecoins. Closing burned 150.000310506882498720 stablecoins to clear a debt of 150 and its stability fee.

![Repay and close, done in three transactions](docs/testnet-close.png)

### What this does not show

- It is one loan by one public account. The run from private accounts is below.
- The testnet's price feed was 24 days old and the redemption price had paused. The app says so in both pictures. So the ratio was not tested here against a moving price.
- The network paused during the mint, which took almost six minutes. Longer pauses, outages and restarts were tested on local chains only.
- Logos can upgrade or freeze this program. Its ImageID was the same before and after: `8c9650e0e08df96c4470b12ed7d2e84cde20eac5b429a8316beab99811ec8243`.
- The tokens have no value.

### Accounts

| | Address |
|---|---|
| Stablecoin program (Logos's) | `6nAHoNcC2DJhWKXe8zSx7uZHiM2XmavNN4jZPTE43d8X` |
| Token program (Logos's) | `FWX7CEBW3fkYDYgrJUVvuhDgEP1XEk7QmnVkAjAbaK2Y` |
| Position | `Ht9eshmcvCJjgJbnQLZU8YJcDHYpNMBbj1XB1JuJ1F84` |
| Collateral account | `HaatNvgUY7QtcZdrKB44DUtBjeAScRp6vkVXutWTuzat` |
| Stablecoin account | `9UCEknBAH94p9rqPdEJHQjhpkbWLu4rFns8Vxp99zWca` |
| Fee payer | `21XMoMHttn2Cvm1ic57AwrZrM85HT9MNXxFi3JKT5NnW` |

[`docs/testnet-loan.json`](docs/testnet-loan.json) has the balances read from the chain after each action.

## One position from private accounts

On 1 January 2027 the app opened a position from private accounts, a new wallet made from the recovery phrase alone
found it again, and that wallet closed it. Every step that touches a private account had a real proof. It took
23 transactions, 102,997,844 units in fees. None reverted and none was sent twice. One of them, a
transfer to a second private account, was preparation by hand and no part of the app's closing.

**It ran on the code before the last fixes.** The opening and the recovery used commit `c6f4edc`, the closing `7c22b5d`.
Later commits change how programs are checked before a proof, who pays when something moves to private, how new
accounts are chosen, and how wallets are created and restored. Those were tested on local chains only.

| Step | Block | Fee | Transaction |
|---|---|---|---|
| Move the network's token to private | 38242 | 5,163,400 | `08c33472a5a21c5ea7f7e0781a91e499993f92023499ea7eab4e1b8826f72be1` |
| Make a private account for collateral | 38263 | 5,308,384 | `d20a4a0224f0fa90f54d091bb438a843318ba2e1076d61a60a8a936c3737d73a` |
| Move 9,999 collateral to private | 38269 | 5,293,696 | `a5195642c45e27a9fec5a4dd46291ffd50d888217683fae35ffb9e3ca540b50c` |
| Make a private account for stablecoins | 38302 | 5,308,544 | `9b5a0318c07662f6e9d74040987f9af87415cf58a3ef72dc9a1892a29e4b6ee9` |
| Move the stablecoins to private | 38310 | 5,769,618 | `b5acc00febbe2c00d6511d3fa280e876b2ddb4912fadf22479d3b9d48e428683` |
| Open: fees to the position's account | 38316 | 5,180,288 | `1da4ef131c59f7d662c890e521f1eec78b218e9d594dda3b19fcfe9fe8ff6a15` |
| Open: its token account (no proof) | 38320 | 337,592 | `24580e4e9de20de9dc9c0716fa4a2f61dddfc39fd2c15ec9d7d9cce86a984ac7` |
| Open: collateral to it | 38329 | 5,275,680 | `8bc5fbb74343dafb18097419044c0bd5498aea0b02a460b00c8f829c4d844812` |
| Open: the position (no proof) | 38332 | 1,317,664 | `62a988e32738bb75ed486fb18ec07b43d96ad7dad4bc331e3bf556068e4a9a87` |
| Open: a private account for its stablecoins | 38339 | 5,290,920 | `5ef7f5b5f2eebf14eb7a0b695b044bd655143723dc4a732e5aac7347c3ea3128` |
| Open: mint | 38346 | 7,167,488 | `197672ab6542ca77a8c0b00b556dce8e9f05185f8039769bfde666b4812bd77e` |
| By hand: 11,000,000 to a second private account | 38473 | 5,163,400 | `2ad0fedb87009b2be49a3b84080bfa3532cf2eea28b09b41fbe5f554b4c8407b` |
| Close: fees to the position's account | 38485 | 5,180,024 | `caf485c32bfd412da8f0a830f9f0a69f4360c1a3c938c3249bb0aceaaff3790d` |
| Close: an account to repay from (no proof) | 38486 | 339,720 | `45011f4bf36eb5dd1b2623fea9639e0fff62a558ac11ce0f11b1987916946e3e` |
| Close: stablecoins to it | 38489 | 5,275,680 | `2ba820f37a4ab4a1b43a575f5d2aeabec81eb0ace3c2613997ccf49b94dc9b8c` |
| Close: stablecoins to it, from a second account | 38493 | 5,275,672 | `217a0a2775208bd8f53c28387c8fe324847782647ba7384ab992c02e94849f5f` |
| Close: repay (no proof) | 38494 | 2,318,504 | `51d9c9f22b58a2ab56425c4b2bd4f939808739648a1e9f77cd25572d7aedeadb` |
| Close: a private account for the collateral | 38499 | 5,716,136 | `4edad63197b6044aeeac05fd6df2c6440a9228489aa37bbfa1c718b8897f9d13` |
| Close: withdraw the collateral to it | 38504 | 6,401,754 | `a081aa242edc6284cd56875785fe554c0a003cdbc0d8cd6fe247116dd81497ee` |
| Close: the position (no proof) | 38507 | 147,352 | `954f8976734803c087d09a90044164dd7d73ca371778b971061bed299a47b15c` |
| Close: a private account for spare stablecoins | 38515 | 5,290,920 | `0ffc0635712163b352e5e3a360cd47eb2965b1111f58c5bed8fa27707e122ce8` |
| Close: spare stablecoins back | 38523 | 5,294,384 | `346bffbf7e89bb39a953a1893a006463bdd72d4446203ffcab8c455a3cd0878f` |
| Close: spare fees back | 38572 | 5,181,024 | `c87eb237705e06a7311c951547a3fa68026545847df38b40d1e590c4f55ff576` |

Afterwards the wallet had its 9,999 collateral back on a private account.

### Shown and paid

| | Shown before | Paid |
|---|---|---|
| Move the network's token to private | 5,163,400 | 5,163,400 |
| Move the collateral to private (2) | 10,360,048 | 10,602,080 |
| Move the stablecoins to private (2) | 10,360,048 | 11,078,162 |
| Open, the last five after an interruption | 23,235,300 | 19,389,344 |
| Close, 11 transactions | 50,532,694, at most 108,165,266 | 46,421,170 |

The first two versions of the page named an estimate only. Since `7c22b5d` it also names the most it can be.

### How long it took

The proofs ran on a Mac with an M4 chip and 16 GB of memory. The longest actions: opening 45 minutes with its
interruption, closing 60 minutes for ten of the eleven steps. Part of that was waiting, because the public server was often
minutes behind. The search for the accounts of the phrase took about 9 minutes.

### What went wrong

- **Two stops before the opening were faults in this app.** A move to private was refused with "read the notice first",
  and that notice was on another page. Nothing was sent. Fixed in `8249aa4`.
- **The first try to close was refused for its fees, also a fault in this app.** It counted the steps without a proof far too
  high, and let only one private account pay. Nothing was sent. Fixed before the closing, in `7c22b5d`.
- **The last step took two tries.** The test's own guard ended Basecamp during its proof. Nothing had been sent. Forty
  minutes later "Closing isn't finished" on the page made the proof again and sent it, once.
- **The app said "No confirmation yet" for that last transaction, while the chain had taken it.** The test had paused
  the wallet for three minutes. The run ended there, so it doesn't show whether the app would have found the result.
  Since then time asleep doesn't count as silence of the network any more.

### What this does not show

- It is one position in one wallet, and the tokens have no value.
- With a single private account, some of the network's token stays on the position's public account after a
  closing: nobody else can pay for the last step. Here a second account had been filled by hand first.
- A closing with less than that is shown in tests only, not here.

## Check a transaction

```sh
curl -s https://testnet.lez.logos.co -H 'content-type: application/json' \
  -d '{"jsonrpc":"2.0","id":1,"method":"getTransactionReceipt","params":["3124f385183cacccc3c79c48db7ce12634a689c5bb57ebb9713ec32203aef4b1"]}'
```

`getTransaction` with the same parameter gives the transaction and its block. A testnet reset would remove all of this.
