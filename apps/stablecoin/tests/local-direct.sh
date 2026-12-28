#!/usr/bin/env bash
# Sends a mint or a withdrawal straight to the program on a chain that local-chain.sh
# started, past every check in the app and the module, to see what the program itself says:
#
#     WORK_DIR=<the chain's> local-direct.sh mint <position owner> <stablecoin holding> <amount>
#     WORK_DIR=<the chain's> local-direct.sh withdraw <position owner> <collateral holding> <amount> <vault>
#
# FEE_PAYER pays for it, by default the account that pays everything on this chain. The
# app pays from the same one, and only one transaction of an account can wait for a block.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
export RISC0_DEV_MODE=1 LEE_WALLET_HOME_DIR="$WORK_DIR/wallet" LEE_WALLET_PASSWORD=e2e
FEE_PAYER="${FEE_PAYER:-$(sed -n 's/.*Fee payer: \([1-9A-HJ-NP-Za-km-z]*\).*/\1/p' "$WORK_DIR/chain.txt")}"
manifest() { jq -r ".$1" "$WORK_DIR/deployment.json"; }
PROGRAM="$(manifest stablecoinProgramId)"
TOKEN="$(manifest tokenProgramId)"

operation="$1" owner="$2" to="$3" amount="$4"
case "$operation" in
  mint) message=generate-debt
    actors=(--actor "$(manifest stablecoinDefinition)@$TOKEN" --actor "$(manifest surplusHolding)@$TOKEN") ;;
  withdraw) message=withdraw-collateral
    actors=(--actor "$5@$TOKEN") ;;
  *) echo "unknown operation: $operation" >&2; exit 2 ;;
esac
exec spel --idl "$REPO_ROOT/artifacts/stablecoin-idl.json" --program "$PROGRAM" --fee-payer "$FEE_PAYER" send \
  --root "$owner" --signer "$owner" --no-auto-actors --actor "$(manifest engine)@$PROGRAM" \
  --actor "$(manifest clock)" "${actors[@]}" --actor "$to@$TOKEN" \
  -- "$message" --to "$to" --amount "$amount"
