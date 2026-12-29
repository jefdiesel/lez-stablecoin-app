# One loan on the public testnet

On 29 December 2026 (UTC) this app took one loan from opening to closing on the public Logos testnet (`https://testnet.lez.logos.co`), against Logos's own stablecoin program there. It took 11 transactions in blocks 34000 to 34025, about 34 minutes and 14,802,984 units in fees. None reverted and none was sent twice.

The first three transactions prepared the wallet and were sent from the command line. The other eight were sent by the app, running in headless Basecamp 0.4.2 and driven by [`tests/loan.mjs`](tests/loan.mjs).

![The position after minting, on the testnet](docs/testnet-mint.png)

## The loan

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

## What this does not show

- It is one loan by one public account. Private accounts are not supported.
- The testnet's price feed was 24 days old and the redemption price had paused. The app says so in both pictures. So the ratio was not tested here against a moving price.
- The network paused during the mint, which took almost six minutes. Longer pauses, outages and restarts were tested on local chains only.
- Logos can upgrade or freeze this program. Its ImageID was the same before and after: `8c9650e0e08df96c4470b12ed7d2e84cde20eac5b429a8316beab99811ec8243`.
- The tokens have no value.

## Accounts

| | Address |
|---|---|
| Stablecoin program (Logos's) | `6nAHoNcC2DJhWKXe8zSx7uZHiM2XmavNN4jZPTE43d8X` |
| Token program (Logos's) | `FWX7CEBW3fkYDYgrJUVvuhDgEP1XEk7QmnVkAjAbaK2Y` |
| Position | `Ht9eshmcvCJjgJbnQLZU8YJcDHYpNMBbj1XB1JuJ1F84` |
| Collateral account | `HaatNvgUY7QtcZdrKB44DUtBjeAScRp6vkVXutWTuzat` |
| Stablecoin account | `9UCEknBAH94p9rqPdEJHQjhpkbWLu4rFns8Vxp99zWca` |
| Fee payer | `21XMoMHttn2Cvm1ic57AwrZrM85HT9MNXxFi3JKT5NnW` |

[`docs/testnet-loan.json`](docs/testnet-loan.json) has the balances read from the chain after each action.

## Check a transaction

```sh
curl -s https://testnet.lez.logos.co -H 'content-type: application/json' \
  -d '{"jsonrpc":"2.0","id":1,"method":"getTransactionReceipt","params":["3124f385183cacccc3c79c48db7ce12634a689c5bb57ebb9713ec32203aef4b1"]}'
```

`getTransaction` with the same parameter gives the transaction and its block. A testnet reset would remove all of this.
