// A position of this wallet is liquidated, and its owner claims what is left, on a local chain
// with RFP-014's programs. `private.mjs` opened the position first (PRIVATE_PART=fund,open). Others
// act through local-liquidated.sh; what the page shows is compared with the chain read by `spel`.
//
// Environment as for positions.mjs, and the one of local-liquidated.sh. LIQUIDATED_PART picks one
// part: before, sale, claim, after. LIQUIDATED_MISSING=<text> only checks the one line that a
// Basecamp without the auction module, or without its settings, shows.

import { execFileSync } from "node:child_process";
import { fileURLToPath } from "node:url";
import { backend, blocksPass, chainBalance, chainPosition, click, equal, evaluate, openApp, reveal, run, shot, shown, test, waitShown } from "./support.mjs";

const parts = (process.env.LIQUIDATED_PART || "before,sale,claim,after").split(",");
const MINUTES = 60000;
const others = (...args) => execFileSync(fileURLToPath(new URL("./local-liquidated.sh", import.meta.url)), args, { encoding: "utf8" }).trim();
const auction = (owner) => JSON.parse(others("auction", owner));
const found = (app) => backend(app, "backend.liquidations");
const number = (text) => String(text).replace(/[^0-9]/g, "");

async function positions(app) {
  await openApp(app);
  await click(app, "stablePositionsTab");
  if ((await shown(app, "stableBack")) !== null) await click(app, "stableBack");
}
// The page asks the chain again by itself, with every read of the protocol.
async function until(app, what, good, minutes = 5) {
  let now;
  await app.waitFor(async () => {
    now = await found(app);
    if (!good(now)) throw new Error(JSON.stringify(now));
  }, { timeout: minutes * MINUTES, interval: 1000, description: what });
  return now;
}
const line = async (app) => evaluate(app, await waitShown(app, "stableLiquidationsLine", MINUTES), "text");
const value = async (app, name) => number(await evaluate(app, await waitShown(app, name), "full"));

if (process.env.LIQUIDATED_MISSING !== undefined) {
  test("liquidated: one quiet line says what is missing", async (app) => {
    await positions(app);
    const text = await line(app);
    console.log(text);
    await reveal(app, "stableLiquidationsLine");
    await shot(app, "liquidated-missing");
    equal(text.includes(process.env.LIQUIDATED_MISSING), true, `the line: ${text}`);
    equal(await shown(app, "stableLiquidated"), null, "no empty card");
    equal(/none of your positions|nothing was/i.test(text), false, "claims nothing");
  });
}
const part = (name, title, body) => {
  if (process.env.LIQUIDATED_MISSING === undefined && parts.includes(name)) test(`liquidated: ${title}`, body);
};

let owner = process.env.LIQUIDATED_OWNER || "";
// The one private.mjs opened, by its collateral. LIQUIDATED_OWNER names it once that is gone.
const own = async (app) => owner || (owner = (await backend(app, "backend.positions"))
  .find((row) => row.standing.collateralAmount === process.env.PRIVATE_COLLATERAL).ownerId);

part("before", "nothing is said to be complete before all blocks were read", async (app) => {
  await positions(app);
  const first = await until(app, "the first answer", (now) => now.state === "ready");
  if (first.coverage !== "complete") {
    equal(/so far, but not all blocks|Not all blocks|Looking for/.test(await line(app)), true, `the line: ${await line(app)}`);
    await shot(app, "liquidated-not-all");
    await click(app, "stableLook");
  }
  await until(app, "all blocks", (now) => now.coverage === "complete", 20);
  equal(/None of your positions was liquidated, up to block/.test(await line(app)), true, `the line: ${await line(app)}`);
  await shot(app, "liquidated-none");
});

part("sale", "the sale shows what the chain has", async (app) => {
  await positions(app);
  const id = await own(app);
  console.log(`LIQUIDATED_OWNER=${id}`);
  const was = chainPosition(id);
  // Its debt grows by the fee until it is below the ratio. Until then the program refuses.
  for (let tries = 0; ; ++tries) {
    try { others("liquidate", id); break; } catch (error) {
      const said = String(error.stdout);
      if (!said.includes("not undercollateralized") || tries > 90) throw new Error(said.slice(-900));
      await new Promise((done) => setTimeout(done, 30000));
    }
  }
  equal(chainPosition(id) === null || chainPosition(id).collateral === 0n, true, "chain: nothing is left in the position");
  const now = await until(app, "the liquidation", (state) => state.rows?.some((row) => row.positionId === id));
  console.log(JSON.stringify(now));
  const chain = auction(id);
  equal(await value(app, "stableSeized"), String(was.collateral), "the collateral taken");
  equal(await value(app, "stableSeized"), String(chain.collateral_seized), "chain: the collateral taken");
  equal(await value(app, "stableCleared"), String(chain.debt_to_cover), "chain: the debt cleared");
  equal(await value(app, "stablePenalty"), String(chain.reward), "chain: the reward");
  await reveal(app, "stableLiquidated");
  await shot(app, "liquidated-sale");
  equal(await shown(app, "stableClaim"), null, "nothing to claim while it is sold");
  await claimAnyway(app);
  // The whole debt in one bid. What it doesn't need comes back to the bidder.
  others("bid", id, String(chain.debt_to_cover));
});

// Asks for a claim although the page has no button for it now, and returns what it then says.
async function claimAnyway(app) {
  const card = await waitShown(app, "stableLiquidated");
  await evaluate(app, card, "(function () { ask(); return true })()");
  await app.waitFor(async () => {
    if ((await evaluate(app, card, "working")) === true) throw new Error("working");
  }, { timeout: MINUTES, interval: 300, description: "the answer" });
  equal(await evaluate(app, card, "plan === null"), true, "no claim is offered");
  const said = await evaluate(app, card, "problem");
  console.log(`a claim now: ${said}`);
  equal(said !== "", true, "a reason is given");
  return said;
}

part("claim", "the owner claims what is left, once", async (app) => {
  await positions(app);
  const id = await own(app);
  const now = await until(app, "the end of the sale", (state) => state.rows?.some((row) => row.positionId === id && row.status === "claimable"));
  const chain = auction(id);
  const left = BigInt(chain.collateral_seized) - BigInt(chain.reward) - BigInt(chain.collateral_sold) - BigInt(chain.collateral_claimed);
  equal(await value(app, "stableReturned"), String(left), "chain: what is left");
  await reveal(app, "stableClaim");
  await shot(app, "liquidated-claimable");
  await click(app, "stableClaim");
  await waitShown(app, "stableClaimPublic", MINUTES);
  equal(/without a proof/.test(await evaluate(app, await waitShown(app, "stableClaimPublic"), "text")), true, "what becomes public");
  equal(BigInt(await value(app, "stableClaimFee")) > 0n, true, "the fee");
  await reveal(app, "stableClaim");
  await shot(app, "liquidated-claim-fee");
  await click(app, "stableClaim");
  let flow;
  await app.waitFor(async () => {
    flow = await backend(app, "backend.flow");
    if (flow.kind !== "claim" || flow.state === "running") throw new Error(`${flow.kind} ${flow.state}`);
  }, { timeout: 10 * MINUTES, interval: 500, description: "the claim to finish" });
  console.log(JSON.stringify(flow));
  await shot(app, "liquidated-claimed");
  equal(flow.state, "done", `the claim ${flow.error}`);
  const after = auction(id);
  equal(String(after.collateral_claimed), String(left), "chain: claimed");
  equal(chainBalance(id), left, "chain: the collateral is on the position's account");
  const then = await until(app, "the claim to show", (state) => state.rows?.some((row) => row.positionId === id && row.status === "finished"));
  equal(await shown(app, "stableClaim"), null, "no second claim on the page");
  equal(then.rows.length, now.rows.length, "the same liquidations");
  await claimAnyway(app);
  await reveal(app, "stableLiquidated");
  await shot(app, "liquidated-finished");
});

part("after", "closing takes everything to private accounts", async (app) => {
  await positions(app);
  const id = await own(app);
  const before = await backend(app, "backend.privateFunds");
  const waits = chainBalance(id);
  const root = await waitShown(app, "stablecoinApp");
  await evaluate(app, root, `(function () { show("position", ${JSON.stringify(id)}); return true })()`);
  await waitShown(app, "stablePositionCard");
  await shot(app, "liquidated-position");
  await click(app, "stableAction_close");
  await waitShown(app, "stablePrivateSteps", 5 * MINUTES);
  await reveal(app, "stablePrivateSteps");
  await shot(app, "liquidated-close-steps");
  await click(app, "stableOperationSubmit", 5 * MINUTES);
  let flow;
  await app.waitFor(async () => {
    flow = await backend(app, "backend.flow");
    if (flow.kind !== "close" || flow.state === "running") throw new Error(`${flow.kind} ${flow.state}`);
  }, { timeout: 90 * MINUTES, interval: 1000, description: "the closing to finish" });
  console.log(JSON.stringify(flow));
  equal(flow.state, "done", `the closing ${flow.error}`);
  await blocksPass(2);
  equal(chainPosition(id), null, "chain: the position");
  equal(chainBalance(id), 0n, "chain: collateral on its account");
  let after;
  await app.waitFor(async () => {
    after = await backend(app, "backend.privateFunds");
    if (BigInt(after.collateral) !== BigInt(before.collateral) + waits) throw new Error(JSON.stringify(after));
  }, { timeout: 5 * MINUTES, interval: 1000, description: "the collateral on a private account" });
  equal((after.exposed || []).some((row) => row.id === id), false, "something left on the position's account");
  equal((after.unfinished || []).length, 0, "unfinished actions");
  await click(app, "stablePositionsTab");
  if ((await shown(app, "stableBack")) !== null) await click(app, "stableBack");
  // What happened stays readable when the position is gone.
  await waitShown(app, "stableLiquidated", 5 * MINUTES);
  await shot(app, "liquidated-after");
});

run();
