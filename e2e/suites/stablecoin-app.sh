#!/usr/bin/env bash
# The stablecoin app in Basecamp, without a screen, against the real programs: it opens positions,
# mints, deposits, withdraws, repays in part, repays in full and closes, up to the limits it names
# and one unit past them. apps/stablecoin/tests/positions.mjs clicks through it and compares each
# result with the chain, which it reads with the wallet CLI, not through the app.
#
# e2e/run.sh starts a local sequencer and runs every suite against it. To run this one against a
# local sequencer of your own, with `spel`, the LEZ `wallet`, jq, cargo, nix and node on PATH, and
# the libraries Basecamp needs (.github/workflows/ci.yml names Ubuntu's):
#
#   FEE_PAYER=<funded public account> LEE_WALLET_HOME_DIR=<wallet> e2e/suites/stablecoin-app.sh
#
# <PROGRAM>_PROGRAM reuses a deployed program instead of deploying target/guest/<program>.bin. The
# stablecoin must be fresh: it is initialized once, and its header signs it. Use a wallet that
# holds nothing but the fee payer.
#
# BASECAMP_BUNDLE (a Basecamp built with the QML inspector), STABLECOIN_APP_MODULES (a folder with
# modules/ and plugins/ to install) and LOGOS_QT_MCP (the test framework) skip the nix builds.
# STABLECOIN_E2E_OUTPUT is where the screenshots and Basecamp's log go, QML_INSPECTOR_PORT (default
# 3768) the inspector's port.
#
# Programs: token twap_oracle stablecoin
set -euo pipefail

source "$(dirname "${BASH_SOURCE[0]}")/../lib/common.sh"
e2e_init cargo nix node

tests=positions.mjs
source "$(dirname "${BASH_SOURCE[0]}")/../lib/stablecoin-app.sh"
