// One loan from beginning to end through the running app, on a network that isn't ours to
// reset: open, mint, deposit, repay a part, withdraw, repay all and close. Blocks may take
// minutes. Each case continues where the last one ended, so that a stop costs nothing:
//
//   loan.mjs                    all of it
//   loan.mjs "loan: deposits"   one step
//
// It takes a picture before the click, while the transaction waits and at the end, and
// writes each transaction with its block and what the network holds after it to
// $STABLECOIN_E2E_OUTPUT/loan.json. It reads the network over its own RPC, not through
// the app; with STABLECOIN_ENGINE_ID set it keeps that account's state too. Needs a wallet
// with the network fee, collateral, and a few more stablecoins than the loan mints, for its
// fee; otherwise what positions.mjs needs. Amounts are in base units, by default for tokens
// with 18 decimals.

import { existsSync, mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { resolve } from "node:path";
import {
  backend, click, equal, evaluate, openApp, output, pageAgrees, run, shot, showPosition, shown, test, type, waitShown,
} from "./support.mjs";

const rpc = process.env.STABLECOIN_SEQUENCER_RPC_URL;
const stablecoin = process.env.STABLECOIN_PROGRAM_ID;
const token = process.env.TOKEN_PROGRAM_ID;
const unit = 10n ** BigInt(process.env.STABLECOIN_LOAN_DECIMALS || "18");
const amounts = { open: 600n * unit, mint: 200n * unit, deposit: 60n * unit, repay: 50n * unit, withdraw: 100n * unit };
const PATIENCE = 45 * 60 * 1000;
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));

mkdirSync(output, { recursive: true });
const file = resolve(output, "loan.json");
const record = existsSync(file) ? JSON.parse(readFileSync(file, "utf8")) : { stablecoin, token, steps: [] };
const save = () => writeFileSync(file, JSON.stringify(record, (_, value) => (typeof value === "bigint" ? String(value) : value), 1));

// ---- the network -----------------------------------------------------------------------

async function ask(method, ...params) {
  for (let attempt = 1; ; ++attempt) {
    try {
      const answer = await fetch(rpc, {
        method: "POST", headers: { "content-type": "application/json" }, signal: AbortSignal.timeout(30000),
        body: JSON.stringify({ jsonrpc: "2.0", id: 1, method, params }),
      });
      const { result, error } = await answer.json();
      if (error) throw new Error(JSON.stringify(error));
      return result;
    } catch (error) {
      if (attempt === 40) throw new Error(`${method}: ${error.message}`);
      await sleep(15000);
    }
  }
}
async function stateOf(account, program) {
  const { data } = await ask("getAccount", account);
  const bytes = (data.actor_states || {})[program];
  return bytes ? Buffer.from(bytes) : null;
}
const u128 = (bytes, at) => (bytes.readBigUInt64LE(at + 8) << 64n) | bytes.readBigUInt64LE(at);
async function positionOf(owner) {
  const state = await stateOf(owner, stablecoin);
  return state && { collateral: u128(state, 65), normalizedDebt: u128(state, 81) };
}
async function balanceOf(holding) {
  const state = await stateOf(holding, token);
  return state ? u128(state, 33) : 0n;
}
async function balances(app) {
  const sum = async (list) => {
    let total = 0n;
    for (const { id } of await backend(app, list)) total += await balanceOf(id);
    return total;
  };
  return { collateral: await sum("backend.collateralHoldings"), stablecoins: await sum("backend.stablecoinHoldings") };
}

// ---- the app ---------------------------------------------------------------------------

async function settle(app, kind) {
  const began = Date.now();
  const seen = [];
  let flow;
  for (let last = "", waits = 0; ; await sleep(1000)) {
    flow = await backend(app, "backend.flow");
    if (flow.kind !== kind) {
      // The click asks for the preview once more before anything is sent.
      if (Date.now() - began < 120000) continue;
      throw new Error(`${kind} wasn't started`);
    }
    const now = `${flow.state} ${flow.error} ${flow.steps.map((step) => `${step.name}:${step.status}`).join(" ")}`;
    if (now !== last) {
      seen.push({ seconds: Math.round((Date.now() - began) / 1000), state: now.replace("  ", " ") });
      console.log(`    ${String(seen.at(-1).seconds).padStart(5)} s  ${seen.at(-1).state}`);
      last = now;
      if (flow.state === "unknown") await shot(app, `${kind}-unknown`);
      else if (flow.steps.some((step) => step.status === "pending") && waits++ === 0) await shot(app, `${kind}-sent`);
    }
    if (flow.state === "done" || flow.state === "failed") break;
    if (Date.now() - began > PATIENCE) throw new Error(`${kind} isn't settled: ${now}`);
  }
  return { flow, seen };
}

async function act(app, kind, amount, start) {
  await openApp(app);
  if ((await shown(app, "stableFlowDismiss")) !== null) await click(app, "stableFlowDismiss");
  const before = await balances(app);
  await start();
  await waitShown(app, "stablePreview", 120000);
  const button = kind === "open" ? "stableOpenSubmit" : "stableOperationSubmit";
  const id = await waitShown(app, button);
  await app.waitFor(async () => {
    if ((await evaluate(app, id, "enabled")) !== true) throw new Error("disabled");
  }, { timeout: 180000, interval: 500, description: `${button} to be enabled` });
  await shot(app, `${kind}-preview`);
  await click(app, button, 60000);
  const { flow, seen } = await settle(app, kind);
  const step = { kind, amount, state: flow.state, error: flow.error, seen, transactions: [], before };
  for (const { name, status, transactionId, feePaid } of flow.steps) {
    const sent = transactionId ? { receipt: await ask("getTransactionReceipt", transactionId), block: (await ask("getTransaction", transactionId))?.[1] } : {};
    step.transactions.push({ name, status, id: transactionId, feePaid, ...sent });
  }
  if (kind === "open") record.owner = await backend(app, "ownerId");
  step.position = await positionOf(record.owner);
  step.after = await balances(app);
  // As stored, for `spel inspect --type StablecoinState --data`: when the fee was last added.
  if (process.env.STABLECOIN_ENGINE_ID) step.engine = (await stateOf(process.env.STABLECOIN_ENGINE_ID, stablecoin))?.toString("hex");
  step.time = new Date().toISOString();
  record.steps.push(step);
  save();
  await shot(app, `${kind}-done`);
  equal(flow.state, "done", `app: ${kind} (${flow.error})`);
  await pageAgrees(app, record.owner);
  for (const sent of step.transactions) equal(sent.receipt.success, true, `chain: ${sent.name}`);
  return step;
}

const onPage = (app, kind, amount) => act(app, kind, amount, async () => {
  await showPosition(app, record.owner);
  // Open from an earlier try.
  if ((await shown(app, "stableOperationCancel")) !== null) await click(app, "stableOperationCancel");
  await click(app, `stableAction_${kind}`);
  if (amount !== undefined) await type(app, "stableAmount", String(amount));
});
// The stored debt leaves out the fee, so it is a little less than what was minted.
const near = (actual, expected, what) => {
  if (actual > expected || actual < expected - expected / 100n) throw new Error(`${what}: ${actual}, not about ${expected}`);
};

test("loan: opens", async (app) => {
  const { position, before, after } = await act(app, "open", amounts.open, async () => {
    await click(app, (await backend(app, "backend.positions")).length === 0 ? "stableOpenFirst" : "stableOpenPosition");
    await click(app, "stableFromPublic");
    await type(app, "stableOpenCollateral", String(amounts.open));
  });
  equal(position.collateral, amounts.open, "chain: collateral");
  equal(position.normalizedDebt, 0n, "chain: debt");
  equal(before.collateral - after.collateral, amounts.open, "chain: collateral paid");
});
test("loan: mints", async (app) => {
  const { position, before, after } = await onPage(app, "mint", amounts.mint);
  near(position.normalizedDebt, amounts.mint, "chain: debt");
  equal(after.stablecoins - before.stablecoins, amounts.mint, "chain: stablecoins received");
});
test("loan: deposits", async (app) => {
  const { position } = await onPage(app, "deposit", amounts.deposit);
  equal(position.collateral, amounts.open + amounts.deposit, "chain: collateral");
});
test("loan: repays a part", async (app) => {
  const { position, before, after } = await onPage(app, "repay", amounts.repay);
  near(position.normalizedDebt, amounts.mint - amounts.repay, "chain: debt");
  const paid = before.stablecoins - after.stablecoins;
  if (paid > amounts.repay || paid < amounts.repay - 10n) throw new Error(`chain: paid ${paid}`);
});
test("loan: withdraws", async (app) => {
  const { position, before, after } = await onPage(app, "withdraw", amounts.withdraw);
  equal(position.collateral, amounts.open + amounts.deposit - amounts.withdraw, "chain: collateral");
  equal(after.collateral - before.collateral, amounts.withdraw, "chain: collateral received");
});
test("loan: repays all and closes", async (app) => {
  const { position, before, after, transactions } = await onPage(app, "close");
  equal(position, null, "chain: the position");
  equal(transactions.map((sent) => sent.name).join(), "repay,withdraw,close", "app: transactions");
  equal(after.collateral - before.collateral, amounts.open + amounts.deposit - amounts.withdraw, "chain: collateral received");
  console.log(`    closing burned ${before.stablecoins - after.stablecoins}`);
});

run();
