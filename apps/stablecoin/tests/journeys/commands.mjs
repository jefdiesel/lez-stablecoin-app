// What the journeys need beside journey.mjs's own commands (JOURNEY_COMMANDS=<this file>).
// `chain` and `remember` ask the network itself, not the app.
//
//   press <sel>       wait until it is enabled, scroll it into view, click it
//   check <sel> :: <js>   poll until the item is shown and this is true of it, scrolled into view
//   top <sel>         scroll it to the top of the page
//   absent <sel>      poll until the item isn't shown anywhere on the page, also below the fold
//   type <sel> <text> scroll the field into view and set its text
//   secret <sel>      type the text of the file $JOURNEY_SECRET
//   remember          keep the balances and the position the page shows, as `b`
//   recall            what the last journey at this width remembered, for after a restart
//   chain <js>        poll until true. p: the position on the page, or null; c, s: what the
//                     wallet holds of the collateral and of the stablecoin; n: the fee payer's
//                     nonce, one more for each transaction; h: the last block; b: remembered; U: 10^18
//   look <name>       a screenshot, and app-audit.mjs on what it shows: nothing may run past the
//                     right edge, and no text past the edge of its card or cut off with dots.
//                     $JOURNEY_AUDIT is that script, $JOURNEY_SIZE "<W> <H>".
//   onscreen <sel>    poll until all of the item is really on the screen, without scrolling
//   caughtup          poll until the app has read the wallet's accounts and the protocol
//   outage            ask for the network to be stopped, and return the moment it is back
//   presstwice <sel>  press at once. Either it sends, or the page says why not, on the screen,
//                     with nothing sent on the chain; then the next press sends
//   typefrom <sel> <js>  type what the app itself names, like the limit of an amount
//   network <what>    tell this app's proxy.mjs: pass, hold, or flap, which cuts some reads of the
//                     account that holds the stablecoin
//   held              poll until a transaction is kept back
//   keepsaccount <times>  refresh so often; the account that holds the stablecoin must never go
//                     missing from the app's list, whatever reads fail
//   mintonce <amount> <tries>  press for a mint until one is done, also after attempts that failed
//                     or were given up. The network works again after so many tries, or once the
//                     app says that it doesn't know. A mint that would create an account fails
//   settled <kind>    poll until the app says how the action ended, and that it is "done"
import { execFileSync } from "node:child_process";
import { existsSync, readFileSync, writeFileSync } from "node:fs";

const rpc = process.env.STABLECOIN_SEQUENCER_RPC_URL;
const U = 10n ** 18n;
const u128 = (bytes, at) => (bytes.readBigUInt64LE(at + 8) << 64n) | bytes.readBigUInt64LE(at);

// The wallet names an account in hex, the chain in base58.
function base58(hex) {
  const alphabet = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";
  let text = "";
  for (let n = BigInt("0x" + hex); n > 0n; n /= 58n) text = alphabet[n % 58n] + text;
  return "1".repeat(hex.match(/^(00)*/)[0].length / 2) + text;
}
async function ask(method, ...params) {
  const answer = await fetch(rpc, {
    method: "POST", headers: { "content-type": "application/json" }, signal: AbortSignal.timeout(20000),
    body: JSON.stringify({ jsonrpc: "2.0", id: 1, method, params }),
  });
  const { result, error } = await answer.json();
  if (error) throw new Error(JSON.stringify(error));
  return result;
}
async function stateOf(account, program) {
  const bytes = ((await ask("getAccount", account))?.data.actor_states || {})[program];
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

// All of the item inside the window and inside whatever scrolls it.
const WHOLE = `(function () {
  var p = this.mapToItem(null, 0, 0);
  if (!this.visible || this.height <= 0 || p.y < 0 || p.y + this.height > this.Window.height) return false;
  for (var a = this.parent; a; a = a.parent)
    if (a.clip) { var q = this.mapToItem(a, 0, 0); if (q.y < 0 || q.y + this.height > a.height) return false; }
  return true;
}).call(this)`;

const CAUGHT_UP = 'backend.feePayerId !== "" && backend.protocolError === "" && backend.positionsError === "" && backend.holdingsError === "" && backend.collateralHoldings.length > 0 && backend.stablecoinHoldings.length > 0';

const CARDS = `(function () {
  var bad = [];
  function walk(it, edge) {
    if (!it.visible || it.opacity === 0) return;
    var x = it.mapToItem(null, 0, 0).x;
    if (it.title !== undefined && it.radius !== undefined && it.content !== undefined) edge = x + it.width;
    if (it.contentWidth !== undefined && it.truncated !== undefined && typeof it.text === "string" && it.text !== "") {
      if (it.contentWidth > it.width + 1) bad.push("wider than its place: " + it.text.slice(-60));
      else if (x + it.contentWidth > edge - 8) bad.push("past its card: " + it.text.slice(0, 60));
      if (it.truncated) bad.push("cut off: " + it.text.slice(0, 60));
    }
    for (var i = 0; i < it.children.length; i++) walk(it.children[i], edge);
  }
  walk(this, 1e9);
  return JSON.stringify(bad);
}).call(this)`;

export default ({ evalOn, findShown, need, poll, sleep, click, shot }) => {
  let b = null;
  // The action shown when the journey last looked: it can stay for a moment after the next press.
  let shownBefore = "";
  const remembered = () => `${process.env.JOURNEY_OUTAGE}.remembered`;
  const newest = 'backend.flow.steps ? JSON.stringify([backend.flow.kind, backend.flow.steps.map(function(s) { return s.transactionId || "" })]) : ""';
  const app = async (js) => JSON.parse(await evalOn(await need("stablecoinApp"), `JSON.stringify(${js})`));
  const now = async () => {
    const { owner, payer, collateral, stablecoins } = await app(
      "{ owner: ownerId, payer: backend.feePayerId, collateral: backend.collateralHoldings.map(function(h) { return h.id }), stablecoins: backend.stablecoinHoldings.map(function(h) { return h.id }) }");
    const sum = async (ids) => {
      let total = 0n;
      for (const id of ids) {
        const state = await stateOf(id, process.env.TOKEN_PROGRAM_ID);
        if (state) total += u128(state, 33);
      }
      return total;
    };
    const state = owner ? await stateOf(owner, process.env.STABLECOIN_PROGRAM_ID) : null;
    return { p: state && { collateral: u128(state, 65), debt: u128(state, 81) }, c: await sum(collateral), s: await sum(stablecoins), n: Number((await ask("getAccount", /^[0-9a-f]{64}$/.test(payer) ? base58(payer) : payer)).nonce), h: await ask("getLastBlockId") };
  };
  return {
    press: async (sel) => {
      await poll(`${sel} to be enabled`, async () => {
        const id = await findShown(sel);
        if (!id || (await evalOn(id, "enabled")) !== true) return false;
        // A refresh makes the rows of a list anew: then it is found again.
        try { await evalOn(id, REVEAL); await sleep(300); await click(id); return true; }
        catch (e) { if (/not found/i.test(e.message)) return false; throw e; }
      });
    },
    check: async (line) => {
      const at = line.indexOf(" :: ");
      const sel = line.slice(0, at), js = line.slice(at + 4);
      await poll(line, async () => {
        const id = await findShown(sel);
        if (!id) return false;
        const said = await evalOn(id, `(function(){ return (${js}) }).call(this)`);
        if (said !== true) return false;
        await evalOn(id, REVEAL);
        await sleep(300);
        return true;
      });
    },
    top: async (sel) => {
      let id;
      await poll(`${sel} to show`, async () => (id = await findShown(sel)) !== null);
      await evalOn(id, REVEAL.replace(/if \(y <[^;]*;/, "flick.contentY = Math.max(0, Math.min(y - 8, flick.contentHeight - flick.height));"));
      await sleep(300);
    },
    onscreen: async (sel) => {
      await poll(`all of ${sel} on the screen`, async () => {
        const id = await findShown(sel);
        return id && (await evalOn(id, WHOLE)) === true;
      });
    },
    caughtup: async () => {
      await poll("the app to have read the network again", async () => app(CAUGHT_UP));
    },
    outage: async () => {
      // round.sh stops the chain once every width has asked for it.
      writeFileSync(process.env.JOURNEY_OUTAGE, "");
      const answers = async () => { try { await ask("getLastBlockId"); return true; } catch { return false; } };
      await poll("the network to go", async () => !(await answers()));
      const t0 = Date.now();
      while (Date.now() - t0 < 300000) { if (await answers()) return; await sleep(50); }
      throw new Error("the network stayed away");
    },
    presstwice: async (button) => {
      // Without waiting for anything. If it can't be pressed, the page has to say why.
      // An action that ended earlier can still be shown.
      const before = await app(newest);
      const started = async () => { const now = await app(newest); return now !== "" && now !== before; };
      let id = await findShown(button);
      // The page may just have moved: a notice about the network comes and goes at the top.
      await evalOn(id, REVEAL);
      const pressable = (await evalOn(id, "enabled")) === true;
      if (pressable) await click(id);
      await shot("pressed");
      console.log(`     pressed: ${pressable}`);
      let how = "";
      await poll("an answer to the press", async () => {
        if (await started()) return (how = "sent");
        return (await findShown("stableOperationError")) && (how = "refused");
      });
      if (how === "sent") return console.log("     first press: sent");
      const notice = await findShown("stableOperationError");
      const says = await evalOn(notice, "message");
      if (pressable) await poll("the refusal on the screen", async () => (await evalOn(notice, WHOLE)) === true);
      await shot("refused");
      console.log(`     first press: ${pressable ? "refused" : "button off"}: ${says}`);
      await poll("the app to have read the network again", async () => app(CAUGHT_UP));
      const t = await now();
      if (t.n !== b.n || t.p.debt !== b.p.debt) throw new Error("something was sent");
      await poll("the button", async () => (id = await findShown(button)) && (await evalOn(id, "enabled")) === true);
      await evalOn(id, REVEAL);
      await sleep(300);
      await click(id);
      await poll("the second press to send", started);
      console.log("     second press: sent");
    },
    absent: async (sel) => { await poll(`${sel} absent`, async () => !(await findShown(sel))); },
    type: async (line) => {
      const sel = line.slice(0, line.indexOf(" ")), text = line.slice(sel.length + 1);
      let id;
      await poll(`${sel} to show`, async () => (id = await findShown(sel)) !== null);
      await evalOn(id, REVEAL);
      await evalOn(id, `(function(){ this.text = ${JSON.stringify(text)}; return 1 }).call(this)`);
    },
    typefrom: async (line) => {
      const sel = line.slice(0, line.indexOf(" ")), text = await app(line.slice(sel.length + 1));
      if (!/^[1-9][0-9]*$/.test(text)) throw new Error(`not an amount: ${text}`);
      const id = await need(sel);
      await evalOn(id, REVEAL);
      await evalOn(id, `(function(){ this.text = ${JSON.stringify(text)}; return 1 }).call(this)`);
    },
    // Good for twenty minutes after the last block, between what is exact there and what is offered.
    abovelimit: async (line) => {
      const [sel, operation] = line.split(" ");
      const { exact, suggested } = await app(`backend.positions[0].${operation}`);
      const amount = BigInt(exact) - (BigInt(exact) - BigInt(suggested)) * 2n / 3n;
      if (amount <= BigInt(suggested)) throw new Error("not above the limit");
      const id = await need(sel);
      await evalOn(id, REVEAL);
      await evalOn(id, `(function(){ this.text = "${amount}"; return 1 }).call(this)`);
    },
    // Until the last block is this many minutes old.
    blockage: async (minutes) => {
      const block = Number(await app("backend.protocol.snapshot.timestamp"));
      await poll(`no block for ${minutes} minutes`, async () => Date.now() - block >= Number(minutes) * 60000);
      console.log(`     ${((Date.now() - block) / 60000).toFixed(1)} minutes after the last block`);
    },
    network: async (what) => {
      const ids = what === "flap" ? await app("backend.stablecoinHoldings.map(function(h) { return h.id })") : [];
      if (what === "flap" && ids.length !== 1) throw new Error("the account isn't known");
      writeFileSync(`${process.env.JOURNEY_OUTAGE}.proxy`, [what, ...ids].join(" "));
    },
    held: async () => { await poll("a transaction to be kept back", async () => existsSync(`${process.env.JOURNEY_OUTAGE}.proxy.held`)); },
    keepsaccount: async (times) => {
      const read = () => app("({ held: backend.stablecoinHoldings.length, error: backend.holdingsError })");
      await poll("the account to be read once", async () => (await read()).held === 1);
      let unread = 0;
      for (let i = 0; i < Number(times); i++) {
        await app("backend.refreshProtocol() === null");
        for (let t0 = Date.now(), counted = false; Date.now() - t0 < 1500; await sleep(150)) {
          const { held, error } = await read();
          if (held !== 1) throw new Error(`refresh ${i + 1}: ${held} accounts, error "${error}"`);
          if (error && !counted) { counted = true; unread++; }
        }
      }
      if (!unread) throw new Error("no read failed, so this says nothing");
      console.log(`     ${times} refreshes, ${unread} could not read the account and said so`);
    },
    mintonce: async (line) => {
      const [amount, tries] = line.split(" ");
      const press = async (sel) => {
        const id = await findShown(sel);
        if (!id || (await evalOn(id, "enabled")) !== true) return false;
        await evalOn(id, REVEAL);
        await sleep(300);
        await click(id);
        return true;
      };
      const control = `${process.env.JOURNEY_OUTAGE}.proxy`;
      const pass = () => writeFileSync(control, "pass");
      let presses = 0, more = "";
      const said = [];
      await poll("a mint to end well", async () => {
        const { state, error, steps } = await app('({ state: backend.flow.state || "", error: backend.flow.error || "", steps: (backend.flow.steps || []).map(function(s) { return s.name }) })');
        if (steps.length > 1) { more = steps.join(", "); return true; }
        if (state === "done") return true;
        if (state === "running") return false;
        if (state === "unknown") { pass(); await press("stableFlowStop"); return false; }
        if (state) { if (await press("stableFlowDismiss")) said.push(error || state); return false; }
        if (presses >= Number(tries)) pass();
        const field = await findShown("stableAmount");
        if (!field) { await press("stableAction_mint"); return false; }
        if ((await evalOn(field, "text")).replace(/[^0-9]/g, "") !== amount)
          await evalOn(field, `(function(){ this.text = ${JSON.stringify(amount)}; return 1 }).call(this)`);
        if (await press("stableOperationSubmit")) { presses++; await sleep(500); }
        return false;
      });
      console.log(`     ${presses} presses, the others ended as: ${JSON.stringify(said)}`);
      if (more) throw new Error(`the mint wants to create an account first: ${more}`);
      pass();
    },
    secret: async (sel) => {
      const id = await need(sel);
      const text = readFileSync(process.env.JOURNEY_SECRET, "utf8").trim();
      try { await evalOn(id, `(function(){ this.text = ${JSON.stringify(text)}; return 1 }).call(this)`); }
      catch { throw new Error("couldn't type the secret"); }
    },
    remember: async () => {
      b = await now();
      shownBefore = await app(newest);
      writeFileSync(remembered(), JSON.stringify(b, (_, value) => (typeof value === "bigint" ? `${value}n` : value)));
    },
    recall: async () => {
      b = JSON.parse(readFileSync(remembered(), "utf8"), (_, value) => (/^\d+n$/.test(value) ? BigInt(value.slice(0, -1)) : value));
    },
    chain: async (js) => {
      const holds = new Function("p", "c", "s", "n", "h", "b", "U", `return (${js})`);
      let seen = "";
      await poll(js, async () => {
        const { p, c, s, n, h } = await now();
        if (holds(p, c, s, n, h, b, U)) return true;
        seen = JSON.stringify({ p, c, s, n, h, b }, (_, value) => (typeof value === "bigint" ? String(value) : value));
        throw new Error(seen);
      });
    },
    look: async (name) => {
      await shot(name);
      const bad = JSON.parse(await evalOn(await need("stablecoinApp"), CARDS));
      if (bad.length) throw new Error(`${name}: ${bad.join("; ")}`);
      if (!process.env.JOURNEY_AUDIT) return;
      const report = JSON.parse(execFileSync(process.execPath, [process.env.JOURNEY_AUDIT, ...process.env.JOURNEY_SIZE.split(" "), "stablecoinApp"], { encoding: "utf8" }).split("\n")[0]);
      if (report.error) throw new Error(report.error);
      if (report.overflow.length) throw new Error(`${name} runs past the edge: ${JSON.stringify(report.overflow)}`);
      if (report.smallTargets.length) console.log(`     ${name}: small targets ${JSON.stringify(report.smallTargets)}`);
    },
    settled: async (kind) => {
      let flow;
      await poll(`${kind} to end`, async () => {
        const seen = await app(newest);
        flow = await app("backend.flow");
        if (seen === "" || seen === shownBefore) throw new Error("not started");
        if (flow.kind !== kind || flow.state === "running" || flow.state === "unknown") throw new Error(`${flow.kind} ${flow.state} ${flow.error}`);
        return true;
      });
      if (flow.state !== "done") throw new Error(`${kind} ended as ${flow.state}: ${flow.error} ${flow.reason}`);
    },
  };
};
