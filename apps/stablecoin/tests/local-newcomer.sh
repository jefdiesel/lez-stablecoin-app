#!/usr/bin/env bash
# A second wallet for newcomer.mjs, on a chain that local-chain.sh started: it has the
# network fee and collateral, but never held the stablecoin.
#
#     WORK_DIR=<the chain's> local-newcomer.sh <new empty folder>
#
# It writes <folder>/basecamp.env, the variables to start Basecamp with. The two accounts
# get throwaway keys that the chain's wallet has as well, because an account only comes into
# being on the network when its own key signs for it, and that wallet pays.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
mkdir -p "$1"
FOLDER="$(cd "$1" && pwd)"
[ -z "$(ls -A "$FOLDER")" ] || { echo "not empty: $FOLDER" >&2; exit 2; }
export RISC0_DEV_MODE=1 LEE_WALLET_PASSWORD=e2e
CHAIN_WALLET="$WORK_DIR/wallet"
NEW_WALLET="$FOLDER/wallet"
FEE_PAYER="$(sed -n 's/.*Fee payer: \([1-9A-HJ-NP-Za-km-z]*\).*/\1/p' "$WORK_DIR/chain.txt")"
manifest() { jq -r ".$1" "$WORK_DIR/deployment.json"; }
TOKEN="$(manifest tokenProgramId)"
COLLATERAL="$(manifest collateralDefinition)"
FROM="$(manifest collateralHolding)"

import() {
  LEE_WALLET_HOME_DIR="$1" wallet account import public --secret "$2" 2>&1 \
    | sed -n 's|.*Imported public account Public/\([1-9A-HJ-NP-Za-km-z]*\).*|\1|p' | tail -n1
}
account() {
  local key id
  key="$(openssl rand -hex 32)"
  id="$(import "$NEW_WALLET" "$key")"
  [ -n "$id" ] && [ "$(import "$CHAIN_WALLET" "$key")" = "$id" ] || { echo "no account" >&2; return 1; }
  printf '%s' "$id"
}
token() {
  LEE_WALLET_HOME_DIR="$CHAIN_WALLET" spel --idl "$REPO_ROOT/artifacts/token-idl.json" --program "$TOKEN" \
    --fee-payer "$FEE_PAYER" send --no-auto-actors "$@"
}

mkdir -p "$NEW_WALLET"
cp "$CHAIN_WALLET/wallet_config.json" "$NEW_WALLET/"
PAYER="$(account)"
HOLDING="$(account)"
LEE_WALLET_HOME_DIR="$CHAIN_WALLET" wallet auth-transfer send \
  --from "Public/$FEE_PAYER" --to "Public/$PAYER" --amount 5000000000
token --root "$HOLDING" --signer "$HOLDING" --actor "$COLLATERAL@$TOKEN" \
  -- initialize-holding --definition "$COLLATERAL"
token --root "$FROM" --signer "$FROM" --actor "$HOLDING@$TOKEN" \
  -- transfer --to "$HOLDING" --amount 500000
sed "s|^LEE_WALLET_HOME_DIR=.*|LEE_WALLET_HOME_DIR=$NEW_WALLET|" "$WORK_DIR/basecamp.env" >"$FOLDER/basecamp.env"
echo "Ready. Start Basecamp with $FOLDER/basecamp.env; the wallet password is $LEE_WALLET_PASSWORD."
