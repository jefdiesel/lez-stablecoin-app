// Someone who never held the stablecoin opens a position and mints: the app has to make a
// token account first, so it takes three transactions. Needs what positions.mjs needs, with
// a wallet that has the network fee and collateral, but no account for the stablecoin.
// local-newcomer.sh makes one.
// The wallet of local-chain.sh doesn't qualify: it deployed the program, which left one.

import { backend, chainBalance, chainPosition, equal, finish, openApp, openPosition, pageAgrees, run, shot, test } from "./support.mjs";

test("newcomer: opens and mints without a stablecoin account", async (app) => {
  await openApp(app);
  equal((await backend(app, "backend.stablecoinHoldings")).length, 0, "app: stablecoin accounts before");
  const owner = await openPosition(app, "40,000", "5,000");
  const flow = await finish(app, "open");
  equal(flow.steps.map((step) => `${step.name} ${step.status}`).join(), "open done,holding done,mint done", "app: steps");
  await pageAgrees(app, owner);
  await shot(app, "newcomer");
  const position = chainPosition(owner);
  equal(position.collateral, 40000n, "chain: collateral");
  if (position.normalizedDebt === 0n) throw new Error("chain: no debt");
  const holdings = await backend(app, "backend.stablecoinHoldings");
  equal(holdings.length, 1, "app: stablecoin accounts after");
  equal(chainBalance(holdings[0].id), 5000n, "chain: stablecoins received");
});

run();
