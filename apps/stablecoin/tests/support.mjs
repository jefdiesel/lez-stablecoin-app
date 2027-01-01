// What the end-to-end suites share: driving the app through the inspector, and reading the
// chain with the `wallet` CLI, not through the app. See positions.mjs for the environment.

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
export const walletHome = required("LEE_WALLET_HOME_DIR");
const stablecoinProgram = required("STABLECOIN_PROGRAM_ID");
const tokenProgram = required("TOKEN_PROGRAM_ID");
export const walletBin = process.env.STABLECOIN_E2E_WALLET || "wallet";
export const password = process.env.STABLECOIN_E2E_PASSWORD || "e2e";
export const output = process.env.STABLECOIN_E2E_OUTPUT
  ? resolve(process.env.STABLECOIN_E2E_OUTPUT)
  : fileURLToPath(new URL("./screenshots/", import.meta.url));

// A transaction waits for a block (15 s on the standalone sequencer), and an action can
// need three.
export const ACTION_TIMEOUT = 240000;

// ---- the app ---------------------------------------------------------------------------

export async function evaluate(app, objectId, expression) {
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

export async function shown(app, name) {
  const result = await app.findByProperty("objectName", name);
  for (const match of result.matches || []) {
    try {
      if ((await evaluate(app, match.id, SHOWN)) === true) return match.id;
    } catch { /* not an Item */ }
  }
  return null;
}

export async function waitShown(app, name, timeout = 20000) {
  let id = null;
  await app.waitFor(async () => {
    id = await shown(app, name);
    if (id === null) throw new Error(`${name} is not shown`);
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

export async function reveal(app, name) {
  const id = await waitShown(app, name);
  await evaluate(app, id, REVEAL);
  await new Promise((done) => setTimeout(done, 300));
  return id;
}

export async function click(app, name, timeout = 20000) {
  const id = await waitShown(app, name, timeout);
  await app.waitFor(async () => {
    if ((await evaluate(app, id, "enabled")) === true) return;
    // The reason is on the page, for the one who reads the log too.
    const said = (await shown(app, "stableOperationError")) ?? (await shown(app, "stableOpenError"));
    throw new Error(`disabled${said === null ? ", and no error is shown" : `: ${await evaluate(app, said, "message")}`}`);
  }, { timeout, interval: 300, description: `${name} to be enabled` });
  await evaluate(app, id, REVEAL);
  await new Promise((done) => setTimeout(done, 200));
  const result = await app.inspector.send("click", { objectId: id });
  if (result.error) throw new Error(`click ${name}: ${result.error}`);
}

export async function type(app, name, value) {
  const id = await waitShown(app, name);
  const result = await app.inspector.send("setProperty", { objectId: id, property: "text", value });
  if (result.error) throw new Error(`type into ${name}: ${result.error}`);
}

export async function shot(app, name) {
  const image = (await app.screenshot()).image;
  if (!image) throw new Error("no screenshot");
  await mkdir(output, { recursive: true });
  await writeFile(resolve(output, `${name}.png`), Buffer.from(image, "base64"));
}

// What the backend tells the view, as JSON.
export async function backend(app, expression) {
  const root = await waitShown(app, "stablecoinApp");
  return JSON.parse(await evaluate(app, root, `JSON.stringify(${expression})`));
}

export async function finish(app, kind) {
  let flow;
  let refused = "";
  let seen = 0;
  await app.waitFor(async () => {
    flow = await backend(app, "backend.flow");
    if (flow.kind === kind && flow.state !== "running") return;
    // Not begun, and the page goes on saying why. Just after a click it can still be the text from before.
    for (const name of ["stableOpenError", "stableOperationError"]) {
      const error = flow.kind === kind ? null : await shown(app, name);
      if (error !== null) { refused = await evaluate(app, error, "message"); seen += 1; }
    }
    if (seen < 25) throw new Error(`${flow.kind} ${flow.state}`);
  }, { timeout: ACTION_TIMEOUT, interval: 200, description: `${kind} to finish` });
  if (seen >= 25) throw new Error(`${kind} wasn't started: ${refused}`);
  if (flow.state !== "done") throw new Error(`${kind} failed: ${JSON.stringify(flow)}`);
  return flow;
}

// ---- the chain -------------------------------------------------------------------------

const sequencer = process.env.STABLECOIN_SEQUENCER_RPC_URL || "http://127.0.0.1:3040";
export async function chainHeight() {
  const answer = await fetch(sequencer, {
    method: "POST", headers: { "content-type": "application/json" },
    body: JSON.stringify({ jsonrpc: "2.0", id: 1, method: "getLastBlockId", params: [] }),
  });
  return Number((await answer.json()).result);
}
export async function blocksPass(count) {
  const start = await chainHeight();
  while ((await chainHeight()) < start + count) await new Promise((done) => setTimeout(done, 1000));
}

export function actorState(account, program) {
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
export function chainPosition(owner) {
  const state = actorState(owner, stablecoinProgram);
  if (!state) return null;
  equal(state[0], 1, "chain: a position");
  return { collateral: u128(state, 65), normalizedDebt: u128(state, 81) };
}

// TokenState::Holding { definition, balance }
export function chainBalance(holding) {
  const state = actorState(holding, tokenProgram);
  if (!state) return 0n;
  equal(state[0], 1, "chain: a holding");
  return u128(state, 33);
}

export function equal(actual, expected, what) {
  if (actual !== expected) throw new Error(`${what}: expected ${expected}, got ${actual}`);
}

// ---- both ---

export const TILE = "sidebar.app.stablecoin_ui";

export async function openApp(app) {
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
export async function pageAgrees(app, owner) {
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
export async function change(app, owner, operation, amount) {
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

export async function openPosition(app, collateral, mint) {
  const known = (await backend(app, "backend.positions")).map((position) => position.ownerId);
  if ((await shown(app, "stableBack")) !== null) await click(app, "stableBack");
  await click(app, known.length === 0 ? "stableOpenFirst" : "stableOpenPosition");
  await click(app, "stableFromPublic");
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

export async function showPosition(app, owner) {
  const root = await waitShown(app, "stablecoinApp");
  await evaluate(app, root, `(function () { show("position", ${JSON.stringify(owner)}); return true })()`);
  await waitShown(app, "stablePositionCard");
}

// What the text beside the shown amount field says.
export const hintOf = async (app, field) =>
  evaluate(app, await waitShown(app, field), "(function () { var p = this; while (p && p.hint === undefined) p = p.parent; return p.hint }).call(this)");

export const limitsOf = async (app, owner) =>
  (await backend(app, "backend.positions")).find((position) => position.ownerId === owner);

export { test, run };
