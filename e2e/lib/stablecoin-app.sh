# shellcheck shell=bash
# What the stablecoin app's suites share: Basecamp with the app, a protocol of their own and the
# journey named in $tests, one of apps/stablecoin/tests, or none if it is empty. Source it after e2e_init.

# The Basecamp release for this LEZ testnet.
BASECAMP="github:logos-co/logos-basecamp/0.4.2#bin-bundle-dir-inspector"
port="${QML_INSPECTOR_PORT:-3768}"
output="${STABLECOIN_E2E_OUTPUT:-${WORK_DIR:-$work}/logs/$(basename "$0" .sh)}"
mkdir -p "$output"

basecamp_pid=""
leave() {
  local status=$?
  if [ -n "$basecamp_pid" ]; then kill_tree "$basecamp_pid"; wait "$basecamp_pid" 2>/dev/null || true; fi
  [ "$status" = 0 ] || tail -60 "$output/basecamp.log" 2>/dev/null || true
  chmod -R u+w "$work" 2>/dev/null || true
  rm -rf "$work"
  exit "$status"
}
trap leave EXIT

build() {
  echo "  building $1..." >&2
  nix build --accept-flake-config --no-link --print-out-paths "$1" 2>"$log" \
    || { tail -40 "$log" >&2; echo "nix build $1 failed" >&2; exit 1; }
}

echo "# Basecamp and the app"
bundle="${BASECAMP_BUNDLE:-$(build "$BASECAMP")}"
LOGOS_QT_MCP="${LOGOS_QT_MCP:-$(build "$repo_root#test-framework")}"
export LOGOS_QT_MCP
user="$work/user"
mkdir -p "$user/modules" "$user/plugins"
if [ -n "${STABLECOIN_APP_MODULES:-}" ]; then
  cp -RL "$STABLECOIN_APP_MODULES/." "$user/"
else
  rev="$(grep -oE 'logos-execution-zone-module\?rev=[0-9a-f]{40}' "$repo_root/flake.nix" | head -n1 | cut -d= -f2)"
  for module in "github:logos-blockchain/logos-execution-zone-module?rev=$rev#install-portable" \
    "$repo_root#stablecoin-module-install-portable"; do
    out="$(build "$module")"
    cp -RL "$out/modules/." "$user/modules/"
  done
  out="$(build "$repo_root#stablecoin-ui-install-portable")"
  cp -RL "$out/plugins/." "$user/plugins/"
fi
# Copies out of the nix store are read-only.
chmod -R u+w "$user"
# As it was tested, for STABLECOIN_APP_MODULES.
tar -C "$user" -czf "$output/app.tgz" .

echo "# The protocol"
token="$(program_address token)"
twap_oracle="$(program_address twap_oracle)"
stablecoin="$(program_address stablecoin)"
account() {
  wallet account new public </dev/null 2>"$log" \
    | sed -n 's/.*account_id Public\/\([1-9A-HJ-NP-Za-km-z]*\).*/\1/p' | tail -n1 \
    | grep . || { cat "$log" >&2; echo "wallet account new failed" >&2; exit 1; }
}
admin="$(account)" source_="$(account)" definition="$(account)" holding="$(account)"
payer="$(id_of "$wallet_fee_payer")"
# The folder tests/local-direct.sh expects, as tests/local-chain.sh makes it.
chain="$work/chain"
mkdir -p "$chain"
ln -s "$LEE_WALLET_HOME_DIR" "$chain/wallet"
echo "Fee payer: $payer" >"$chain/chain.txt"
manifest="$chain/deployment.json"
run "initialize the stablecoin with scripts/deploy-stablecoin.sh" 0 env \
  STABLECOIN_ADMIN="$admin" STABLECOIN_ORACLE_SOURCE="$source_" COLLATERAL_DEFINITION="$definition" \
  COLLATERAL_HOLDING="$holding" COLLATERAL_SUPPLY=50000000000 \
  STABLECOIN_MINIMUM_DEBT_AMOUNT=1000 STABLECOIN_DEBT_CEILING=100000000000 \
  FEE_PAYER="$payer" TOKEN_PROGRAM_ID="$token" TWAP_PROGRAM_ID="$twap_oracle" \
  STABLECOIN_PROGRAM_ID="$stablecoin" STABLECOIN_MANIFEST_OUT="$manifest" \
  "$repo_root/scripts/deploy-stablecoin.sh"
[ "$failed" = 0 ] || exit 1

echo "# The app"
STABLECOIN_PROGRAM_IMAGES="$(program_images token "$token" stablecoin "$stablecoin")" || exit 1
export STABLECOIN_PROGRAM_IMAGES
export STABLECOIN_PROGRAM_ID="$stablecoin" TWAP_ORACLE_PROGRAM_ID="$twap_oracle" TOKEN_PROGRAM_ID="$token"
STABLECOIN_SEQUENCER_RPC_URL="$(jq -r .sequencer.sequencer_addr "$LEE_WALLET_HOME_DIR/wallet_config.json")"
export STABLECOIN_SEQUENCER_RPC_URL QML_INSPECTOR_PORT="$port"
# start_basecamp <folder> <wallet folder>: everything it writes goes under the first, or to its log.
start_basecamp() {
  mkdir -p "$1/home"
  [ -d "$1/user" ] || cp -R "$user" "$1/user"
  env HOME="$1/home" XDG_CONFIG_HOME="$1/config" XDG_DATA_HOME="$1/data" XDG_CACHE_HOME="$1/cache" \
    XDG_STATE_HOME="$1/state" TMPDIR="${TMPDIR:-/tmp}" LEE_WALLET_HOME_DIR="$2" \
    LOGOS_INSTANCE_ID="$(basename "$work")-$(basename "$1")" QML_INSPECTOR_PORT="$port" \
    QT_QPA_PLATFORM=offscreen QT_FORCE_STDERR_LOGGING=1 LD_LIBRARY_PATH="$bundle/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    "$bundle/bin/LogosBasecamp" --user-dir "$1/user" -platform offscreen >>"$output/basecamp.log" 2>&1 &
  basecamp_pid=$!
  for _ in $(seq 120); do
    (exec 3<>"/dev/tcp/127.0.0.1/$port") 2>/dev/null && return
    kill -0 "$basecamp_pid" 2>/dev/null || { echo "Basecamp ended before it was ready" >&2; exit 1; }
    sleep 1
  done
}
stop_basecamp() {
  kill_tree "$basecamp_pid"
  wait "$basecamp_pid" 2>/dev/null || true
  basecamp_pid=""
}
# end_tree <pid>: ends a process and everything below it at once, also when it is stopped.
end_tree() {
  local child
  for child in $(pgrep -P "$1" 2>/dev/null); do end_tree "$child"; done
  kill -KILL "$1" 2>/dev/null || true
}
# journey <file> <wallet folder>: one of apps/stablecoin/tests, over the Basecamp that runs.
journey() {
  LEE_WALLET_HOME_DIR="$2" STABLECOIN_E2E_WALLET="$(command -v wallet)" STABLECOIN_E2E_PASSWORD="${LEE_WALLET_PASSWORD:-}" \
    STABLECOIN_E2E_OUTPUT="$output" node "$repo_root/apps/stablecoin/tests/$1"
}
[ -n "$tests" ] || return 0
start_basecamp "$work/first" "$chain/wallet"
journey "$tests" "$chain/wallet"
