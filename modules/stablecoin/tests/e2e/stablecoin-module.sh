#!/usr/bin/env bash
# stablecoin_module through a headless logoscore daemon: two owners open positions, mint, deposit,
# withdraw and repay; one repays in full and closes, until nothing is left; what the program refuses,
# also while it is frozen; and the same position changed with `spel` and read by the module, as any
# other client would. Each result is checked on chain with `spel inspect`, not only in the module.
#
# e2e/run.sh starts a local sequencer and runs every suite against it. To run this one against a
# sequencer of your own, with `spel`, the LEZ `wallet`, jq, cargo and nix on PATH:
#
#   FEE_PAYER=<funded public account> LEE_WALLET_HOME_DIR=<wallet> \
#     modules/stablecoin/tests/e2e/stablecoin-module.sh
#
# <PROGRAM>_PROGRAM reuses a deployed program instead of deploying target/guest/<program>.bin. The
# stablecoin must be fresh: it is initialized once, and its header signs it.
# e2e/lib/logoscore.sh lists the rest.
#
# Programs: token twap_oracle stablecoin
set -euo pipefail

e2e_lib="$(dirname "${BASH_SOURCE[0]}")/../../../../e2e/lib"
source "$e2e_lib/common.sh"
source "$e2e_lib/logoscore.sh"
e2e_init cargo nix
logoscore_init stablecoin_module

echo "# Programs"
token="$(program_address token)"
twap_oracle="$(program_address twap_oracle)"
stablecoin="$(program_address stablecoin)"
echo "  token $token, twap_oracle $twap_oracle, stablecoin $stablecoin"
use_program token "$token"
use_program stablecoin "$stablecoin"

echo "# Accounts"
ADMIN="$(new_account)"         # admin and freeze authority
SOURCE="$(new_account)"        # the price feed's source
USDC="$(new_account)"          # the collateral's definition
CAROL="$(new_account)"         # an owner: its position,
CAROL_USDC="$(new_account)"    # its collateral, the whole supply at first,
CAROL_STABLE="$(new_account)"  # and its stablecoins
DAN="$(new_account)"
DAN_STABLE="$(new_account)"
for name in ADMIN SOURCE USDC CAROL CAROL_USDC CAROL_STABLE DAN DAN_STABLE; do
  printf '  %-12s %s\n' "$name" "${!name}"
done

echo "# Setup"
SUPPLY=10000000
manifest="$work/deployment.json"
run "initialize the stablecoin with scripts/deploy-stablecoin.sh" 0 env \
  STABLECOIN_ADMIN="$ADMIN" STABLECOIN_ORACLE_SOURCE="$SOURCE" COLLATERAL_DEFINITION="$USDC" \
  COLLATERAL_HOLDING="$CAROL_USDC" COLLATERAL_SUPPLY="$SUPPLY" \
  STABLECOIN_MINIMUM_DEBT_AMOUNT=1000 STABLECOIN_DEBT_CEILING=2000000 \
  FEE_PAYER="$payer" TOKEN_PROGRAM_ID="$token" TWAP_PROGRAM_ID="$twap_oracle" \
  STABLECOIN_PROGRAM_ID="$stablecoin" STABLECOIN_MANIFEST_OUT="$manifest" \
  "$repo_root/scripts/deploy-stablecoin.sh"
[ "$failed" = 0 ] || exit 1
definition="$(jq -r .stablecoinDefinition "$manifest")"
engine="$(jq -r .engine "$manifest")"
clock="$(find_clock_actor)"
for account in "$CAROL_STABLE" "$DAN_STABLE"; do
  send "a stablecoin account" 0 --program token send --root "$account" --signer "$account" -- \
    initialize-holding --definition "$definition"
done

binary=()
[ -n "$(program_binary stablecoin)" ] && binary=("STABLECOIN_PROGRAM_BIN=$(program_binary stablecoin)")
logoscore_start "STABLECOIN_PROGRAM_ID=$stablecoin" "TWAP_ORACLE_PROGRAM_ID=$twap_oracle" \
  "STABLECOIN_SEQUENCER_RPC_URL=$(jq -r .sequencer.sequencer_addr "$LEE_WALLET_HOME_DIR/wallet_config.json")" \
  ${binary[@]+"${binary[@]}"}

# request <owner> [key=value...]: a request map as logosctl passes one, paid by FEE_PAYER.
request() {
  local owner="$1" pair out
  shift
  out="$(jq -cn --arg owner "$owner" --arg payer "$payer" '{ownerId: $owner, feePayerId: $payer}')"
  for pair in "$@"; do
    out="$(jq -c --arg key "${pair%%=*}" --arg value "${pair#*=}" '.[$key] = $value' <<<"$out")"
  done
  echo "json:$out"
}
# What the module says, and what the chain says.
overview() { module_call positionOverview "$(request "$1")" | jq -r ".result.position | $2"; }
account() { module_call positionAccount "$(request "$1")" | jq -r '.result.status + .result.error'; }
protocol() { module_call protocolState | jq -r ".result.protocol | $1"; }
on_chain() { spel_ inspect "$1" 2>"$log" | jq -r "$2"; }
balance() { on_chain "$1@token" .Holding.balance; }
collateral() { on_chain "$1@stablecoin" '.Position.collateral_amount // "none"'; }
has_balance() { eventually "$1 on chain" "$3" balance "$2"; }

echo "# The protocol"
out="$(module_call programInfo)" || true
if [ "$(jq -r .result.stablecoinDefinitionId <<<"$out")" = "$definition" ] \
  && [ "$(jq -r .result.engineId <<<"$out")" = "$engine" ] \
  && { [ ${#binary[@]} = 0 ] || [ -n "$(jq -r '.result.imageIdHex // empty' <<<"$out")" ]; }; then
  pass "programInfo"
else
  echo "$out" >"$log"
  fail "programInfo"
fi
eventually "minimum ratio, freeze status and price feed" "1500000000000000000000000000 false fresh" \
  protocol '"\(.minimumRatio) \(.isFrozen) \(.priceFeed.status)"'

echo "# Open and mint"
eventually "carol has no position" errornot_found account "$CAROL"
module_send openPosition \
  "$(request "$CAROL" initialCollateralAmount=1500000 userCollateralHoldingId="$CAROL_USDC")"
eventually "carol's collateral on chain" 1500000 collateral "$CAROL"
has_balance "the rest" "$CAROL_USDC" 8500000
preview="$(module_call previewOperation \
  "$(request "$CAROL" operation=mint stablecoinAmount=500000 userStablecoinHoldingId="$CAROL_STABLE")")"
module_send generateDebt "$(request "$CAROL" amount=500000 userStablecoinHoldingId="$CAROL_STABLE")"
has_balance "the stablecoins minted" "$CAROL_STABLE" 500000
# 1,500,000 against 500,000 is 300 %, less what the fee has added since: debt rounds up, so it can
# be a unit or two more than was minted.
previewed() { jq -r ".result.preview | $1" <<<"$preview"; }
eventually "the preview's collateral and debt" "true 1500000 true" previewed \
  '"\(.allowed) \(.after.collateralAmount) \(.after.debtAmount | tonumber | . >= 500000 and . <= 500010)"'
eventually "the ratio shown" true overview "$CAROL" \
  '.standing.ratio | tonumber | . > 2.99e27 and . <= 3e27'

echo "# Deposit and withdraw"
module_send depositCollateral \
  "$(request "$CAROL" amount=300000 userCollateralHoldingId="$CAROL_USDC")"
eventually "carol's collateral on chain" 1800000 collateral "$CAROL"
module_send withdrawCollateral \
  "$(request "$CAROL" amount=100000 userCollateralHoldingId="$CAROL_USDC")"
eventually "carol's collateral on chain" 1700000 collateral "$CAROL"
has_balance "carol's collateral account" "$CAROL_USDC" 8300000

echo "# The limit of a fee"
native() { spel_ inspect "$payer@native" 2>"$log" | jq -r .balance; }
paid() {
  module_call transactionStatus "json:$(jq -cn --arg id "$1" '{transactionId: $id}')" \
    | jq -r '.result | if .transactionStatus == "applied" then .feePaid else .transactionStatus end'
}
deposit=(amount=1000 userCollateralHoldingId="$CAROL_USDC")
trial="$(request "$CAROL" "${deposit[@]}")"
trial="$(module_call depositCollateral "json:$(jq -c '.dryRun = true' <<<"${trial#json:}")")"
least="$(jq -r .result.leastLimit <<<"$trial")"
echo "  a deposit costs about $(jq -r .result.estimatedFee <<<"$trial"), and the network takes no limit below $least"
before="$(native)"
# The module sends nothing that the network would only refuse,
module_refused fee_rose depositCollateral "$(request "$CAROL" "${deposit[@]}" maximumFee=$((least - 1)))"
# and the network refuses it, for whoever sends it all the same.
run "the network refuses a limit that is too low" 1 wallet --max-fee 1 auth-transfer send \
  --from "$wallet_fee_payer" --to "Public/$CAROL" --amount 1
because "below the fee reserve"
sleep 10
if [ "$(native)" = "$before" ] && [ "$(collateral "$CAROL")" = 1700000 ]; then
  pass "neither cost anything or changed the position"
else
  echo "the payer held $before and holds $(native), collateral $(collateral "$CAROL")" >"$log"
  fail "neither cost anything or changed the position"
fi
# With exactly that limit it goes through, and costs no more.
out="$(module_call depositCollateral "$(request "$CAROL" "${deposit[@]}" maximumFee="$least")")" || true
echo "$out" >"$log"
transaction="$(jq -r '.result.transactionId // empty' <<<"$out")"
if [ -n "$transaction" ]; then
  pass "a deposit with that limit is sent"
  eventually "carol's collateral on chain" 1701000 collateral "$CAROL"
  within() { local fee; fee="$(paid "$transaction")"; [ "$fee" -gt 0 ] && [ "$fee" -le "$least" ] && echo "$fee"; }
  eventually "the fee, within the limit, is all that the payer lost" "$((before - $(native)))" within
  # The limit stands in the transaction as 16 bytes, the lowest first.
  signed="" rest="$least"
  for _ in {1..16}; do
    signed="$signed$(printf '%02x' $((rest % 256)))"
    rest=$((rest / 256))
  done
  curl -s "$(jq -r .sequencer.sequencer_addr "$LEE_WALLET_HOME_DIR/wallet_config.json")" \
    -H 'content-type: application/json' \
    -d "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"getTransaction\",\"params\":[\"$transaction\"]}" >"$log"
  if jq -r '.result[0]' "$log" | base64 -d | od -An -v -tx1 | tr -d ' \n' | grep "$signed" >/dev/null; then
    pass "what was signed is that limit"
  else
    fail "what was signed is that limit"
  fi
  module_send withdrawCollateral \
    "$(request "$CAROL" amount=1000 userCollateralHoldingId="$CAROL_USDC" maximumFee="$((least * 2))")"
  eventually "carol's collateral on chain" 1700000 collateral "$CAROL"
else
  fail "a deposit with that limit is sent"
fi

echo "# A second owner"
module_send openPosition \
  "$(request "$DAN" initialCollateralAmount=1000000 userCollateralHoldingId="$CAROL_USDC")"
eventually "dan's collateral on chain" 1000000 collateral "$DAN"
module_send generateDebt "$(request "$DAN" amount=400000 userStablecoinHoldingId="$DAN_STABLE")"
has_balance "the stablecoins minted" "$DAN_STABLE" 400000
listed() {
  module_call positions 'json:{}' | jq -r --arg a "$CAROL" --arg b "$DAN" '.result
    | "\([.positions[].ownerId] | sort == ([$a, $b] | sort)) \(.unreadAccounts | length)"'
}
eventually "the module lists both positions, and nothing else" "true 0" listed

# The module names the rule itself, before the wallet runs anything.
echo "# Refused"
refusal() {
  module_call previewOperation "$1" | jq -r '.result.preview | "\(.allowed) \(.violation)"'
}
too_much="$(request "$CAROL" amount=1000000 userStablecoinHoldingId="$CAROL_STABLE")"
eventually "the preview names the rule" "false position_undercollateralized" refusal \
  "$(request "$CAROL" operation=mint stablecoinAmount=1000000 userStablecoinHoldingId="$CAROL_STABLE")"
module_refused position_undercollateralized generateDebt "$too_much"
module_refused position_undercollateralized withdrawCollateral \
  "$(request "$CAROL" amount=1690000 userCollateralHoldingId="$CAROL_USDC")"
module_refused position_has_debt closePosition "$(request "$CAROL")"
module_refused invalid_numeric_value openPosition "$(request "$CAROL" initialCollateralAmount=-1 \
  userCollateralHoldingId="$CAROL_USDC")"

echo "# Frozen"
module_send freeze "$(request "$CAROL" freezeAuthorityId="$ADMIN")"
eventually "frozen" true protocol .isFrozen
module_refused protocol_frozen generateDebt \
  "$(request "$CAROL" amount=1000 userStablecoinHoldingId="$CAROL_STABLE")"
module_send repayDebt "$(request "$CAROL" amount=100000 userStablecoinHoldingId="$CAROL_STABLE")"
has_balance "a repayment is still possible: what is left" "$CAROL_STABLE" 400000
module_send unfreeze "$(request "$CAROL" freezeAuthorityId="$ADMIN")"
eventually "frozen" false protocol .isFrozen
sleep 10
[ "$(collateral "$CAROL")" = 1700000 ] && pass "what was refused changed nothing" \
  || fail "what was refused changed nothing"

echo "# The same position through another client"
vault="$(module_call positionAccount "$(request "$CAROL")" | jq -r .result.position.vaultId)"
send "spel withdraws from the position the module opened" 0 --program stablecoin send \
  --root "$CAROL" --signer "$CAROL" --no-auto-actors --actor "$engine@stablecoin" --actor "$clock" \
  --actor "$vault@token" --actor "$CAROL_USDC@token" -- withdraw-collateral --to "$CAROL_USDC" \
  --amount 200000
eventually "the module shows it" 1500000 overview "$CAROL" .standing.collateralAmount

echo "# Repay in full and close"
# The fee makes the debt more than what was minted, so carol needs a little of dan's.
send "dan sends carol 10000 stablecoins" 0 --program token send --root "$DAN_STABLE" \
  --signer "$DAN_STABLE" -- transfer --to "$CAROL_STABLE" --amount 10000
steps=""
step_request="$(request "$CAROL" userStablecoinHoldingId="$CAROL_STABLE" \
  userCollateralHoldingId="$CAROL_USDC")"
# One step at a time, each once the last one is in a block.
for _ in 1 2 3 4; do
  out="$(module_call repayAndCloseStep "$step_request")" || true
  step="$(jq -r '.result.step // "error"' <<<"$out")"
  steps="$steps $step"
  [ "$step" != "done" ] || break
  if [ "$(jq -r .result.status <<<"$out")" != ok ]; then echo "$out" >"$log"; break; fi
  transaction="$(jq -r .result.transactionId <<<"$out")"
  status() {
    module_call transactionStatus "json:$(jq -cn --arg id "$transaction" '{transactionId: $id}')" \
      | jq -r '.result.transactionStatus | if type == "object" then .status else . end'
  }
  eventually "$step" applied status
done
if [ "$steps" = " repay withdraw close done" ]; then pass "the steps:$steps"; else fail "the steps:$steps"; fi
eventually "the module has no position of carol's" errornot_found account "$CAROL"
has_balance "all of her collateral is back" "$CAROL_USDC" 9000000
left="$(balance "$CAROL_STABLE")"
if [ "$left" -gt 9000 ] && [ "$left" -lt 10000 ]; then
  pass "it cost the debt and its fee, no more: $left of the 10000 are left"
else
  echo "$left left" >"$log"
  fail "it cost the debt and its fee, no more"
fi
eventually "dan's position is as it was" 1000000 collateral "$DAN"

e2e_finish
