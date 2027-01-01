// A wallet made again from its recovery phrase, in the app. RESTORE_PART=keep opens a position
// from private accounts and writes down what there is, =note only writes it down; =find restores in a Basecamp that has never
// seen the wallet, and =reopen, after its next start, must come to the same. RESTORE_PHRASE is the phrase, a published one.
// With RESTORE_DEEPER, an account with money that only the deeper search reaches, =find searches twice.
// Environment as for positions.mjs.

import { readFile, writeFile } from "node:fs/promises";
import { resolve } from "node:path";
import { TILE, backend, click, equal, evaluate, finish, openApp, output, password, run, shot, shown, test, type, waitShown } from "./support.mjs";

const phrase = process.env.RESTORE_PHRASE;
const file = resolve(output, "known.json");
const part = process.env.RESTORE_PART;
if (!phrase || !["keep", "note", "find", "reopen"].includes(part)) throw new Error("set RESTORE_PHRASE, and RESTORE_PART to keep, note, find or reopen");

async function standing(app, count) {
  let now;
  await app.waitFor(async () => {
    const positions = await backend(app, "backend.positions");
    const funds = await backend(app, "backend.privateFunds");
    if (positions.length < count || !funds.native) throw new Error(`${positions.length} positions so far`);
    now = {
      positions: positions.map((row) => [row.ownerId, row.standing.collateralAmount, row.standing.normalizedDebtAmount]).sort(),
      collateral: funds.collateral, stablecoin: funds.stablecoin, native: funds.native,
      // Without the notes of the old computer they may be private, and nothing more is known.
      owners: funds.owners.concat(funds.unknown || []).sort(),
    };
  }, { timeout: 300000, interval: 1000, description: "the positions and balances" });
  return now;
}

test("restore: a position is there to be found", async (app) => {
  if (part !== "keep") return;
  await openApp(app);
  await click(app, "stablePositionsTab");
  // The page of a position that was just closed.
  if ((await shown(app, "stableBack")) !== null) await click(app, "stableBack");
  await click(app, (await backend(app, "backend.positions")).length === 0 ? "stableOpenFirst" : "stableOpenPosition");
  await type(app, "stableOpenCollateral", process.env.PRIVATE_COLLATERAL);
  await type(app, "stableOpenMint", process.env.PRIVATE_MINT);
  await click(app, "stableOpenSubmit", 300000);
  await finish(app, "open");
  await new Promise((done) => setTimeout(done, 15000));
  await writeFile(file, JSON.stringify(await standing(app, 1)));
});

test("restore: what there is, written down", async (app) => {
  if (part !== "note") return;
  await openApp(app);
  await writeFile(file, JSON.stringify(await standing(app, 1)));
});

test("restore: the phrase alone finds it again", async (app) => {
  if (part !== "find") return;
  await click(app, TILE, 60000);
  await waitShown(app, "stablecoinApp", 60000);
  await click(app, "walletConnectButton", 60000);
  await click(app, "walletRestoreModeButton");
  equal(await evaluate(app, await waitShown(app, "walletPhraseField"), "echoMode"), 2, "the words are hidden");
  await type(app, "walletPasswordField", password);
  await type(app, "walletConfirmPasswordField", password);
  const said = async () => {
    try {
      return await evaluate(app, await waitShown(app, "walletCreateError"), "message");
    } catch (error) {
      await shot(app, "restore-silent");
      throw new Error(`no refusal; the wallet says ${JSON.stringify(await backend(app, "[backend.syncStatus, backend.syncError, backend.walletExists]"))}`);
    }
  };

  // The last word of another phrase: every word is right, the whole isn't.
  await type(app, "walletPhraseField", phrase.replace(/\S+$/, "zoo"));
  await click(app, "createWalletButton");
  if (!/valid recovery phrase/.test(await said())) throw new Error(`said: ${await said()}`);
  equal(await evaluate(app, await waitShown(app, "walletPhraseField"), "text"), "", "the field after a refusal");
  await shot(app, "restore-refused");

  await type(app, "walletPhraseField", phrase);
  await click(app, "createWalletButton");
  const restored = async () => {
    let refused = "";
    await app.waitFor(async () => {
      if ((await shown(app, "walletRestored")) !== null) return;
      if ((await shown(app, "walletCreateError")) === null) throw new Error("still searching");
      refused = await said();
    }, { timeout: Number(process.env.RESTORE_TIMEOUT || 900000), interval: 500, description: "the restore" });
    if (refused !== "") throw new Error(refused);
  };
  await restored();
  await shot(app, "restore-found");
  if (process.env.RESTORE_DEEPER) {
    const reach = await evaluate(app, await waitShown(app, "walletSearchedTo"), "text");
    await click(app, "walletSearchDeeperButton");
    // Another valid phrase is another wallet, and must not take the place of the one found.
    await type(app, "walletPhraseField", "letter advice cage absurd amount doctor acoustic avoid letter advice cage above");
    await click(app, "createWalletButton");
    const answer = await said();
    await shot(app, "restore-other-phrase");
    console.log(`another phrase: ${answer}`);
    await type(app, "walletPhraseField", phrase);
    await click(app, "createWalletButton");
    await waitShown(app, "walletRestoring");
    await restored();
    const further = await evaluate(app, await waitShown(app, "walletSearchedTo"), "text");
    if (further === reach) throw new Error(`no deeper than before: ${further}`);
    await shot(app, "restore-deeper");
  }
  // Before the next start it can't be opened, and that is said.
  equal(await backend(app, "backend.isWalletOpen"), false, "open before the next start");
  equal(await backend(app, "backend.syncError"), "reopen_needed", "what it waits for");
});

test("restore: after the next start everything is there", async (app) => {
  if (part !== "reopen") return;
  await openApp(app);
  const known = JSON.parse(await readFile(file, "utf8"));
  const found = await standing(app, known.positions.length);
  equal(JSON.stringify(found), JSON.stringify(known), "what the restored wallet has");
  const deep = process.env.RESTORE_DEEPER;
  if (deep && !(await backend(app, "backend.privateFunds")).exposed.some((row) => row.id === deep)) throw new Error(`${deep} wasn't found`);
  await click(app, "stablePositionsTab");
  await shot(app, "restore-done");
});

run();
