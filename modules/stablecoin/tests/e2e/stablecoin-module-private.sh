#!/usr/bin/env bash
# stablecoin_module's private calls through a headless logoscore daemon, without any app: money goes
# to private accounts, a position is opened from them, everything is killed while a proof is made and
# goes on without sending twice, and the position is closed, after which its public accounts hold
# nothing. What the module says is compared with the chain. The proofs are stand-ins
# (RISC0_DEV_MODE=1): this tests the steps, not the proving.
# How to run it, and its settings: stablecoin-module.sh.
#
# Programs: token twap_oracle stablecoin
set -euo pipefail

e2e_lib="$(dirname "${BASH_SOURCE[0]}")/../../../../e2e/lib"
source "$e2e_lib/common.sh"
source "$e2e_lib/logoscore.sh"
e2e_init cargo nix
logoscore_init stablecoin_module
# e2e/run.sh may have deployed a stablecoin that another suite has initialized.
unset STABLECOIN_PROGRAM STABLECOIN_PROGRAM_BIN

echo "# Programs and accounts"
token="$(program_address token)"
twap_oracle="$(program_address twap_oracle)"
stablecoin="$(program_address stablecoin)"
use_program token "$token"
use_program stablecoin "$stablecoin"
ADMIN="$(new_account)"         # admin and freeze authority
SOURCE="$(new_account)"        # the price feed's source
USDC="$(new_account)"          # the collateral's definition
SAVER="$(new_account)"         # the network's own token, for fees
CAROL="$(new_account)"         # a public position, for a few stablecoins more than are minted in private,
CAROL_USDC="$(new_account)"    # the collateral, the whole supply at first,
CAROL_STABLE="$(new_account)"  # and those stablecoins
OWNER="$(new_account)"         # the private position's own account, which nothing else uses
for name in ADMIN SOURCE USDC SAVER CAROL CAROL_USDC CAROL_STABLE OWNER; do
  printf '  %-12s %s\n' "$name" "${!name}"
done

manifest="$work/deployment.json"
run "initialize the stablecoin with scripts/deploy-stablecoin.sh" 0 env \
  STABLECOIN_ADMIN="$ADMIN" STABLECOIN_ORACLE_SOURCE="$SOURCE" COLLATERAL_DEFINITION="$USDC" \
  COLLATERAL_HOLDING="$CAROL_USDC" COLLATERAL_SUPPLY=10000000 \
  STABLECOIN_MINIMUM_DEBT_AMOUNT=1000 STABLECOIN_DEBT_CEILING=2000000 \
  FEE_PAYER="$payer" TOKEN_PROGRAM_ID="$token" TWAP_PROGRAM_ID="$twap_oracle" \
  STABLECOIN_PROGRAM_ID="$stablecoin" STABLECOIN_MANIFEST_OUT="$manifest" \
  "$repo_root/scripts/deploy-stablecoin.sh"
run "native token for the saver" 0 wallet auth-transfer send --from "$wallet_fee_payer" \
  --to "Public/$SAVER" --amount 1000000000
definition="$(jq -r .stablecoinDefinition "$manifest")"
send "a stablecoin account" 0 --program token send --root "$CAROL_STABLE" --signer "$CAROL_STABLE" -- \
  initialize-holding --definition "$definition"
[ "$failed" = 0 ] || exit 1

images="$(program_images token "$token" stablecoin "$stablecoin")" || exit 1
logoscore_start "STABLECOIN_PROGRAM_ID=$stablecoin" "STABLECOIN_PROGRAM_IMAGES=$images" "TWAP_ORACLE_PROGRAM_ID=$twap_oracle" \
  "STABLECOIN_SEQUENCER_RPC_URL=$(jq -r .sequencer.sequencer_addr "$LEE_WALLET_HOME_DIR/wallet_config.json")"

# ask <method> <jq filter> [jq arguments]: the module's answer to the map the filter makes.
ask() {
  local method="$1" filter="$2"
  shift 2
  module_call "$method" "json:$(jq -cn "$@" "$filter")" | jq -c .result
}
field() { jq -r "$1 // empty" <<<"$answer"; }
stop() { echo "$answer" >"$log"; fail "$1"; exit 1; }
collateral() { spel_ inspect "$1@stablecoin" 2>"$log" | jq -r '.Position.collateral_amount // "none"'; }
nonce() { ask accountNonces '{accountIds: [$id]}' --arg id "$1" | jq -r '.nonces[]'; }

# begin <request>: shows what it takes, agrees to just that, and sets $action. Sends nothing.
begin() {
  answer="$(ask previewPrivate '$request' --argjson request "$1")"
  [ "$(field .status)" = ok ] || stop "a preview of $1"
  # Without the price of gas the steps that aren't proven would count too high.
  [ -n "$(field .gasPrice)" ] || stop "the price of gas, in a preview of $1"
  echo "  $(field .operation) $(jq -c '[.steps[].name]' <<<"$answer"), a fee of $(field .estimatedFee) each"
  answer="$(ask startPrivate '$request + {agreedFee: ($fee | {estimatedFee, setAside, transactions} | with_entries(select(.value)))}' \
    --argjson request "$1" --argjson fee "$answer")"
  [ "$(field .status)" = ok ] || stop "the start of $1"
  action="$(field .actionId)"
}
# go_on <description> [step number]: one step after the other until it is done, or until the proof
# of that step (from 0) is being made.
go_on() {
  local deadline=$((SECONDS + 600)) state
  while [ "$SECONDS" -lt "$deadline" ]; do
    answer="$(ask nextPrivateStep '{actionId: $id}' --arg id "$action")" || answer='{}'
    state="$(field .state)"
    if [ "$state" = "done" ]; then pass "$1"; return; fi
    if [ "$state" = working ] && [ -n "${2:-}" ] && [ "$(jq -r .current <<<"$answer")" -ge "$2" ]; then return; fi
    case "$state" in
      working | waiting | unknown) ;;
      *) [ "$(field .askAgain)" = true ] || stop "$1" ;;
    esac
    sleep 2
  done
  stop "$1, in time"
}

echo "# To private accounts"
begin "$(jq -cn --arg id "$SAVER" '{operation: "hide", ownerId: $id, assets: ["native"], nativeAmount: "900000000"}')"
go_on "the network's token is on a private account"
carol() {
  jq -cn --arg owner "$CAROL" --arg payer "$payer" --arg usdc "$CAROL_USDC" --arg stable "$CAROL_STABLE" \
    "{ownerId: \$owner, feePayerId: \$payer, userCollateralHoldingId: \$usdc, userStablecoinHoldingId: \$stable} + $1"
}
module_send openPosition "json:$(carol '{initialCollateralAmount: "100000"}')"
eventually "carol's collateral on chain" 100000 collateral "$CAROL"
module_send generateDebt "json:$(carol '{amount: "20000"}')"
balance() { spel_ inspect "$1@token" 2>"$log" | jq -r .Holding.balance; }
eventually "carol's stablecoins on chain" 20000 balance "$CAROL_STABLE"
# Hiding takes the whole holding, so the public position comes first.
begin "$(jq -cn --arg id "$CAROL_USDC" '{operation: "hide", ownerId: $id, assets: ["collateral"]}')"
go_on "the collateral is on a private account"
begin "$(jq -cn --arg id "$CAROL_STABLE" '{operation: "hide", ownerId: $id, assets: ["stablecoin"]}')"
go_on "the stablecoins are on a private account"
# Private accounts are as the wallet last read them, so it catches up first.
unfinished() { module_call syncPrivateAccounts | jq -e '.result.status == "ok"' >/dev/null && ask unfinishedPrivate '{}'; }
held() { unfinished | jq -r '"\(.collateral) \(.stablecoin) \(.complete)"'; }
eventually "private accounts hold" "9900000 20000 true" held

echo "# Open, and everything ends while a proof is made"
begin "$(jq -cn --arg id "$OWNER" '{operation: "open", ownerId: $id, collateralAmount: "1500000", stablecoinAmount: "500000"}')"
count="$(jq '.steps | length' <<<"$answer")"
go_on "the opening, up to its second proof" 2
echo "  killed at step $(jq -r '"\(.current), \(.step)"' <<<"$answer")"
[ "$(field .state)" = working ] || stop "no proof was being made"
logoscore_kill
logoscore_open
found() { ask unfinishedPrivate '{}' | jq -r '[.unfinished[] | "\(.ownerId) \(.operation)"] | join(" ")'; }
eventually "what was begun is known" "$OWNER open" found
# The module first finds out what became of the transaction it was proving.
deadline=$((SECONDS + 300))
while :; do
  fee="$(ask resumePrivate '{ownerId: $id}' --arg id "$OWNER")"
  answer="$(ask resumePrivate '{ownerId: $id, agreedFee: ($fee | {estimatedFee, setAside, transactions} | with_entries(select(.value)))}' \
    --arg id "$OWNER" --argjson fee "$fee")"
  [ "$(field .status)" != ok ] || break
  # Nobody can tell whether it was sent before its nonce has moved. Then this one is given up:
  # the next has the same nonce, so only one of them can go through.
  if [ "$(field .state)" = unknown ]; then
    sleep 30
    answer="$(ask resumePrivate '{ownerId: $id, giveUpLast: true, agreedFee: ($fee | {estimatedFee, setAside, transactions} | with_entries(select(.value)))}' \
      --arg id "$OWNER" --argjson fee "$fee")"
    [ "$(field .status)" != ok ] || break
  fi
  [ "$SECONDS" -lt "$deadline" ] || stop "going on with the opening"
  sleep 3
done
action="$(field .actionId)"
echo "  goes on with $(jq -c '[.steps[].name]' <<<"$answer")"
go_on "the position is open"
eventually "its collateral on chain" 1500000 collateral "$OWNER"
debt() { ask positionOverview '{ownerId: $id}' --arg id "$OWNER" | jq -r '.position.standing.debtAmount | tonumber | . >= 500000 and . <= 500010'; }
eventually "its debt is what was minted, and the fee since" true debt
eventually "private accounts hold" "8400000 520000 true" held
# Its own account signs every step once.
eventually "transactions its account signed" "$count" nonce "$OWNER"

echo "# As little money, and as little known, as after a restore on the public testnet"
# What the position's account and the largest private one held there on 1 January 2027, when the
# closing was refused for its fees. The public account that paid for all of this pays here too.
native() { ask accountFunds '{accountIds: [$id]}' --arg id "$1" | jq -r '.accounts[0].native'; }
synced_native() { module_call syncPrivateAccounts >/dev/null && native "$1"; }
take() {
  answer="$(ask transferFunds '{asset: "native", fromId: $from, toId: $to, signerId: $to, feePayerId: $to, amount: $much}' \
    --arg from "$1" --arg to "$payer" --arg much "$2")"
  [ "$(field .status)" = ok ] || stop "taking money from $1"
}
leave() {
  local have
  # What a private account's last fee left unused shows only after its next payment.
  have="$(native "$1")"
  take "$1" 1
  changed() { [ "$(synced_native "$1")" != "$2" ] && echo yes; }
  eventually "$1 has paid once more" yes changed "$1" "$have"
  take "$1" "$(($(native "$1") - $2))"
  eventually "what $1 holds" "$2" synced_native "$1"
}
module_call syncPrivateAccounts >/dev/null
saved="$(ask accountFunds '{}' | jq -r '[.accounts[] | select((.native // "0") != "0")] | max_by(.native | tonumber) | .accountId')"
leave "$OWNER" 39601183
leave "$saved" 20911263
# The notes stay on the old computer.
find "$work/session" -name 'private-positions-*' -delete
begin "$(jq -cn --arg id "$SAVER" '{operation: "hide", ownerId: $id, assets: ["native"], nativeAmount: "11000000"}')"
go_on "a second private account has a little for fees"

echo "# Close"
burn="$(ask positionOverview '{ownerId: $id}' --arg id "$OWNER" | jq -r .position.repay.fullWithAllowance)"
begin "$(jq -cn --arg id "$OWNER" --arg burn "$burn" '{operation: "close", ownerId: $id, maximumBurn: $burn}')"
steps="$(jq -r '[.steps[].name] | join(" ")' <<<"$answer")"
[ "$steps" = "fund till settle settle repay back withdraw close purse sweep refund" ] || stop "the closing takes $steps"
till="$(ask privateAccounts '{ownerIds: [$id]}' --arg id "$OWNER" | jq -r --arg id "$OWNER" '.positions[$id].till // empty')"
go_on "the position is closed"
gone() { ask positionAccount '{ownerId: $id}' --arg id "$OWNER" | jq -r '.status + .error'; }
eventually "no position any more" errornot_found gone
all_back() { unfinished | jq -r '"\(.collateral) \(.stablecoin | tonumber | . > 19000 and . <= 20000) \(.unfinished | length)"'; }
eventually "all collateral is back, and it cost no more than the debt and its fee" "9900000 true 0" all_back
# Two accounts, none unread, and what they hold together. null is an account that can't hold the token.
public_rest() {
  ask accountFunds '{accountIds: $ids}' --argjson ids "$(jq -cn '$ARGS.positional | map(select(. != ""))' --args "$OWNER" "$till")" \
    | jq -r '"\(.accounts | length) \(.unreadAccounts | length) \([.accounts[] | .native, .collateral, .stablecoin | . // "0" | tonumber] | add)"'
}
eventually "nothing is left on its two public accounts" "2 0 0" public_rest

e2e_finish
