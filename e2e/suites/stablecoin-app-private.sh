#!/usr/bin/env bash
# The stablecoin app in Basecamp, from private accounts: collateral and the network's token move to
# private accounts, a position is opened, changed and closed from them, and nothing stays on a
# public account. apps/stablecoin/tests/private.mjs clicks through it and compares each result with
# the chain. The proofs are stand-ins (RISC0_DEV_MODE=1): this tests the steps, not the proving.
# How to run it, and its settings: stablecoin-app.sh.
#
# Programs: token twap_oracle stablecoin
set -euo pipefail

source "$(dirname "${BASH_SOURCE[0]}")/../lib/common.sh"
e2e_init cargo nix node

tests=private.mjs
export PRIVATE_COLLATERAL="${PRIVATE_COLLATERAL:-900000000}" PRIVATE_MINT="${PRIVATE_MINT:-100000000}"
source "$(dirname "${BASH_SOURCE[0]}")/../lib/stablecoin-app.sh"
