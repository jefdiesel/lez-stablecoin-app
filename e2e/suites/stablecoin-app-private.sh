#!/usr/bin/env bash
# The stablecoin app in Basecamp, from private accounts: collateral and the network's token move to
# private accounts, a position is opened, changed and closed from them, and nothing stays on a
# public account. apps/stablecoin/tests/private.mjs clicks through it and compares each result with
# the chain. Then a second Basecamp that knows nothing restores the wallet from its recovery phrase
# in the app and must find the same position and close it, and nothing it wrote may hold two neighbouring words
# of the phrase. The phrase is a published test vector of BIP-39. The proofs are stand-ins
# (RISC0_DEV_MODE=1): this tests the steps, not the proving.
# How to run it, and its settings: stablecoin-app.sh.
#
# Programs: token twap_oracle stablecoin
set -euo pipefail

source "$(dirname "${BASH_SOURCE[0]}")/../lib/common.sh"
e2e_init cargo nix node

# A wallet of that phrase instead of a random one. The chain is young, so this is quick.
export RESTORE_PHRASE="legal winner thank year wave sausage worth useful legal winner thank yellow"
known="$work/known"
mkdir -p "$known"
cp "$LEE_WALLET_HOME_DIR/wallet_config.json" "$known/"
genesis="$(sed -n 's/^LEZ_DEBUG_GENESIS_SECRET="\([0-9a-f]*\)".*/\1/p' "$repo_root/e2e/lib/chain.sh")"
export LEE_WALLET_HOME_DIR="$known"
echo "$RESTORE_PHRASE" | wallet restore-keys --yes --depth 3 >"$log" 2>&1 \
  || { echo "the test wallet could not be made" >&2; exit 1; }
wallet account import public --secret "$genesis" >"$log" 2>&1 || { cat "$log" >&2; exit 1; }
# e2e/run.sh deployed a stablecoin whose key is in the other wallet, and only that key initializes
# it. This wallet deploys one of its own.
unset STABLECOIN_PROGRAM STABLECOIN_PROGRAM_BIN

tests=private.mjs
export PRIVATE_COLLATERAL="${PRIVATE_COLLATERAL:-900000000}" PRIVATE_MINT="${PRIVATE_MINT:-100000000}"
source "$(dirname "${BASH_SOURCE[0]}")/../lib/stablecoin-app.sh"

# end_tree <pid>: ends a process and everything below it at once, also when it is stopped.
end_tree() {
  local child
  for child in $(pgrep -P "$1" 2>/dev/null); do end_tree "$child"; done
  kill -KILL "$1" 2>/dev/null || true
}

echo "# A laptop that sleeps while a transaction is on its way"
export STABLECOIN_E2E_BASECAMP_PID="$basecamp_pid"
PRIVATE_PART=asleep journey private.mjs "$chain/wallet"
PRIVATE_PART=cut journey private.mjs "$chain/wallet"
# Stopped as it is, it can't end by itself.
end_tree "$basecamp_pid"
wait "$basecamp_pid" 2>/dev/null || true
start_basecamp "$work/first" "$chain/wallet"
PRIVATE_PART=woken journey private.mjs "$chain/wallet"

echo "# A new computer that has only the phrase"
RESTORE_PART=keep journey restore.mjs "$chain/wallet"
stop_basecamp
fresh="$work/fresh"
mkdir -p "$fresh/wallet"
cp "$known/wallet_config.json" "$fresh/wallet/"
start_basecamp "$fresh" "$fresh/wallet"
RESTORE_PART=find journey restore.mjs "$fresh/wallet"
stop_basecamp
# The restore asked the node through an address that is gone now. Nothing may still name it.
if grep -rlaF "/logos-restore-" "$fresh"; then echo "the files above name the address of the restore" >&2; exit 1; fi
start_basecamp "$fresh" "$fresh/wallet"
RESTORE_PART=reopen journey restore.mjs "$fresh/wallet"
# The phrase gives back control, not only the view: the position closes from here.
PRIVATE_PART=close journey private.mjs "$fresh/wallet"
stop_basecamp
# Basecamp's own log is in $output; what a crash would leave is under the folder's home.
node "$repo_root/apps/stablecoin/tests/leaks.mjs" "$fresh" "$output"
