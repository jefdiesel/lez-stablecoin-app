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

import { dirname, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { mkdir, writeFile } from "node:fs/promises";
import { execFileSync } from "node:child_process";

const fwRoot = process.env.LOGOS_QT_MCP || fileURLToPath(new URL("../result-mcp", import.meta.url));
const { test, run } = await import(resolve(fwRoot, "test-framework/framework.mjs"));

const required = (name) => {
  if (!process.env[name]) throw new Error(`set ${name}`);
  return process.env[name];
};
const walletHome = required("LEE_WALLET_HOME_DIR");
const stablecoinProgram = required("STABLECOIN_PROGRAM_ID");
const tokenProgram = required("TOKEN_PROGRAM_ID");
const walletBin = process.env.STABLECOIN_E2E_WALLET || "wallet";
const password = process.env.STABLECOIN_E2E_PASSWORD || "e2e";
const output = process.env.STABLECOIN_E2E_OUTPUT
  ? resolve(process.env.STABLECOIN_E2E_OUTPUT)
  : fileURLToPath(new URL("./screenshots/", import.meta.url));

// A transaction waits for a block (15 s on the standalone sequencer), and an action can
// need three.
const ACTION_TIMEOUT = 240000;

// ---- the app ---------------------------------------------------------------------------

async function evaluate(app, objectId, expression) {
  const result = await app.inspector.send("evaluate", { objectId, expression });
  if (result.error) throw new Error(result.error);
  return result.result;
}

// A view Basecamp isn't showing keeps `visible`; its window doesn't.
const SHOWN = `(function () {
  if (visible !== true || opacity === 0) return false;
  var w = this.Window ? this.Window.window : null;
  return !(w && w.visibility === 0);
}).call(this)`;

async function shown(app, name) {
  const result = await app.findByProperty("objectName", name);
  for (const match of result.matches || []) {
    try {
      if ((await evaluate(app, match.id, SHOWN)) === true) return match.id;
    } catch { /* not an Item */ }
  }
  return null;
}

async function waitShown(app, name, timeout = 20000) {
  let id = null;
  await app.waitFor(async () => {
    id = await shown(app, name);
    if (id === null) throw new Error("not shown");
  }, { timeout, interval: 300, description: `${name} to show` });
  return id;
}

// The inspector clicks a window position, so scroll the item into view first.
const REVEAL = `(function () {
  var flick = parent;
  while (flick && (flick.contentY === undefined || flick.contentItem === undefined)) flick = flick.parent;
  if (!flick) return -1;
  var y = mapToItem(flick.contentItem, 0, 0).y;
  if (y < flick.contentY || y + height > flick.contentY + flick.height)
    flick.contentY = Math.max(0, Math.min(y - flick.height / 3, flick.contentHeight - flick.height));
  return flick.contentY;
}).call(this)`;

async function click(app, name, timeout = 20000) {
  const id = await waitShown(app, name, timeout);
  await app.waitFor(async () => {
    if ((await evaluate(app, id, "enabled")) !== true) throw new Error("disabled");
  }, { timeout, interval: 300, description: `${name} to be enabled` });
  await evaluate(app, id, REVEAL);
  await new Promise((done) => setTimeout(done, 200));
  const result = await app.inspector.send("click", { objectId: id });
  if (result.error) throw new Error(`click ${name}: ${result.error}`);
}

async function type(app, name, value) {
  const id = await waitShown(app, name);
  const result = await app.inspector.send("setProperty", { objectId: id, property: "text", value });
  if (result.error) throw new Error(`type into ${name}: ${result.error}`);
}

async function shot(app, name) {
  const image = (await app.screenshot()).image;
  if (!image) throw new Error("no screenshot");
  await mkdir(output, { recursive: true });
  await writeFile(resolve(output, `${name}.png`), Buffer.from(image, "base64"));
}

// What the backend tells the view, as JSON.
async function backend(app, expression) {
  const root = await waitShown(app, "stablecoinApp");
  return JSON.parse(await evaluate(app, root, `JSON.stringify(${expression})`));
}

async function finish(app, kind) {
  let flow;
  await app.waitFor(async () => {
    flow = await backend(app, "backend.flow");
    if (flow.kind !== kind || flow.state === "running") throw new Error(`${flow.kind} ${flow.state}`);
  }, { timeout: ACTION_TIMEOUT, interval: 200, description: `${kind} to finish` });
  if (flow.state !== "done") throw new Error(`${kind} failed: ${JSON.stringify(flow)}`);
  return flow;
}

// ---- the chain -------------------------------------------------------------------------

function actorState(account, program) {
  const text = execFileSync(walletBin, ["account", "get", "--raw", "--scope", program, "--account-id", `Public/${account}`], {
    encoding: "utf8", stdio: ["ignore", "pipe", "pipe"], env: { ...process.env, LEE_WALLET_HOME_DIR: walletHome, LEE_WALLET_PASSWORD: password },
  });
  const start = text.indexOf("{");
  if (start < 0) return null;
  const data = (JSON.parse(text.slice(start, text.lastIndexOf("}") + 1)).actor_states || {})[program];
  return data ? Buffer.from(data, "hex") : null;
}

const u128 = (bytes, at) => (bytes.readBigUInt64LE(at + 8) << 64n) | bytes.readBigUInt64LE(at);

// StablecoinState::Position { token program, collateral definition, collateral, normalized debt, .. }
function chainPosition(owner) {
  const state = actorState(owner, stablecoinProgram);
  if (!state) return null;
  equal(state[0], 1, "chain: a position");
  return { collateral: u128(state, 65), normalizedDebt: u128(state, 81) };
}

// TokenState::Holding { definition, balance }
function chainBalance(holding) {
  const state = actorState(holding, tokenProgram);
  if (!state) return 0n;
  equal(state[0], 1, "chain: a holding");
  return u128(state, 33);
}

function equal(actual, expected, what) {
  if (actual !== expected) throw new Error(`${what}: expected ${expected}, got ${actual}`);
}

// ---- the tests -------------------------------------------------------------------------

const TILE = "sidebar.app.stablecoin_ui";
let first = "";
let second = "";

async function openApp(app) {
  if ((await shown(app, "stablecoinApp")) === null) await click(app, TILE, 60000);
  await waitShown(app, "stablecoinApp", 60000);
  if ((await backend(app, "backend !== null && backend.isWalletOpen")) !== true) {
    await click(app, "walletConnectButton", 60000);
    await waitShown(app, "unlockWalletPasswordField");
    await type(app, "unlockWalletPasswordField", password);
    await click(app, "unlockWalletButton");
  }
  await app.waitFor(async () => {
    if ((await backend(app, "backend.positionsLoaded")) !== true) throw new Error("not loaded");
  }, { timeout: 120000, interval: 1000, description: "positions to be read" });
}

// The page when an action says it is done, without waiting: it must already show what the
// chain has. "Closed", zero or the numbers from before would each mislead.
async function pageAgrees(app, owner) {
  const onChain = chainPosition(owner);
  equal(await backend(app, "ownerId"), owner, "page: the account");
  if (onChain === null) {
    equal(await shown(app, "stablePositionCard"), null, "page: a card for a closed position");
    const empty = await shown(app, "stableNoPosition");
    equal(await evaluate(app, empty, "title"), "This position is closed", "page: title");
    return;
  }
  if ((await shown(app, "stablePositionCard")) === null) throw new Error("page: done, but the position isn't shown");
  equal(await shown(app, "stableOldNumbers"), null, "page: a warning about old numbers");
  const value = async (name) => BigInt(await evaluate(app, await shown(app, name), "full"));
  equal(await value("stableCollateral"), onChain.collateral, "page: collateral");
  // The page shows the debt with its fee: a little over the stored amount, in millionths.
  const [whole, fraction = ""] = (await evaluate(app, await shown(app, "stableDebt"), "full")).split(".");
  const debt = BigInt(whole + fraction.padEnd(6, "0"));
  const stored = onChain.normalizedDebt * 1000000n;
  if (debt < stored || debt > stored + stored / 1000n + 1n || (debt === 0n) !== (stored === 0n))
    throw new Error(`page: debt ${whole}.${fraction}, chain: ${onChain.normalizedDebt} before the fee`);
  const listed = (await backend(app, "backend.positions")).find((position) => position.ownerId === owner);
  equal(BigInt(listed.standing.normalizedDebtAmount), onChain.normalizedDebt, "page: debt before the fee");
}

// One operation on the position page.
async function change(app, owner, operation, amount) {
  await openApp(app);
  await showPosition(app, owner);
  await click(app, `stableAction_${operation}`);
  await type(app, "stableAmount", amount);
  await waitShown(app, "stablePreview", 60000);
  await shot(app, `${operation}-preview`);
  await click(app, "stableOperationSubmit", 60000);
  await finish(app, operation);
  await pageAgrees(app, owner);
  await shot(app, `${operation}-done`);
  return chainPosition(owner);
}

async function openPosition(app, collateral, mint) {
  const known = (await backend(app, "backend.positions")).map((position) => position.ownerId);
  if ((await shown(app, "stableBack")) !== null) await click(app, "stableBack");
  await click(app, known.length === 0 ? "stableOpenFirst" : "stableOpenPosition");
  await type(app, "stableOpenCollateral", collateral);
  if (mint) await type(app, "stableOpenMint", mint);
  await waitShown(app, "stablePreview", 60000);
  await shot(app, mint ? "open-with-mint-preview" : "open-preview");
  await click(app, "stableOpenSubmit", 60000);
  await finish(app, "open");
  if ((await shown(app, "stablePositionCard")) === null) {
    const instead = await shown(app, "stableNoPosition");
    throw new Error(`page: opened, but it shows ${instead === null ? "nothing" : await evaluate(app, instead, "title")}`);
  }
  // Not from the list: the account the page itself was given.
  await pageAgrees(app, await backend(app, "ownerId"));
  let owner = "";
  await app.waitFor(async () => {
    const added = (await backend(app, "backend.positions")).filter((position) => !known.includes(position.ownerId));
    if (added.length !== 1) throw new Error(`${added.length} new positions`);
    owner = added[0].ownerId;
  }, { timeout: 30000, interval: 1000, description: "the new position in the list" });
  return owner;
}

async function showPosition(app, owner) {
  const root = await waitShown(app, "stablecoinApp");
  await evaluate(app, root, `(function () { show("position", ${JSON.stringify(owner)}); return true })()`);
  await waitShown(app, "stablePositionCard");
}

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
  await click(app, "stableOperationSubmit", 60000);
  await waitShown(app, "stableFlow");
  await shot(app, "closing");
  const flow = await finish(app, "close");
  equal(flow.steps.map((step) => step.name).join(), "repay,withdraw,close", "app: steps");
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

const limitsOf = async (app, owner) => (await backend(app, "backend.positions")).find((position) => position.ownerId === owner);

// Fills in the form and reads the most that may be minted from the text beside the field.
async function openForm(app, collateral) {
  await openApp(app);
  if ((await shown(app, "stableBack")) !== null) await click(app, "stableBack");
  await click(app, "stableOpenPosition");
  await type(app, "stableOpenCollateral", collateral);
  await waitShown(app, "stablePreview", 60000);
  const field = await waitShown(app, "stableOpenMint");
  const hint = await evaluate(app, field, "(function () { var p = this; while (p && p.hint === undefined) p = p.parent; return p.hint }).call(this)");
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
  const hint = await evaluate(app, await waitShown(app, "stableAmount"), "(function () { var p = this; while (p && p.hint === undefined) p = p.parent; return p.hint }).call(this)");
  equal((/The limit is ([0-9,]+)/.exec(hint) || ["", ""])[1].replaceAll(",", ""), suggested, "app: the limit it names");
  await type(app, "stableAmount", suggested);
  await click(app, "stableOperationSubmit", 60000);
  await finish(app, operation);
  await pageAgrees(app, owner);
  await shot(app, `maximum-${operation}`);
}

run();
