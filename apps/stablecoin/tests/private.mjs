// The private way through the app, against a local chain: money goes to private accounts, a
// position is opened and closed from them, and everything is private again in the end.
// Environment as for positions.mjs. PRIVATE_PART picks one part: looks, small, fund, open, change or close.
// asleep, cut and woken need STABLECOIN_E2E_BASECAMP_PID, the process of Basecamp, and run only when
// asked for: cut leaves it stopped with a mint on its way, and woken wants a new Basecamp after it.
// PRIVATE_MARGIN is how many thousandths more than the debt there must be to close at once.
//
// Every transaction and what the accounts held before and after are written to
// <output>/private.json, for the table in DECISIONS.md.

import { execFileSync } from "node:child_process";
import { mkdir, readFile, writeFile } from "node:fs/promises";
import { resolve } from "node:path";
import {
  backend, blocksPass, chainBalance, chainPosition, click, equal, evaluate, finish, openApp, output, password, reveal, run, shot, shown,
  test, type, waitShown, walletBin, walletHome,
} from "./support.mjs";

const COLLATERAL = process.env.PRIVATE_COLLATERAL || "900000000000000000000";
const MINT = process.env.PRIVATE_MINT || "100000000000000000000";
const PATIENCE = Number(process.env.PRIVATE_TIMEOUT || 5400000);
const log = resolve(output, "private.json");
const parts = (process.env.PRIVATE_PART || "looks,fund,open,change,close").split(",");

// A part that isn't asked for doesn't count as passed.
function part(name, title, body) { if (parts.includes(name)) test(`private: ${title}`, body); }

async function note(entry) {
  await mkdir(output, { recursive: true });
  const all = JSON.parse(await readFile(log, "utf8").catch(() => "[]"));
  all.push({ at: new Date().toISOString(), ...entry });
  await writeFile(log, JSON.stringify(all, null, 2));
  console.log(JSON.stringify(entry));
}
const funds = (app) => backend(app, "backend.privateFunds");
let previous = "";
// What an earlier run of this file left on the screen isn't what comes next.
async function enter(app) {
  await openApp(app);
  const now = await backend(app, "backend.flow");
  if (now.state && now.state !== "running") previous = JSON.stringify(now);
}
async function done(app, kind) {
  // Refused before it starts, it says so at once and never begins.
  await app.waitFor(async () => {
    const now = await backend(app, "backend.flow");
    if (now.kind !== kind || JSON.stringify(now) === previous) throw new Error("not started");
  }, { timeout: 180000, interval: 500, description: `${kind} to start` }).catch(async (error) => {
    await shot(app, `private-${kind}-refused`);
    for (const name of ["stableHideError", "stableOpenError", "stableOperationError"]) {
      const id = await shown(app, name);
      if (id !== null) throw new Error(`${kind}: ${await evaluate(app, id, "message")}`);
    }
    throw error;
  });
  const since = Date.now();
  let last = "";
  let flow;
  await app.waitFor(async () => {
    flow = await backend(app, "backend.flow");
    const now = JSON.stringify([flow.current, flow.state]);
    if (now !== last) { last = now; console.log(`  ${Math.round((Date.now() - since) / 1000)}s ${flow.state} ${flow.steps?.[flow.current]?.name ?? ""} ${flow.error || ""}`); }
    // A finished flow stays until the next one starts.
    if (flow.state !== "running" && JSON.stringify(flow) === previous) throw new Error("not started");
    if (flow.kind !== kind || flow.state === "running") throw new Error(`${flow.kind} ${flow.state}`);
  }, { timeout: PATIENCE, interval: 500, description: `${kind} to finish` });
  previous = JSON.stringify(flow);
  await note({ kind, seconds: Math.round((Date.now() - since) / 1000), flow, proofSeconds: await backend(app, "backend.proofSeconds") });
  if (flow.state !== "done") { await shot(app, `private-${kind}-failed`); throw new Error(`${kind}: ${flow.error} ${flow.reason}`); }
  return flow;
}
async function settled(app) {
  await blocksPass(1);
  const root = await waitShown(app, "stablecoinApp");
  await evaluate(app, root, "(function () { backend.refreshProtocol(); return true })()");
  await new Promise((r) => setTimeout(r, 4000));
  // Right after a start the app has read nothing yet. A list that is empty was read: a restored wallet
  // doesn't have the account the first one imported, and no other holds anything in public.
  let now;
  await app.waitFor(async () => {
    now = await funds(app);
    if (!now.exposed || !now.native) throw new Error("not read yet");
  }, { timeout: 120000, interval: 500, description: "the private balances" });
  return now;
}
async function tab(app, name) { await click(app, name); }

// What became of a transaction that somebody stopped waiting for. The app sends nothing new before
// they have said that they read it, and the notice is beside the button.
async function readNotice(app) {
  const button = await shown(app, "stableEarlierSeen");
  if (button === null) return;
  const notice = await waitShown(app, "stableEarlierNotice");
  await note({ notice: await evaluate(app, notice, "title"), says: await evaluate(app, notice, "message") });
  await reveal(app, "stableEarlierSeen");
  await shot(app, "private-notice");
  await click(app, "stableEarlierSeen");
}

// One balance of one public account.
async function hide(app, id, asset, amount) {
  await tab(app, "stablePrivacyTab");
  const matches = (await app.findByProperty("objectName", `stableHide_${asset}`)).matches || [];
  let button = null;
  for (const match of matches)
    if (await evaluate(app, match.id, `(function () { var p = parent; while (p && p.asset === undefined) p = p.parent; return p !== null && p.visible && p.ownerId === ${JSON.stringify(id)} })()`).catch(() => false) === true) button = match.id;
  if (button === null) throw new Error(`no way to move ${asset} of ${id}`);
  if (amount) {
    const set = await evaluate(app, button, `(function () { var p = parent; while (p.asset === undefined) p = p.parent; for (var i = 0; i < p.children.length; ++i) if (p.children[i].fieldName === "stableHideAmount") { p.children[i].set(${JSON.stringify(amount)}); return true } return false })()`);
    equal(set, true, "the amount field");
  }
  const press = async () => {
    await app.waitFor(async () => { if ((await evaluate(app, button, "enabled")) !== true) throw new Error("disabled"); }, { timeout: 120000, interval: 300, description: "the button" });
    await evaluate(app, button, `(function () { clicked(); return true })()`);
  };
  await press();
  await app.waitFor(async () => {
    const plan = JSON.parse(await evaluate(app, button, `JSON.stringify((function () { var p = parent; while (p.asset === undefined) p = p.parent; return { plan: p.plan, problem: p.problem } })())`));
    if (plan.problem) throw Object.assign(new Error(plan.problem), { fatal: true });
    if (!plan.plan) throw new Error("no plan yet");
    await note({ estimate: `hide ${asset}`, plan: plan.plan });
  }, { timeout: 300000, interval: 500, description: "the plan" });
  await shot(app, `private-hide-${asset}`);
  await press();
  await done(app, "hide");
}

// Trying a move out takes a private account to move to. It is made once, not at every look.
part("looks", "ten looks at a move make at most one account", async (app) => {
  await enter(app);
  const before = await settled(app);
  const count = () => execFileSync(walletBin, ["account", "list"], {
    encoding: "utf8", stdio: ["ignore", "pipe", "pipe"], env: { ...process.env, LEE_WALLET_HOME_DIR: walletHome, LEE_WALLET_PASSWORD: password },
  }).split("\n").filter((line) => line.includes("Private/")).length;
  const had = count();
  const payer = before.exposed.find((row) => row.native && row.native !== "0");
  await tab(app, "stablePrivacyTab");
  const row = `(function () { var p = this; while (p && p.asset === undefined) p = p.parent; return p }).call(this)`;
  let item = null;
  for (const match of (await app.findByProperty("objectName", "stableHide_native")).matches || [])
    if (await evaluate(app, match.id, `(function (p) { return p.visible && p.ownerId === ${JSON.stringify(payer.id)} })(${row})`).catch(() => false) === true) item = match.id;
  if (item === null) throw new Error("no way to move the payer's money");
  for (let look = 0; look < 10; ++look) {
    await evaluate(app, item, `(function (p) { p.plan = null; p.ask(); return true })(${row})`);
    await app.waitFor(async () => {
      const now = JSON.parse(await evaluate(app, item, `(function (p) { return JSON.stringify([p.working, p.plan !== null, p.problem]) })(${row})`));
      if (now[0] || !now[1]) throw new Error(JSON.stringify(now));
    }, { timeout: 120000, interval: 300, description: "the estimate" });
  }
  // The next press would send.
  await evaluate(app, item, `(function (p) { p.plan = null; return true })(${row})`);
  const has = count();
  await note({ looks: 10, privateBefore: had, privateAfter: has });
  equal(has, had || 1, "private accounts after ten looks");
});

// One proof by itself, to see what it takes on this computer.
part("small", "a little of the network's token moves", async (app) => {
  await enter(app);
  const before = await settled(app);
  const payer = before.exposed.slice().sort((a, b) => b.native.length - a.native.length || (b.native > a.native ? 1 : -1))[0];
  await hide(app, payer.id, "native", "50000000");
  equal((await settled(app)).native, String(BigInt(before.native) + 50000000n), "the private balance");
});

part("fund", "money moves to private accounts", async (app) => {
  await enter(app);
  const before = await settled(app);
  await note({ funds: before });
  const holder = before.exposed.find((row) => row.collateral !== "" && row.collateral !== "0");
  const payer = before.exposed.slice().sort((a, b) => b.native.length - a.native.length || (b.native > a.native ? 1 : -1))[0];
  // The network's token first: a private account then pays for the collateral's move, so that
  // no transaction names both public accounts.
  await hide(app, payer.id, "native", String(BigInt(payer.native) - (BigInt(payer.native) / 5n > 10000000n ? 10000000n : BigInt(payer.native) / 5n)));
  await settled(app);
  await hide(app, holder.id, "collateral");
  let after = await settled(app);
  // What the wallet already had of the stablecoin pays the closing's extra later.
  const coins = before.exposed.find((row) => row.stablecoin && row.stablecoin !== "0");
  if (coins) { await hide(app, coins.id, "stablecoin"); after = await settled(app); }
  await note({ funds: after });
  equal(after.collateral, holder.collateral, "the private collateral");
});

let first = "";
async function open(app, name) {
  await enter(app);
  await tab(app, "stablePositionsTab");
  // An opening that was cut short goes on from what the chain has.
  const before = await settled(app);
  const begun = before.unfinished.length > 0;
  await note({ resumes: begun });
  const rest = before.unfinished[0];
  if (begun && rest.hasPosition) {
    // Only its stablecoins are missing, and the app offers exactly that.
    await shot(app, "private-unfinished");
    await click(app, "stableResume");
    await waitShown(app, "stableOperationSubmit");
    await type(app, "stableAmount", rest.stablecoinAmount);
    await waitShown(app, "stablePrivateSteps", 300000);
    await reveal(app, "stablePrivateSteps");
    await shot(app, `${name}-mint-steps`);
    await click(app, "stableOperationSubmit", 300000);
    await done(app, "mint");
    await shot(app, `${name}-done`);
    const now = await settled(app);
    await note({ funds: now, positions: await backend(app, "backend.positions") });
    equal(BigInt(now.stablecoin), BigInt(before.stablecoin) + BigInt(rest.stablecoinAmount), "the private stablecoins");
    equal(now.unfinished.length, 0, "unfinished actions");
    equal(chainPosition(rest.ownerId).collateral, BigInt(COLLATERAL), "chain: collateral");
    equal(chainBalance(rest.ownerId), 0n, "chain: nothing waits on the account");
    return rest.ownerId;
  }
  if (begun) {
    await shot(app, "private-unfinished");
    await click(app, "stableResume");
  } else {
    if ((await shown(app, "stableBack")) !== null) await click(app, "stableBack");
    await click(app, (await backend(app, "backend.positions")).length === 0 ? "stableOpenFirst" : "stableOpenPosition");
    await type(app, "stableOpenCollateral", COLLATERAL);
    await type(app, "stableOpenMint", MINT);
  }
  await waitShown(app, "stablePrivateSteps", 300000);
  await shot(app, `${name}-amounts`);
  await reveal(app, "stablePrivateSteps");
  await shot(app, `${name}-steps`);
  const said = {};
  for (const what of ["Leaves", "Fees", "Stays"]) {
    const id = await shown(app, `stableMoney${what}`);
    said[what] = id === null ? 0n : BigInt(await evaluate(app, id, "full"));
  }
  await click(app, "stableOpenSubmit", 300000);
  await done(app, "open");
  await shot(app, `${name}-done`);
  const now = await settled(app);
  // What was said about the money before the button, to a twentieth.
  const left = BigInt(before.native) - BigInt(now.native);
  await note({ said: Object.fromEntries(Object.entries(said).map(([what, much]) => [what, String(much)])), left: String(left) });
  const off = left > said.Leaves ? left - said.Leaves : said.Leaves - left;
  if (!begun && (said.Fees === 0n || off * 20n > left)) throw new Error(`said ${said.Leaves} would leave, and ${left} did`);
  await note({ funds: now, positions: await backend(app, "backend.positions") });
  if (!begun) equal(BigInt(now.stablecoin), BigInt(before.stablecoin) + BigInt(MINT), "the private stablecoins");
  const owner = now.owners.find((id) => !before.owners.includes(id)) || now.owners[0];
  equal(chainPosition(owner).collateral, BigInt(COLLATERAL), "chain: collateral");
  equal(chainBalance(owner), 0n, "chain: nothing waits on the account");
  return owner;
}

part("open", "a position opens and mints", async (app) => {
  first = await open(app, "private-open");
});

async function change(app, owner, operation, amount) {
  const root = await waitShown(app, "stablecoinApp");
  await evaluate(app, root, `(function () { show("position", ${JSON.stringify(owner)}); return true })()`);
  await waitShown(app, "stablePositionCard");
  await click(app, `stableAction_${operation}`);
  await readNotice(app);
  await type(app, "stableAmount", amount);
  await waitShown(app, "stablePrivateSteps", 300000);
  await reveal(app, "stablePrivateSteps");
  await shot(app, `private-${operation}-steps`);
  await click(app, "stableOperationSubmit", 300000);
  await done(app, operation);
  await shot(app, `private-${operation}-done`);
}

part("change", "a position changes from private accounts", async (app) => {
  await enter(app);
  const before = await settled(app);
  const other = before.exposed.find((row) => row.stablecoin !== "" && row.stablecoin !== "0");
  if (other) await hide(app, other.id, "stablecoin");
  await tab(app, "stablePositionsTab");
  const owner = first || before.owners[0] || (before.unknown || [])[0]; // The last one: after a restore the notes are gone.
  const was = chainPosition(owner);
  const tenth = BigInt(COLLATERAL) / 10n;
  await change(app, owner, "deposit", String(tenth));
  equal(chainPosition(owner).collateral, was.collateral + tenth, "chain: collateral after adding");
  await change(app, owner, "withdraw", String(tenth * 2n));
  equal(chainPosition(owner).collateral, was.collateral - tenth, "chain: collateral after withdrawing");
  await change(app, owner, "repay", String(BigInt(MINT) / 4n));
  equal(chainPosition(owner).normalizedDebt < was.normalizedDebt, true, "chain: a smaller debt");
  const now = await settled(app);
  await note({ funds: now });
  equal(BigInt(now.collateral), BigInt(before.collateral) + tenth, "the private collateral");
  equal(chainBalance(owner), 0n, "chain: nothing waits on the account");
});

// Everything of Basecamp, as when a laptop goes to sleep: the app, its module and the wallet.
function signalBasecamp(what) {
  const tree = (pid) => {
    let below = "";
    try { below = execFileSync("pgrep", ["-P", pid], { encoding: "utf8" }); } catch { /* none */ }
    return [pid, ...below.split("\n").filter(Boolean).flatMap(tree)];
  };
  for (const pid of tree(process.env.STABLECOIN_E2E_BASECAMP_PID)) process.kill(Number(pid), what);
}
// Begins a mint and stops everything while its last transaction is out. That one lands meanwhile.
async function sleepDuringAMint(app, milliseconds) {
  await enter(app);
  await tab(app, "stablePositionsTab");
  const before = await settled(app);
  const owner = before.owners[0];
  const was = chainPosition(owner).normalizedDebt;
  const root = await waitShown(app, "stablecoinApp");
  await evaluate(app, root, `(function () { show("position", ${JSON.stringify(owner)}); return true })()`);
  await click(app, "stableAction_mint");
  await readNotice(app);
  await type(app, "stableAmount", ASLEEP);
  await waitShown(app, "stablePrivateSteps", 300000);
  await click(app, "stableOperationSubmit", 300000);
  let flow;
  await app.waitFor(async () => {
    flow = await backend(app, "backend.flow");
    if (flow.kind !== "mint" || flow.state !== "running" || flow.current !== flow.steps.length - 1 || flow.steps[flow.current].status !== "pending")
      throw new Error(`${flow.kind} ${flow.state} ${flow.current}`);
  }, { timeout: PATIENCE, interval: 50, description: "the mint to be sent" });
  signalBasecamp("SIGSTOP");
  const since = Date.now();
  const transaction = flow.steps[flow.current].transactionId;
  while (chainPosition(owner).normalizedDebt === was) {
    if (Date.now() - since > 600000) throw new Error("chain: the mint didn't land");
    await new Promise((r) => setTimeout(r, 2000));
  }
  await new Promise((r) => setTimeout(r, Math.max(0, milliseconds - (Date.now() - since))));
  await note({ asleep: Math.round((Date.now() - since) / 1000), owner, transaction, was: String(was), before });
  return { owner, was, transaction, before };
}
async function mintedOnce(app, { owner, was, transaction, before }, flow) {
  equal(flow.state, "done", "app: the mint");
  equal(flow.steps.at(-1).transactionId, transaction, "app: the transaction");
  await blocksPass(4);
  const more = chainPosition(owner).normalizedDebt - BigInt(was);
  if (more > BigInt(ASLEEP) || more < (BigInt(ASLEEP) * 99n) / 100n) throw new Error(`chain: the debt grew by ${more}, not once by ${ASLEEP}`);
  const now = await settled(app);
  equal(BigInt(now.stablecoin), BigInt(before.stablecoin) + BigInt(ASLEEP), "the private stablecoins");
  equal((now.unfinished || []).length, 0, "unfinished actions");
}
// Watches without a click. Until the app knows, nothing else may be sent for this position.
async function findsOut(app, owner) {
  const seen = [];
  let flow, offered = false;
  await app.waitFor(async () => {
    flow = await backend(app, "backend.flow");
    const says = `${flow.state} ${flow.error || ""}`.trim();
    if (seen.at(-1) !== says) seen.push(says);
    if (flow.state === "unknown" && flow.ownerId === owner) {
      const button = await shown(app, "stableAction_mint");
      if (button !== null && await evaluate(app, button, "enabled") === true && (await backend(app, "backend.flow")).state === "unknown")
        offered = true;
    }
    if (flow.state !== "done" && flow.state !== "failed") throw new Error(says);
  }, { timeout: 600000, interval: 100, description: "the app to find out by itself" });
  await note({ seen });
  equal(offered, false, "app: a second mint is offered before the first is known");
  return { flow, seen };
}
const ASLEEP = String(BigInt(MINT) / 10n);

part("asleep", "a laptop that slept finds its mint by itself", async (app) => {
  // Longer than the three minutes after which a silent network counts as no confirmation.
  const slept = await sleepDuringAMint(app, 200000);
  signalBasecamp("SIGCONT");
  const { flow, seen } = await findsOut(app, slept.owner);
  await shot(app, "private-asleep");
  equal(seen.some((says) => says.startsWith("unknown")), false, `app: unsure after waking (${seen.join(" | ")})`);
  await mintedOnce(app, slept, flow);
});

part("cut", "Basecamp ends while it sleeps and a mint lands", async (app) => {
  await sleepDuringAMint(app, 0);
});

part("woken", "after a restart the app finds that mint by itself", async (app) => {
  const slept = JSON.parse(await readFile(log, "utf8")).findLast((entry) => entry.asleep !== undefined);
  await openApp(app);
  await app.waitFor(async () => {
    if (!(await backend(app, "backend.flow")).state) throw new Error("nothing yet");
  }, { timeout: 180000, interval: 100, description: "the mint to be remembered" });
  const { flow } = await findsOut(app, slept.owner);
  await shot(app, "private-woken");
  await mintedOnce(app, slept, flow);
});

part("close", "the position closes, and nothing stays public", async (app) => {
  await enter(app);
  await tab(app, "stablePositionsTab");
  let before = await settled(app);
  const owner = first || before.owners[0] || (before.unknown || [])[0]; // The last one: after a restore the notes are gone.
  // Closing costs more stablecoins than were minted. On a new chain nobody else has any, so a
  // second position brings the difference.
  const cost = BigInt((await backend(app, "backend.positions")).find((row) => row.ownerId === owner).standing.debtAmount);
  if (BigInt(before.stablecoin) * 1000n < cost * (1000n + BigInt(process.env.PRIVATE_MARGIN || 50))) {
    if (BigInt(before.stablecoin) < cost) {
      // Whoever closes with exactly what was minted is told why not, and how much is missing.
      await evaluate(app, await waitShown(app, "stablecoinApp"), `(function () { show("position", ${JSON.stringify(owner)}); return true })()`);
      await click(app, "stableAction_close");
      const message = await evaluate(app, await waitShown(app, "stableOperationError", 120000), "message");
      if (!/cost a little more than you minted.*You are short by [0-9]/.test(message)) throw new Error(`said: ${message}`);
      await note({ short: message });
      await shot(app, "private-close-short");
      await click(app, "stableOperationCancel");
      await click(app, "stableBack");
    }
    await open(app, "private-second");
    before = await settled(app);
    await tab(app, "stablePositionsTab");
  }
  // PRIVATE_TOPUP moves more of the network's token to a private account first.
  if (process.env.PRIVATE_TOPUP) {
    await hide(app, before.exposed.find((row) => BigInt(row.native || 0) > BigInt(process.env.PRIVATE_TOPUP)).id, "native", process.env.PRIVATE_TOPUP);
    await settled(app);
    await tab(app, "stablePositionsTab");
  }
  const root = await waitShown(app, "stablecoinApp");
  await evaluate(app, root, `(function () { show("position", ${JSON.stringify(owner)}); return true })()`);
  await click(app, "stableAction_close");
  await readNotice(app);
  await waitShown(app, "stablePrivateSteps", 300000);
  await reveal(app, "stablePrivateSteps");
  await shot(app, "private-close-steps");
  await click(app, "stableOperationSubmit", 300000);
  const flow = await done(app, "close");
  await shot(app, "private-close-done");
  const now = await settled(app);
  await note({ funds: now, positions: await backend(app, "backend.positions"), flow });
  equal(chainPosition(owner), null, "chain: the position");
  equal(chainBalance(owner), 0n, "chain: collateral on the account");
  equal((now.unfinished || []).length, 0, "unfinished actions");
  equal((now.exposed || []).some((row) => row.id === owner), false, "something left on the position's account");
});

run();
