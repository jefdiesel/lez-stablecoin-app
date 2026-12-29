#!/usr/bin/env bash
# Has the stability fee accrued on a chain that local-chain.sh started, as anybody can. After
# seven days without it the fee stands still, and this starts it again:
#
#     WORK_DIR=<the chain's> local-accrue.sh
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
export RISC0_DEV_MODE=1 LEE_WALLET_HOME_DIR="$WORK_DIR/wallet" LEE_WALLET_PASSWORD=e2e
FEE_PAYER="${FEE_PAYER:-$(sed -n 's/.*Fee payer: \([1-9A-HJ-NP-Za-km-z]*\).*/\1/p' "$WORK_DIR/chain.txt")}"
manifest() { jq -r ".$1" "$WORK_DIR/deployment.json"; }
TOKEN="$(manifest tokenProgramId)"
exec spel --idl "$REPO_ROOT/artifacts/stablecoin-idl.json" --program "$(manifest stablecoinProgramId)" \
  --fee-payer "$FEE_PAYER" send --root "$(manifest engine)" --no-auto-actors --actor "$(manifest clock)" \
  --actor "$(manifest stablecoinDefinition)@$TOKEN" --actor "$(manifest surplusHolding)@$TOKEN" \
  -- accrue-stability-fee
