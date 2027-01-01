#!/usr/bin/env bash
# Others act on a local chain that has RFP-014's programs, for liquidated.mjs. The chain is made by
# that branch's apps/liquidation/tests/local-chain.sh <app>, and its helpers are used here.
#
#   REPO_014=<checkout of RFP-014> WORK_DIR=<that script's folder> APP=<app> local-liquidated.sh <action>
#
#   give <account> <amount>      carol sends collateral to an account that can hold it
#   liquidate <position> [<n>]   APP's rival liquidates it, into its auction n (0 if not given)
#   bid <position> <amount> [<n>]   the rival bids stablecoins on that auction
#   auction <position> [<n>]     the auction as the chain has it, as JSON
#   price                        publishes the source's price anew: six hours later it is too old
#                                to liquidate anything
set -euo pipefail

: "${REPO_014:?}" "${WORK_DIR:?}" "${APP:=a}"
# shellcheck disable=SC1091
. "$WORK_DIR/state.sh"
REPO_ROOT="$REPO_014" run_id=lq
export RISC0_DEV_MODE=1 LEE_WALLET_HOME_DIR="$WORK_DIR/wallet" LEE_WALLET_PASSWORD=e2e PATH
# shellcheck disable=SC1091
. "$REPO_ROOT/e2e/lib/common.sh"
# shellcheck disable=SC1091
. "$REPO_ROOT/e2e/lib/liquidation.sh"
work="$WORK_DIR/spel" log="$WORK_DIR/spel/liquidated-$$.log" passed=0 failed=0 step_timeout=600

action="$1" position="${2:-}"
number=0
case "$action" in
  give) ;;
  bid) number="${4:-0}" ;;
  *) number="${3:-0}" ;;
esac
FEE_PAYER="$(id_of "$APP-rival-pay")"
if [ "$action" = price ]; then
  oracle=(--program twap_oracle send
    --root "$(field current_tick_account "$(example twap_oracle_pdas "$twap_oracle" "$source" key "$WINDOW_MS")")@twap_oracle"
    --no-auto-actors --actor "$clock" --actor "$observations@twap_oracle")
  # Two records: after more than a window, the first only replaces the one that is there.
  for i in 1 2; do
    tx "record the price ($i)" 0 "${oracle[@]}" -- record-tick --window-duration "$WINDOW_MS"
    sleep 10
  done
  tx "publish the price" 0 "${oracle[@]}" --actor "$feed@twap_oracle" -- publish-price --window-duration "$WINDOW_MS"
  spel_ inspect "$feed@twap_oracle" 2>"$log" | jq -c .
  [ "$failed" = 0 ]; exit
fi
pdas="$(example liquidation_pdas "$liquidation" "$position" "$number")"
auction="$(field auction "$pdas")" proceeds="$(field proceeds "$pdas")"
case "$action" in
  give) transfer "$run_id-carol" "$position" "$3" ;;
  liquidate)
    reward="$APP-rival"
    vault="$(field position_vault "$(example stablecoin_pdas "$stablecoin" "$position")")"
    # liquidate_args is for auction 0; the number only changes the auction's own addresses.
    liquidate_args "$position" "$vault"
    if [ "$number" != 0 ]; then
      first="$(example liquidation_pdas "$liquidation" "$position" 0)"
      for i in "${!args[@]}"; do
        args[i]="${args[i]/#$(field auction "$first")@/$auction@}"
        args[i]="${args[i]/#$(field proceeds "$first")@/$proceeds@}"
      done
      message=(-- liquidate --position "$position" --nonce "$number" --reward-to "$reward")
    fi
    tx "the rival liquidates $position" 0 "${args[@]}" "${message[@]}" ;;
  bid)
    bid_args "$APP-rival-stable" "$3" 0 "$APP-rival" "$APP-rival-stable"
    tx "the rival bids $3" 0 "${args[@]}" "${message[@]}" ;;
  auction) spel_ inspect "$auction@liquidation" 2>"$log" | jq -c .Auction ;;
  *) echo "unknown action: $action" >&2; exit 2 ;;
esac
[ "$failed" = 0 ]
