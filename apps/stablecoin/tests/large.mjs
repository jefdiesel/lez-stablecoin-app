// The main actions at a size where the fee of one block is many units: what the app offers
// at one read must still pass some blocks later, at the first click. Needs what
// positions.mjs needs. With the default fee a debt of 1,000,000,000 grows by more than 20
// units a block, and what is left of it must be zero or at least the minimum debt.

import {
  backend, blocksPass, chainBalance, chainHeight, chainPosition, click, equal, evaluate, finish, openApp, openPosition, pageAgrees,
  run, shot, showPosition, shown, test, type, waitShown,
} from "./support.mjs";

const BLOCKS = 4;
let owner = "";
let second = "";

// Fills in one action, lets blocks pass, and clicks once.
async function later(app, position, operation, fill) {
  await openApp(app);
  await showPosition(app, position);
  await click(app, `stableAction_${operation}`);
  await fill();
  const button = await waitShown(app, "stableOperationSubmit");
  await app.waitFor(async () => {
    if ((await evaluate(app, button, "enabled")) !== true) throw new Error("disabled");
  }, { timeout: 60000, interval: 300, description: `${operation} to be ready` });
  await shot(app, `large-${operation}-ready`);
  const from = await chainHeight();
  await blocksPass(BLOCKS);
  await click(app, "stableOperationSubmit", 3000);
  // The app either starts or says why not.
  await app.waitFor(async () => {
    const flow = await backend(app, "backend.flow");
    if (flow.kind === operation && flow.state) return;
    const error = await shown(app, "stableOperationError");
    if (error !== null) {
      await shot(app, `large-${operation}-refused`);
      console.log(`    refused: ${await evaluate(app, error, "message")}`);
    }
    throw new Error("not started");
  }, { timeout: 30000, interval: 1000, description: `${operation} to start at the first click` });
  const flow = await finish(app, operation);
  await pageAgrees(app, position);
  await shot(app, `large-${operation}-done`);
  console.log(`    clicked ${(await chainHeight()) - from >= BLOCKS ? `${BLOCKS} blocks or more` : "too few blocks"} after the preview`);
  await click(app, "stableFlowDismiss");
  return flow;
}
const suggested = (app) => async () => click(app, "stableAmountMax");
const typed = (app, amount) => async () => type(app, "stableAmount", amount);
const stablecoins = async (app) => chainBalance((await backend(app, "backend.stablecoinHoldings"))[0].id);

test("large: opens and mints 1,000,000,000", async (app) => {
  await openApp(app);
  owner = await openPosition(app, "3,000,000,000", "1,000,000,000");
  second = await openPosition(app, "6,000,000,000", "2,000,000,000");
  if (chainPosition(owner).normalizedDebt < 990000000n) throw new Error("chain: the debt");
});

test("large: adds collateral, repays a part", async (app) => {
  await later(app, second, "deposit", typed(app, "1,000,000,000"));
  equal(chainPosition(second).collateral, 7000000000n, "chain: collateral");
  const before = chainPosition(second).normalizedDebt;
  await later(app, second, "repay", typed(app, "500,000,000"));
  const repaid = before - chainPosition(second).normalizedDebt;
  if (repaid < 495000000n || repaid > 500000000n) throw new Error(`chain: the debt fell by ${repaid}`);
});

test("large: mints and withdraws what is suggested", async (app) => {
  await later(app, second, "mint", suggested(app));
  const { standing } = (await backend(app, "backend.positions")).find((row) => row.ownerId === second);
  if (!(parseFloat(standing.marginPercent) >= 19.99)) throw new Error(`margin after the suggested mint: ${standing.marginPercent}`);
  await later(app, second, "deposit", typed(app, "1,000,000,000"));
  const before = chainPosition(second).collateral;
  await later(app, second, "withdraw", suggested(app));
  if (chainPosition(second).collateral >= before) throw new Error("chain: nothing was withdrawn");
});

test("large: repays all", async (app) => {
  const debt = chainPosition(owner).normalizedDebt;
  const before = await stablecoins(app);
  await later(app, owner, "repay", suggested(app));
  const burned = before - (await stablecoins(app));
  equal(chainPosition(owner).normalizedDebt, 0n, "chain: debt");
  // Only what was owed, not all that was authorised.
  if (burned < 1000000000n || burned > 1000000000n + 100000n) throw new Error(`chain: burned ${burned}`);
  console.log(`    a debt of ${debt} before the fee cost ${burned}`);
});

test("large: repays all and closes", async (app) => {
  await later(app, owner, "mint", typed(app, "1,000,000,000"));
  const before = await stablecoins(app);
  const flow = await later(app, owner, "close", async () => {});
  equal(flow.steps.map((step) => `${step.name} ${step.status}`).join(), "repay done,withdraw done,close done", "app: steps");
  equal(chainPosition(owner), null, "chain: the position");
  console.log(`    closing burned ${before - (await stablecoins(app))}`);
});

run();
