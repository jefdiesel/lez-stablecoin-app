// What the app does when things go wrong between a click and a block: another client
// changes the position, the protocol changes in the same block, the sequencer stops or
// restarts, the app restarts. After each, the chain must show that nothing was done twice
// and nothing the user didn't agree to.
//
// Needs what positions.mjs needs, a chain of its own, and
//   STABLECOIN_E2E_SIGNAL   a command called with STOP or CONT, and `sequencer`, `backend`
//                           or `module` (the processes of stablecoin_ui_backend and
//                           stablecoin_module). With HOLD it waits until the app has
//                           written its note about a transaction, and stops the process
//                           then. With KILL and START the sequencer ends and starts again
//                           from its own folder; run that case last
//   STABLECOIN_E2E_PAYER    a funded account of the wallet that isn't the app's fee payer
//
// The cases named "restart" are run by hand, one at a time, with the restart in between:
//   interruptions.mjs "before a restart"; restart the app; interruptions.mjs "after a restart"
//   interruptions.mjs "before a restart"; restart the app; interruptions.mjs "after a silent restart"

import { dirname } from "node:path";
import { fileURLToPath } from "node:url";
import { execFileSync, spawn } from "node:child_process";
import { readFileSync } from "node:fs";
import {
  ACTION_TIMEOUT, backend, blocksPass, password, chainPosition, click, equal, evaluate, finish, openApp, openPosition, pageAgrees, reveal, run, shot,
  showPosition, shown, test, TILE, type, waitShown, walletBin, walletHome,
} from "./support.mjs";

const signal = (what, target) => execFileSync(process.env.STABLECOIN_E2E_SIGNAL, [what, target], { stdio: "pipe" });
const environment = { ...process.env, WORK_DIR: dirname(walletHome), FEE_PAYER: process.env.STABLECOIN_E2E_PAYER };
const script = (name) => fileURLToPath(new URL(`./${name}`, import.meta.url));
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));

// The second client: the same owner's key, not through the app.
function otherClientMints(owner, holding, amount) {
  execFileSync(script("local-direct.sh"), ["mint", owner, holding, String(amount)], { stdio: "pipe", env: environment });
}
const administrator = (...change) => execFileSync(script("local-admin.sh"), change, { stdio: "pipe", env: environment });

async function flowUntil(app, wanted, what, timeout = ACTION_TIMEOUT) {
  let flow;
  await app.waitFor(async () => {
    flow = await backend(app, "backend.flow");
    if (!wanted(flow)) throw new Error(JSON.stringify(flow));
  }, { timeout, interval: 100, description: what });
  return flow;
}
const messageOf = async (app, name) => evaluate(app, await waitShown(app, name, 60000), "message");

// A mint filled in, previewed and tried out by the wallet: ready to click.
async function readyToMint(app, owner, amount) {
  await showPosition(app, owner);
  await click(app, "stableAction_mint");
  await type(app, "stableAmount", String(amount));
  const button = await waitShown(app, "stableOperationSubmit");
  await app.waitFor(async () => {
    if ((await evaluate(app, button, "enabled")) !== true) throw new Error("disabled");
  }, { timeout: 60000, interval: 300, description: "the mint to be ready" });
}
// Takes the last action off the screen, one whose outcome nobody knows included.
async function dismiss(app) {
  if ((await shown(app, "stableFlowStop")) !== null) await click(app, "stableFlowStop");
  if ((await shown(app, "stableFlowDismiss")) !== null) await click(app, "stableFlowDismiss");
}

// On a protocol with a fee the stored debt is a little less than what was minted.
const minted = (before, after) => after.normalizedDebt - before.normalizedDebt;
function once(before, after, amount) {
  const debt = minted(before, after);
  if (debt > BigInt(amount) || debt < (BigInt(amount) * 99n) / 100n) throw new Error(`chain: the debt grew by ${debt}, not once by ${amount}`);
}

let owner = "";
async function position(app) {
  await openApp(app);
  await dismiss(app);
  if (owner !== "" && chainPosition(owner) !== null) return owner;
  owner = await openPosition(app, "90,000", "20,000");
  await dismiss(app);
  return owner;
}

test("interruptions: another client changes the position between preview and click", async (app) => {
  await position(app);
  const start = chainPosition(owner);
  await readyToMint(app, owner, 1000);
  otherClientMints(owner, (await backend(app, "backend.stablecoinHoldings"))[0].id, 3000);
  const theirs = chainPosition(owner);
  once(start, theirs, 3000);
  await click(app, "stableOperationSubmit");
  const says = await messageOf(app, "stableOperationError");
  if (!/Something changed/.test(says)) throw new Error(says);
  await shot(app, "changed-before-click");
  equal(chainPosition(owner).normalizedDebt, theirs.normalizedDebt, "chain: debt after the refused click");
  // Agreed to on the new numbers, it goes through.
  await click(app, "stableOperationSubmit", 60000);
  await finish(app, "mint");
  await pageAgrees(app, owner);
  once(theirs, chainPosition(owner), 1000);
});

test("interruptions: another client adds debt between two closing steps", async (app) => {
  await position(app);
  // A second position supplies the stablecoins the fee added.
  await openPosition(app, "90,000", "5,000");
  await dismiss(app);
  const holding = (await backend(app, "backend.stablecoinHoldings"))[0].id;
  await showPosition(app, owner);
  await click(app, "stableAction_close");
  await click(app, "stableOperationSubmit", 60000);
  await flowUntil(app, (flow) => (flow.steps || [{}])[0].status === "pending", "the repayment to be sent");
  signal("STOP", "backend");
  try {
    for (let tries = 0; chainPosition(owner).normalizedDebt !== 0n; ++tries) {
      if (tries > 60) throw new Error("the repayment was never included");
      await sleep(1000);
    }
    // The app can't be asked now.
    otherClientMints(owner, holding, 2000);
  } finally {
    signal("CONT", "backend");
  }
  const flow = await flowUntil(app, (now) => now.state === "failed", "the close to stop");
  equal(flow.error, "position_changed", "app: why it stopped");
  equal(flow.steps.map((step) => step.status).join(), "done,failed,waiting", "app: steps");
  await shot(app, "changed-between-steps");
  const after = chainPosition(owner);
  equal(after.collateral, 90000n, "chain: collateral");
  once({ normalizedDebt: 0n }, after, 2000);
  // It goes on from there, with a preview of the debt that is there now.
  await click(app, "stableFlowResume");
  await click(app, "stableOperationSubmit", 60000);
  await finish(app, "close");
  equal(chainPosition(owner), null, "chain: the position");
});

test("interruptions: the protocol is frozen in the block that takes the mint", async (app) => {
  await position(app);
  const before = chainPosition(owner);
  let flow = null;
  // Both have to land in one block, the freeze first. Which block it is is luck.
  for (let attempt = 1; attempt <= 6 && flow?.error !== "transaction_reverted"; ++attempt) {
    await readyToMint(app, owner, 1000);
    const freeze = spawn(script("local-admin.sh"), ["freeze"], { stdio: "ignore", env: environment });
    const ended = new Promise((done) => freeze.on("exit", done));
    await sleep(1500);
    await click(app, "stableOperationSubmit");
    await ended;
    flow = await flowUntil(app, (now) => now.state !== "running", "the mint to end").catch(() => null);
    console.log(`    attempt ${attempt}: ${flow ? `${flow.state} ${flow.error}` : "not started"}`);
    if (flow?.error === "transaction_reverted") await shot(app, "included-revert");
    administrator("unfreeze");
    if (flow?.error !== "transaction_reverted") await dismiss(app);
    if (flow?.state === "done") throw new Error("the mint was included before the freeze; its debt changes this case");
    if ((await shown(app, "stableOperationCancel")) !== null) await click(app, "stableOperationCancel");
    await evaluate(app, await waitShown(app, "stablecoinApp"), "(function () { runtime.watch(backend.refreshProtocol(), function () {}, function () {}); return true })()");
    await app.waitFor(async () => {
      if ((await backend(app, "backend.protocol.isFrozen")) !== false) throw new Error("frozen");
    }, { timeout: 60000, interval: 1000, description: "the freeze to end" });
  }
  equal(flow.error, "transaction_reverted", "app: the mint");
  if (!(BigInt(flow.steps.at(-1).feePaid) > 0n)) throw new Error("no fee for the reverted transaction");
  equal(chainPosition(owner).normalizedDebt, before.normalizedDebt, "chain: debt");
  await dismiss(app);
});

test("interruptions: another client uses the same fee payer just before the wallet sends", async (app) => {
  await position(app);
  const before = chainPosition(owner);
  // The funded account of the chain, which the app picks as well.
  const payer = /Fee payer: ([1-9A-HJ-NP-Za-km-z]+)/.exec(readFileSync(`${dirname(walletHome)}/chain.txt`, "utf8"))[1];
  await readyToMint(app, owner, 1000);
  // The app has read the nonces and written its note. The module hasn't sent anything yet.
  const held = spawn(process.env.STABLECOIN_E2E_SIGNAL, ["HOLD", "module"], { stdio: "ignore", env: environment });
  const isHeld = new Promise((done) => held.on("exit", done));
  await sleep(1000);
  await click(app, "stableOperationSubmit");
  await isHeld;
  let transfer = "";
  try {
    transfer = execFileSync(walletBin, ["auth-transfer", "send", "--from", `Public/${payer}`, "--to", `Public/${process.env.STABLECOIN_E2E_PAYER}`, "--amount", "1"], {
      encoding: "utf8", stdio: ["ignore", "pipe", "pipe"], env: { ...process.env, LEE_WALLET_HOME_DIR: walletHome, LEE_WALLET_PASSWORD: password, RISC0_DEV_MODE: "1" },
    });
    equal(chainPosition(owner).normalizedDebt, before.normalizedDebt, "chain: the mint wasn't sent yet");
  } finally {
    signal("CONT", "module");
  }
  console.log(`    ${/Transaction is included in block [0-9]+/.exec(transfer)}: the other client's`);
  const seen = [];
  const flow = await flowUntil(app, (now) => {
    const says = `${now.state} ${(now.steps || [{}])[0].status} ${now.error}`;
    if (seen.at(-1) !== says) seen.push(says);
    return now.state === "done" || now.state === "failed";
  }, "the mint to end");
  console.log(`    the app said: ${seen.join(" | ")}`);
  await shot(app, "same-fee-payer");
  equal(flow.state, "done", `app: state (${flow.error})`);
  once(before, chainPosition(owner), 1000);
});

test("interruptions: the sequencer pauses after the submission", async (app) => {
  await position(app);
  const before = chainPosition(owner);
  await readyToMint(app, owner, 1000);
  await click(app, "stableOperationSubmit");
  await flowUntil(app, (flow) => flow.state === "running" && flow.steps[0].status === "pending", "the mint to be sent");
  signal("STOP", "sequencer");
  try {
    // Past the three minutes the app waits before it says it doesn't know.
    const flow = await flowUntil(app, (now) => now.state !== "running", "the app to stop being sure", 420000);
    equal(flow.state, "unknown", "app: state without a sequencer");
    equal(flow.error, "inclusion_timeout", "app: why");
    await shot(app, "sequencer-paused");
  } finally {
    signal("CONT", "sequencer");
  }
  const flow = await flowUntil(app, (now) => now.state !== "unknown", "the mint to settle");
  equal(flow.state, "done", "app: state after the sequencer came back");
  once(before, chainPosition(owner), 1000);
  await pageAgrees(app, owner);
});

test("interruptions: the sequencer pauses while the wallet is sending", async (app) => {
  await position(app);
  const before = chainPosition(owner);
  await readyToMint(app, owner, 1000);
  await click(app, "stableOperationSubmit");
  await flowUntil(app, (flow) => flow.state === "running" && flow.steps[0].status === "submitting", "the wallet to start sending", 60000);
  signal("STOP", "sequencer");
  try {
    await sleep(150000);
  } finally {
    signal("CONT", "sequencer");
  }
  // Either the chain settles it, or it was never sent. The app can't know that, so it offers
  // to stop waiting.
  const flow = await flowUntil(app, (now) => now.state === "done" || now.state === "failed" || now.canStopWaiting === true,
    "the mint to settle, or the offer to stop waiting", 420000);
  await shot(app, "sequencer-paused-sending");
  let debt = minted(before, chainPosition(owner));
  console.log(`    ${flow.state} ${flow.error}; the debt grew by ${debt}`);
  if (flow.state !== "unknown") {
    if (flow.state === "done" || debt !== 0n) once(before, chainPosition(owner), 1000);
    if (debt !== 0n && ["wallet_submission_failed", "would_revert", "account_read_failed"].includes(flow.error))
      throw new Error(`the debt was taken on, and the app said ${flow.error}`);
    return;
  }
  // Not settled is not an end. The next mint takes the place the first one would need, so
  // after it the first can't arrive any more, and the debt must have grown by one of the two
  // or by both, as the chain now says for good.
  equal(debt, 0n, "chain: the debt of a mint the app knows nothing of");
  await blocksPass(4);
  equal(minted(before, chainPosition(owner)), 0n, "chain: the debt four blocks later");
  await click(app, "stableFlowStop");
  await readyToMint(app, owner, 2000);
  await waitShown(app, "stableEarlierNotice");
  await click(app, "stableOperationSubmit");
  await finish(app, "mint");
  await app.waitFor(async () => {
    const left = await backend(app, "backend.earlierTransactions");
    if (left.length !== 0) throw new Error(JSON.stringify(left));
  }, { timeout: 120000, interval: 1000, description: "the first mint to be settled" });
  await blocksPass(4);
  debt = minted(before, chainPosition(owner));
  console.log(`    settled: never sent; with the next mint of 2,000 the debt grew by ${debt}`);
  once(before, chainPosition(owner), 2000);
  equal((await backend(app, "backend.flow")).state, "done", "app: state at the end");
});

test("interruptions: the sequencer loses its queue", async (app) => {
  await position(app);
  let before;
  // It is killed with the mint in its queue. If a block was faster, once more.
  for (let attempt = 1; ; ++attempt) {
    before = chainPosition(owner);
    await readyToMint(app, owner, 1000);
    await click(app, "stableOperationSubmit");
    await flowUntil(app, (flow) => flow.state === "running" && flow.steps[0].status === "pending", "the mint to be sent");
    signal("KILL", "sequencer");
    await sleep(3000);
    signal("START", "sequencer");
    await app.waitFor(async () => { chainPosition(owner); }, { timeout: 300000, interval: 2000, description: "the sequencer to answer" });
    if (minted(before, chainPosition(owner)) === 0n) break;
    if (attempt === 5) throw new Error("the mint was included every time");
    await finish(app, "mint");
    await dismiss(app);
  }
  // Several blocks later it still isn't there, so the queue didn't survive.
  await sleep(60000);
  equal(minted(before, chainPosition(owner)), 0n, "chain: the debt after the restart");
  // The offer comes after three minutes; "not confirmed" once ten blocks came without it too.
  const flow = await flowUntil(app, (now) => now.state !== "running" && now.canStopWaiting === true, "the app to stop being sure");
  equal(flow.state, "unknown", "app: state");
  equal(flow.error, "inclusion_timeout", "app: why");
  await click(app, "stableFlowStop");
  await readyToMint(app, owner, 2000);
  const notice = await reveal(app, "stableEarlierNotice");
  if (!/this position can still go through/.test(await evaluate(app, notice, "title"))) throw new Error("app: the warning");
  await shot(app, "given-up");
  await click(app, "stableOperationSubmit");
  await finish(app, "mint");
  once(before, chainPosition(owner), 2000);
  // Its place is taken now: nothing is left to warn about.
  await app.waitFor(async () => {
    const left = await backend(app, "backend.earlierTransactions");
    if (left.length !== 0) throw new Error(JSON.stringify(left));
  }, { timeout: 60000, interval: 1000, description: "the warning to go" });
});

test("interruptions: before a restart, a mint is on its way", async (app) => {
  await position(app);
  await readyToMint(app, owner, 1000);
  await click(app, "stableOperationSubmit");
  await flowUntil(app, (flow) => flow.state === "running" && flow.steps[0].status === "pending", "the mint to be sent");
  signal("STOP", "sequencer");
  console.log(`    owner ${owner} debt ${(await backend(app, "backend.positions")).find((p) => p.ownerId === owner).standing.normalizedDebtAmount}`);
});

test("interruptions: after a restart, the mint is still known and blocks another", async (app) => {
  signal("CONT", "sequencer");
  await openApp(app);
  const flow = await flowUntil(app, (now) => now.state === "unknown" || now.state === "done", "the mint to be remembered", 60000);
  equal(flow.kind, "mint", "app: what is remembered");
  owner = flow.ownerId;
  await showPosition(app, owner);
  const button = await evaluate(app, await waitShown(app, "stableAction_mint"), "enabled");
  // Only worth something if it hasn't settled in the meantime.
  if ((await backend(app, "backend.flow")).state === "unknown") equal(button, false, "app: the mint button");
  else console.log("    settled before the button could be looked at");
  await shot(app, "after-restart");
  console.log(`    remembered as ${flow.state} ${flow.error}, transaction ${flow.steps[0].transactionId}`);
  const settled = await flowUntil(app, (now) => now.state === "done", "the mint to settle");
  equal(settled.steps[0].transactionId, flow.steps[0].transactionId, "app: the transaction");
  await showPosition(app, owner);
  await pageAgrees(app, owner);
  console.log(`    owner ${owner} debt ${chainPosition(owner).normalizedDebt}`);
});

test("interruptions: after a silent restart, nothing is sent before the mint is known again", async (app) => {
  // The module doesn't answer the app's first questions. The mint may land meanwhile.
  signal("STOP", "module");
  signal("CONT", "sequencer");
  try {
    if ((await shown(app, "stablecoinApp")) === null) await click(app, TILE, 60000);
    await waitShown(app, "stablecoinApp", 60000);
    await click(app, "walletConnectButton", 60000);
    await type(app, "unlockWalletPasswordField", password);
    await click(app, "unlockWalletButton");
    await app.waitFor(async () => {
      const says = await backend(app, "backend.recordsError");
      if (says !== "records_unread") throw new Error(says);
    }, { timeout: 90000, interval: 200, description: "the app to say that it can't tell" });
    equal((await backend(app, "backend.flow")).state, undefined, "app: a transaction nobody could have read");
    equal(await evaluate(app, await reveal(app, "stableRecordsNotice"), "title"), "Nothing can be sent right now", "app: the notice");
    await shot(app, "silent-restart");
  } finally {
    signal("CONT", "module");
  }
  const flow = await flowUntil(app, (now) => now.state !== undefined, "the mint to be remembered", 180000);
  equal(flow.kind, "mint", "app: what is remembered");
  if (!flow.steps[0].transactionId) throw new Error("app: no transaction ID");
  equal(await backend(app, "backend.recordsError"), "", "app: the notes");
  const settled = await flowUntil(app, (now) => now.state !== "unknown", "the mint to settle");
  equal(settled.state, "done", "app: the mint");
  equal(settled.steps[0].transactionId, flow.steps[0].transactionId, "app: the transaction");
});

run();
