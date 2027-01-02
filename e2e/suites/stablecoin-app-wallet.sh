#!/usr/bin/env bash
# Making a wallet in the stablecoin app, cut off where it hurts: Basecamp is killed with the new
# recovery phrase on the screen, a second Basecamp comes to the same folder meanwhile, and a restore is
# killed while it searches. A wallet whose phrase nobody confirmed must say so and not open by
# itself, nothing may be written over, and a restore must say that it wasn't finished and get to
# the end the next time. apps/stablecoin/tests/phrase.mjs clicks through each part.
# How to run it, and its settings: stablecoin-app.sh.
#
# Programs: token twap_oracle stablecoin
set -euo pipefail

source "$(dirname "${BASH_SOURCE[0]}")/../lib/common.sh"
e2e_init cargo nix node

# Read by the next file: no journey over the protocol's own wallet.
# shellcheck disable=SC2034
tests=""
source "$(dirname "${BASH_SOURCE[0]}")/../lib/stablecoin-app.sh"

# A published test vector of BIP-39.
export RESTORE_PHRASE="legal winner thank year wave sausage worth useful legal winner thank yellow"
first_port="$port"

# new_folder <name>: a computer without a wallet
new_folder() {
  here="$work/$1"
  mkdir -p "$here/wallet"
  cp "$chain/wallet/wallet_config.json" "$here/wallet/"
}
part() { PHRASE_PART="$1" journey phrase.mjs "$here/wallet"; }
# What the wallet in the folder holds. Its file alone says nothing: an open wallet saves it again.
accounts() {
  LEE_WALLET_HOME_DIR="$here/wallet" wallet account list </dev/null 2>/dev/null \
    | grep -oE '(Public|Private)/[1-9A-HJ-NP-Za-km-z]{32,}' | sort
}
restart() {
  stop_basecamp
  start_basecamp "$here" "$here/wallet"
}
# As in a power cut: nothing gets a chance to tidy up.
cut() {
  end_tree "$basecamp_pid"
  wait "$basecamp_pid" 2>/dev/null || true
  start_basecamp "$here" "$here/wallet"
}

echo "# Killed with the phrase on the screen, then another wallet in its place"
new_folder replaced
start_basecamp "$here" "$here/wallet"
part make
cut
part said
cut
part replace
restart
part ready
stop_basecamp

echo "# Killed with the phrase on the screen, then opened by who has the words"
new_folder opened
start_basecamp "$here" "$here/wallet"
part make
cut
part open
restart
part ready
stop_basecamp

echo "# A second Basecamp while the phrase is on the screen of the first"
new_folder shared
start_basecamp "$here" "$here/wallet"
part make
first_pid="$basecamp_pid"
made="$(accounts)"
[ -n "$made" ] || { echo "the first wallet has no accounts to compare" >&2; exit 1; }
port=$((first_port + 1))
export QML_INSPECTOR_PORT="$port"
start_basecamp "$work/beside" "$here/wallet"
part beside || { end_tree "$first_pid"; exit 1; }
stop_basecamp
basecamp_pid="$first_pid"
port="$first_port"
export QML_INSPECTOR_PORT="$port"
[ "$made" = "$(accounts)" ] || { echo "another wallet is in the place of the first" >&2; exit 1; }
stop_basecamp

echo "# Killed while a restore searches"
new_folder restored
start_basecamp "$here" "$here/wallet"
part half
cut
part again
restart
part ready
stop_basecamp
node "$repo_root/apps/stablecoin/tests/leaks.mjs" "$here" "$output"
