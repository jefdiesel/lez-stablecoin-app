#!/usr/bin/env bash
# Evaluates the root flake's outputs for an app: its launcher, its UI test
# runner and the test framework its tests/*.mjs import; and the outputs of the
# app's own flake, if it has one, and its core module's, which the releases build
# and which take the root flake as an input through their locks. Evaluating builds
# nothing, so this is quick, and it catches an output the builder no longer
# provides or can't evaluate.
#
# Usage: check-app-outputs.sh [wallet|<app>...] (default: every app)
set -euo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")/.."
system="$(nix eval --impure --raw --expr builtins.currentSystem)"
status=0
all_apps="$(cd apps && for m in */metadata.json; do dirname "$m"; done)"
for app in ${*:-${all_apps}}; do
  [[ "${app}" != wallet ]] || continue
  [[ -f "apps/${app}/metadata.json" ]] || { echo "Unknown app: ${app}" >&2; exit 2; }
  # Only the root flake builds an app without a flake of its own.
  own_flake=()
  [[ ! -f "apps/${app}/flake.nix" ]] || own_flake=(".?dir=apps/${app}#apps.${system}.default.program")
  for attr in ".#apps.${system}.${app}-ui.program" ".#apps.${system}.${app}-ui-tests.program" \
    ".#packages.${system}.test-framework.drvPath" \
    ${own_flake[@]+"${own_flake[@]}"} \
    ".?dir=modules/${app}#packages.${system}.lgx-portable.drvPath"; do
    if nix eval --no-write-lock-file --accept-flake-config --raw "${attr}" >/dev/null; then
      echo "ok: ${attr}"
    else
      echo "FAIL: ${attr}" >&2
      status=1
    fi
  done
done
exit "${status}"
