// What the journeys need beside journey.mjs's own commands (JOURNEY_COMMANDS=<this file>).
// `chain` and `remember` ask the network itself, not the app.
//
//   press <sel>       wait until it is enabled, scroll it into view, click it
//   secret <sel>      type the text of the file $JOURNEY_SECRET
//   remember          keep the balances and the position the page shows, as `b`
//   chain <js>        poll until true. p: the position on the page, or null; c, s: what the
//                     wallet holds of the collateral and of the stablecoin; b: remembered; U: 10^18
//   look <name>       a screenshot, and app-audit.mjs on what it shows: nothing may run past the
//                     right edge. $JOURNEY_AUDIT is that script, $JOURNEY_SIZE "<W> <H>".
//   settled <kind>    poll until the app says how the action ended, and that it is "done"
import { execFileSync } from "node:child_process";
import { readFileSync } from "node:fs";

const rpc = process.env.STABLECOIN_SEQUENCER_RPC_URL;
const U = 10n ** 18n;
const u128 = (bytes, at) => (bytes.readBigUInt64LE(at + 8) << 64n) | bytes.readBigUInt64LE(at);

async function stateOf(account, program) {
  const answer = await fetch(rpc, {
    method: "POST", headers: { "content-type": "application/json" }, signal: AbortSignal.timeout(20000),
    body: JSON.stringify({ jsonrpc: "2.0", id: 1, method: "getAccount", params: [account] }),
  });
  const { result, error } = await answer.json();
  if (error) throw new Error(JSON.stringify(error));
  const bytes = (result.data.actor_states || {})[program];
  return bytes ? Buffer.from(bytes) : null;
}

const REVEAL = `(function () {
  var flick = this.parent;
  while (flick && (flick.contentY === undefined || flick.contentItem === undefined)) flick = flick.parent;
  if (!flick) return false;
  var y = this.mapToItem(flick.contentItem, 0, 0).y;
  if (y < flick.contentY || y + this.height > flick.contentY + flick.height)
    flick.contentY = Math.max(0, Math.min(y - flick.height / 3, flick.contentHeight - flick.height));
  return true;
}).call(this)`;

export default ({ evalOn, findShown, need, poll, sleep, click, shot }) => {
  let b = null;
  const app = async (js) => JSON.parse(await evalOn(await need("stablecoinApp"), `JSON.stringify(${js})`));
  const now = async () => {
    const { owner, collateral, stablecoins } = await app(
      "{ owner: ownerId, collateral: backend.collateralHoldings.map(function(h) { return h.id }), stablecoins: backend.stablecoinHoldings.map(function(h) { return h.id }) }");
    const sum = async (ids) => {
      let total = 0n;
      for (const id of ids) {
        const state = await stateOf(id, process.env.TOKEN_PROGRAM_ID);
        if (state) total += u128(state, 33);
      }
      return total;
    };
    const state = owner ? await stateOf(owner, process.env.STABLECOIN_PROGRAM_ID) : null;
    return { p: state && { collateral: u128(state, 65), debt: u128(state, 81) }, c: await sum(collateral), s: await sum(stablecoins) };
  };
  return {
    press: async (sel) => {
      let id;
      await poll(`${sel} to be enabled`, async () => (id = await findShown(sel)) && (await evalOn(id, "enabled")) === true);
      await evalOn(id, REVEAL);
      await sleep(300);
      await click(id);
    },
    secret: async (sel) => {
      const id = await need(sel);
      const text = readFileSync(process.env.JOURNEY_SECRET, "utf8").trim();
      try { await evalOn(id, `(function(){ this.text = ${JSON.stringify(text)}; return 1 }).call(this)`); }
      catch { throw new Error("couldn't type the secret"); }
    },
    remember: async () => { b = await now(); },
    chain: async (js) => {
      const holds = new Function("p", "c", "s", "b", "U", `return (${js})`);
      let seen = "";
      await poll(js, async () => {
        const { p, c, s } = await now();
        if (holds(p, c, s, b, U)) return true;
        seen = JSON.stringify({ p, c, s, b }, (_, value) => (typeof value === "bigint" ? String(value) : value));
        throw new Error(seen);
      });
    },
    look: async (name) => {
      await shot(name);
      if (!process.env.JOURNEY_AUDIT) return;
      const report = JSON.parse(execFileSync(process.execPath, [process.env.JOURNEY_AUDIT, ...process.env.JOURNEY_SIZE.split(" "), "stablecoinApp"], { encoding: "utf8" }).split("\n")[0]);
      if (report.error) throw new Error(report.error);
      if (report.overflow.length) throw new Error(`${name} runs past the edge: ${JSON.stringify(report.overflow)}`);
      if (report.smallTargets.length) console.log(`     ${name}: small targets ${JSON.stringify(report.smallTargets)}`);
    },
    settled: async (kind) => {
      await poll(`${kind} to end`, async () => {
        const flow = await app("backend.flow");
        if (flow.kind !== kind || flow.state === "running" || flow.state === "unknown") throw new Error(`${flow.kind} ${flow.state} ${flow.error}`);
        return true;
      });
      const flow = await app("backend.flow");
      if (flow.state !== "done") throw new Error(`${kind} ended as ${flow.state}: ${flow.error} ${flow.reason}`);
    },
  };
};
