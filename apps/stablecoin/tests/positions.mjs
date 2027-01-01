// Stablecoin UI end-to-end test, standalone (`nix run .#stablecoin-ui`) or in Basecamp.
//
// Opens positions, mints, repays in full and closes, against real programs on a local
// chain (`local-chain.sh`). After every step the position and the token balances are read
// from the chain with the `wallet` CLI, not through the app.
//
// Environment:
//   LOGOS_QT_MCP            the test framework (`nix build .#test-framework`)
//   LEE_WALLET_HOME_DIR     the wallet the app was started with
//   STABLECOIN_PROGRAM_ID, TOKEN_PROGRAM_ID   as the app's hosts have them
//   STABLECOIN_E2E_WALLET   the wallet CLI (default `wallet`)
//   STABLECOIN_E2E_PASSWORD the wallet's password (default `e2e`)
//   STABLECOIN_E2E_OUTPUT   where screenshots go (default ./screenshots)
//
// It also needs spel, jq and the wallet CLI on PATH for local-direct.sh, and the wallet in
// the folder local-chain.sh made.
//
// The tests run in order and share one wallet: a full repayment costs slightly more than
// was minted, so a second position supplies the difference.

import { dirname } from "node:path";
import { fileURLToPath } from "node:url";
import { execFileSync } from "node:child_process";
import {
  backend, chainBalance, chainPosition, change, click, equal, evaluate, finish, hintOf, limitsOf, openApp, openPosition,
  pageAgrees, run, shot, showPosition, shown, test, type, waitShown, walletHome,
} from "./support.mjs";

// ---- the tests -------------------------------------------------------------------------

let first = "";
let second = "";

test("stablecoin: opens a position without debt", async (app) => {
  await openApp(app);
  const holding = (await backend(app, "backend.collateralHoldings"))[0];
  const before = chainBalance(holding.id);
  first = await openPosition(app, "30,000", "");
  await shot(app, "opened");

  const position = chainPosition(first);
  equal(position.collateral, 30000n, "chain: collateral");
  equal(position.normalizedDebt, 0n, "chain: debt");
  equal(before - chainBalance(holding.id), 30000n, "chain: collateral taken from the holding");
});

test("stablecoin: mints against it", async (app) => {
  const position = await change(app, first, "mint", "10,000");
  if (position.normalizedDebt === 0n) throw new Error("chain: no debt after minting");
  const holding = (await backend(app, "backend.stablecoinHoldings"))[0];
  equal(chainBalance(holding.id), 10000n, "chain: stablecoins received");
});

test("stablecoin: refuses to mint past the minimum and names the rule", async (app) => {
  await openApp(app);
  await showPosition(app, first);
  await click(app, "stableAction_mint");
  await type(app, "stableAmount", "20,000");
  const error = await waitShown(app, "stableOperationError", 60000);
  const message = await evaluate(app, error, "message");
  if (!/minimum ratio/.test(message)) throw new Error(`unexpected message: ${message}`);
  const submit = await waitShown(app, "stableOperationSubmit");
  equal(await evaluate(app, submit, "enabled"), false, "app: the button");
  await shot(app, "refused");
  await click(app, "stableOperationCancel");
});

test("stablecoin: says how much is missing for a full repayment", async (app) => {
  await openApp(app);
  await showPosition(app, first);
  await click(app, "stableAction_close");
  const error = await waitShown(app, "stableOperationError", 60000);
  const message = await evaluate(app, error, "message");
  if (!/short by/.test(message)) throw new Error(`unexpected message: ${message}`);
  await shot(app, "short");
  await click(app, "stableOperationCancel");
});

test("stablecoin: opens and mints in one action", async (app) => {
  await openApp(app);
  const holding = (await backend(app, "backend.stablecoinHoldings"))[0];
  const before = chainBalance(holding.id);
  second = await openPosition(app, "40,000", "5,000");
  const position = chainPosition(second);
  equal(position.collateral, 40000n, "chain: collateral");
  if (position.normalizedDebt === 0n) throw new Error("chain: no debt after opening with a mint");
  equal(chainBalance(holding.id) - before, 5000n, "chain: stablecoins received");
});

test("stablecoin: adds collateral", async (app) => {
  equal((await change(app, second, "deposit", "5,000")).collateral, 45000n, "chain: collateral");
});

test("stablecoin: repays a part", async (app) => {
  const before = chainPosition(second).normalizedDebt;
  const repaid = before - (await change(app, second, "repay", "1,000")).normalizedDebt;
  if (repaid < 990n || repaid > 1000n) throw new Error(`chain: the debt fell by ${repaid}`);
});

test("stablecoin: withdraws a part", async (app) => {
  equal((await change(app, second, "withdraw", "2,000")).collateral, 43000n, "chain: collateral");
});

test("stablecoin: repays in full and closes in one action", async (app) => {
  await openApp(app);
  await showPosition(app, first);
  const stablecoin = (await backend(app, "backend.stablecoinHoldings"))[0];
  const collateral = (await backend(app, "backend.collateralHoldings"))[0];
  const before = { stablecoin: chainBalance(stablecoin.id), collateral: chainBalance(collateral.id) };
  await click(app, "stableAction_close");
  await waitShown(app, "stablePreview", 60000);
  await shot(app, "close-preview");
  // The preview is there before the fee, and until the fee is there nobody can confirm.
  let promised = 0, atMost = 0;
  await app.waitFor(async () => {
    promised = Number(await evaluate(app, await waitShown(app, "stablePreview"), "fee"));
    if (!(promised > 0)) throw new Error("no fee yet");
    atMost = Number(await evaluate(app, await waitShown(app, "stablePreview"), "most"));
  }, { timeout: 60000, interval: 300, description: "the fee" });
  await click(app, "stableOperationSubmit", 60000);
  await waitShown(app, "stableFlow");
  await shot(app, "closing");
  const flow = await finish(app, "close");
  equal(flow.steps.map((step) => step.name).join(), "repay,withdraw,close", "app: steps");
  const paid = flow.steps.reduce((sum, step) => sum + Number(step.feePaid), 0);
  console.log(`fee: ${promised} shown, at most ${atMost}, ${paid} paid: ${flow.steps.map((step) => `${step.name} ${step.feePaid}`).join(", ")}`);
  if (!(paid <= atMost)) throw new Error(`the most shown was ${atMost}, paid ${paid}`);
  if (!(Math.abs(promised - paid) < paid / 4)) throw new Error(`the fee shown was ${promised}, paid ${paid}`);
  await pageAgrees(app, first);
  await shot(app, "closed");

  equal(chainPosition(first), null, "chain: the position");
  equal(chainBalance(collateral.id) - before.collateral, 30000n, "chain: collateral returned");
  const burned = before.stablecoin - chainBalance(stablecoin.id);
  if (burned < 10000n || burned > 10010n) throw new Error(`chain: burned ${burned} for a debt of 10,000 and its fee`);
  const listed = await backend(app, "backend.positions");
  equal(listed.some((position) => position.ownerId === first), false, "app: still listed");
});

// ---- the maximums ----------------------------------------------------------------------
// What the app offers must pass, and one unit past the limit must be refused by the
// program itself, so that attempt goes around the app's own checks.

async function refusedByTheProgram(app, operation, owner, amount) {
  const before = String(Object.values(chainPosition(owner)));
  const { vaultId } = await limitsOf(app, owner);
  const to = (await backend(app, operation === "mint" ? "backend.stablecoinHoldings" : "backend.collateralHoldings"))[0].id;
  let said = "";
  try {
    said = execFileSync(fileURLToPath(new URL("./local-direct.sh", import.meta.url)), [operation, owner, to, String(amount), vaultId], {
      encoding: "utf8", stdio: ["ignore", "pipe", "pipe"], env: { ...process.env, WORK_DIR: dirname(walletHome) },
    });
  } catch (error) {
    said = `${error.stdout}${error.stderr}`;
  }
  if (!said.includes("Position is undercollateralized")) throw new Error(`the program, asked to ${operation} ${amount}, said: ${said.slice(-800)}`);
  equal(String(Object.values(chainPosition(owner))), before, "chain: the position after the refusal");
}

// Fills in the form and reads the most that may be minted from the text beside the field.
async function openForm(app, collateral) {
  await openApp(app);
  if ((await shown(app, "stableBack")) !== null) await click(app, "stableBack");
  await click(app, "stableOpenPosition");
  await click(app, "stableFromPublic");
  await type(app, "stableOpenCollateral", collateral);
  await waitShown(app, "stablePreview", 60000);
  const hint = await hintOf(app, "stableOpenMint");
  const most = /at most ([0-9,]+)/.exec(hint);
  if (!most) throw new Error(`no maximum in: ${hint}`);
  return BigInt(most[1].replaceAll(",", ""));
}

for (const collateral of ["40,000", "20,000,000"]) {
  test(`stablecoin: opens ${collateral} with the maximum shown, and the program refuses one more`, async (app) => {
    const most = await openForm(app, collateral);
    await type(app, "stableOpenMint", String(most));
    await click(app, "stableOpenSubmit", 60000);
    await finish(app, "open");
    const owner = await backend(app, "ownerId");
    await pageAgrees(app, owner);
    await shot(app, `maximum-open-${collateral.replaceAll(",", "")}`);
    const position = chainPosition(owner);
    equal(position.collateral, BigInt(collateral.replaceAll(",", "")), "chain: collateral");
    await refusedByTheProgram(app, "mint", owner, BigInt((await limitsOf(app, owner)).mint.exact) + 1n);
    console.log(`    ${collateral}: minted ${most}, on the chain ${position.normalizedDebt} before the fee`);
  });
}

test("stablecoin: mints the maximum, and the program refuses one more", async (app) => {
  await openApp(app);
  second = await openPosition(app, "60,000", "");
  const { exact } = (await limitsOf(app, second)).mint;
  await refusedByTheProgram(app, "mint", second, BigInt(exact) + 1n);
  await maximum(app, second, "mint");
  console.log(`    60,000: minted ${chainPosition(second).normalizedDebt} before the fee, ${BigInt(exact) + 1n} was refused`);
});

test("stablecoin: suggests an amount that keeps the margin (maximum)", async (app) => {
  await openApp(app);
  const owner = await openPosition(app, "90,000", "");
  await showPosition(app, owner);
  await click(app, "stableAction_mint");
  await click(app, "stableAmountMax");
  await waitShown(app, "stablePreview", 60000);
  await shot(app, "suggested-mint");
  await click(app, "stableOperationSubmit", 60000);
  await finish(app, "mint");
  await pageAgrees(app, owner);
  const { standing } = await limitsOf(app, owner);
  if (!(parseFloat(standing.marginPercent) >= 20)) throw new Error(`margin after the suggestion: ${standing.marginPercent}`);
});

test("stablecoin: withdraws the maximum, and the program refuses one more", async (app) => {
  await change(app, second, "repay", "10,000");
  const { exact } = (await limitsOf(app, second)).withdraw;
  await refusedByTheProgram(app, "withdraw", second, BigInt(exact) + 1n);
  await maximum(app, second, "withdraw");
  console.log(`    left ${chainPosition(second).collateral} for ${chainPosition(second).normalizedDebt} before the fee, ${BigInt(exact) + 1n} was refused`);
});

// Types the limit the page names and submits it.
async function maximum(app, owner, operation) {
  const { suggested } = (await limitsOf(app, owner))[operation];
  await showPosition(app, owner);
  await click(app, `stableAction_${operation}`);
  const hint = await hintOf(app, "stableAmount");
  equal((/The limit is ([0-9,]+)/.exec(hint) || ["", ""])[1].replaceAll(",", ""), suggested, "app: the limit it names");
  // One more than it names is within the limit at most for a moment. The app says no.
  await type(app, "stableAmount", String(BigInt(suggested) + 1n));
  const error = await waitShown(app, "stableOperationError", 60000);
  if (!/minimum ratio|within 2 minutes/.test(await evaluate(app, error, "message"))) throw new Error("no reason for refusing one more than the limit shown");
  equal(await evaluate(app, await waitShown(app, "stableOperationSubmit"), "enabled"), false, "app: the button at one more than the limit shown");
  await shot(app, `one-more-${operation}`);
  await type(app, "stableAmount", suggested);
  await click(app, "stableOperationSubmit", 60000);
  await finish(app, operation);
  await pageAgrees(app, owner);
  await shot(app, `maximum-${operation}`);
}

run();
