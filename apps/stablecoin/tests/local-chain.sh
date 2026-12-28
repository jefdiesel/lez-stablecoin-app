#!/usr/bin/env bash
# A local chain with the real programs, for the UI tests and for trying the app: a
# standalone LEZ sequencer on 127.0.0.1:3040 in RISC Zero dev mode, a throwaway wallet
# that holds the collateral token, and the deployed stablecoin, token and oracle programs.
#
#     LEZ_DIR=<logos-execution-zone> WORK_DIR=<empty folder> apps/stablecoin/tests/local-chain.sh
#
# Needs what e2e/README.md lists, and STABLECOIN_BIN, TWAP_BIN and TOKEN_BIN when the
# program binaries aren't in target/guest. It writes $WORK_DIR/basecamp.env, the variables
# to start Basecamp with, then keeps the chain running until it is interrupted.
#
# FEE_PER_MS, MAXIMUM_PRICE_AGE_MS, MINIMUM_DEBT and DEBT_CEILING change the protocol.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
export REPO_ROOT
# shellcheck source=../../../e2e/lib/chain.sh
. "$REPO_ROOT/e2e/lib/chain.sh"

chain_init
chain_start

account() {
  wallet account new public 2>&1 | sed -n 's|.*account_id Public/\([1-9A-HJ-NP-Za-km-z]*\).*|\1|p' | head -n1
}
STABLECOIN_ADMIN="$(account)"
STABLECOIN_ORACLE_SOURCE="$(account)"
COLLATERAL_DEFINITION="$(account)"
COLLATERAL_HOLDING="$(account)"
export STABLECOIN_ADMIN STABLECOIN_ORACLE_SOURCE COLLATERAL_DEFINITION COLLATERAL_HOLDING
export COLLATERAL_SUPPLY="${COLLATERAL_SUPPLY:-50000000000}"
export STABLECOIN_MINIMUM_DEBT_AMOUNT="${MINIMUM_DEBT:-1000}"
export STABLECOIN_DEBT_CEILING="${DEBT_CEILING:-100000000000}"
export STABLECOIN_MAXIMUM_ORACLE_PRICE_AGE_MS="${MAXIMUM_PRICE_AGE_MS:-86400000}"
[ -z "${FEE_PER_MS:-}" ] || export STABLECOIN_STABILITY_FEE_PER_MS="$FEE_PER_MS"
export STABLECOIN_MANIFEST_OUT="$WORK_DIR/deployment.json"

chain_log "Deploying the programs (a few minutes)..."
chain_step deploy bash "$REPO_ROOT/scripts/deploy-stablecoin.sh"
jq . "$STABLECOIN_MANIFEST_OUT"

manifest() { jq -r "$1" "$STABLECOIN_MANIFEST_OUT"; }
cat >"$WORK_DIR/basecamp.env" <<ENV
STABLECOIN_PROGRAM_ID=$(manifest .stablecoinProgramId)
TWAP_ORACLE_PROGRAM_ID=$(manifest .twapOracleProgramId)
TOKEN_PROGRAM_ID=$(manifest .tokenProgramId)
STABLECOIN_SEQUENCER_RPC_URL=http://127.0.0.1:3040
LEE_WALLET_HOME_DIR=$LEE_WALLET_HOME_DIR
RISC0_DEV_MODE=1
ENV
chain_log "Ready. Start Basecamp with $WORK_DIR/basecamp.env; the wallet password is $LEE_WALLET_PASSWORD."
echo "Fee payer: $FEE_PAYER" >"$WORK_DIR/chain.txt"
echo ready >"$WORK_DIR/status"
wait "$SEQ_PID"
