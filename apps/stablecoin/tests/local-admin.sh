#!/usr/bin/env bash
# Changes the protocol on a chain that local-chain.sh started, to see how the app reacts:
#
#     WORK_DIR=<the chain's> local-admin.sh freeze
#     WORK_DIR=<the chain's> local-admin.sh unfreeze
#     WORK_DIR=<the chain's> local-admin.sh set-minimum-collateralization-ratio --new-ratio <x 10^27>
#     WORK_DIR=<the chain's> local-admin.sh set-timing-parameters \
#         --minimum-milliseconds-between-rate-updates <ms> --maximum-oracle-price-age-milliseconds <ms>
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
MANIFEST="$WORK_DIR/deployment.json"
export RISC0_DEV_MODE=1 LEE_WALLET_HOME_DIR="$WORK_DIR/wallet" LEE_WALLET_PASSWORD=e2e
# By default LEZ's local genesis account, which pays every other fee on this chain too.
FEE_PAYER="${FEE_PAYER:-$(sed -n 's/.*Fee payer: \([1-9A-HJ-NP-Za-km-z]*\).*/\1/p' "$WORK_DIR/chain.txt")}"

manifest() { jq -r ".$1" "$MANIFEST"; }
PROGRAM="$(manifest stablecoinProgramId)"
ADMIN="$(manifest admin)"
exec spel --idl "$REPO_ROOT/artifacts/stablecoin-idl.json" --program "$PROGRAM" --fee-payer "$FEE_PAYER" send \
  --root "$ADMIN" --signer "$ADMIN" --no-auto-actors --actor "$(manifest engine)@$PROGRAM" -- "$@"
