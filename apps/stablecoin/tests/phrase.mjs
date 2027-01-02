// A new wallet whose making is cut off, in the app. Each PHRASE_PART is one start of Basecamp, and what
// happens in between is the caller's: ending it with SIGKILL, a second copy, a full disk.
//   make     makes a wallet and leaves its phrase on the screen
//   said     the next start says that nobody confirmed the phrase, and opens nothing
//   beside   the same from a second copy, which can neither open nor replace it meanwhile
//   open     opens it all the same, and the start after that asks nothing
//   replace  makes another in its place, and confirms that one
//   ready    the wallet opens by itself
//   full     the disk is full: nothing is begun, or the phrase is shown and that nothing was saved
//   room     there is room again, without a start in between
//   unsaved  the next start says that the wallet wasn't finished
//   half     a restore, left while it searches
//   again    the next start says so, and restoring once more gets to the end
// The phrase itself is never written down or pictured. Environment as for positions.mjs.

import { existsSync, readdirSync } from "node:fs";
import { resolve } from "node:path";
import { TILE, backend, click, equal, evaluate, password, run, shot, shown, test, type, waitShown, walletHome } from "./support.mjs";

const part = process.env.PHRASE_PART;
const note = resolve(walletHome, "storage.json.phrase-unconfirmed");
const mark = resolve(walletHome, "storage.json.unfinished-restore");
const state = (app) => backend(app, "[backend.isWalletOpen, backend.syncStatus, backend.syncError]");

async function enter(app) {
  await click(app, TILE, 60000);
  await waitShown(app, "stablecoinApp", 60000);
}

async function create(app) {
  await type(app, "walletPasswordField", password);
  await type(app, "walletConfirmPasswordField", password);
  await click(app, "createWalletButton");
}

// The wallet's words are on the screen now, so no picture.
async function phraseShown(app) {
  const id = await waitShown(app, "walletMnemonic", 150000);
  const words = await evaluate(app, id, "text.split(' ').length");
  if (!(words >= 12)) throw new Error(`${words} words`);
}

async function confirm(app) {
  const box = await waitShown(app, "walletBackupAcknowledgement");
  await evaluate(app, box, "checked = true");
  await click(app, "walletContinueButton");
}

async function says(app, name, pattern) {
  const id = await waitShown(app, name);
  const text = await evaluate(app, id, name === "walletUnconfirmedText" ? "text" : "message");
  if (!pattern.test(text)) throw new Error(`${name} says: ${text}`);
}

async function restore(app) {
  if ((await shown(app, "createWalletDialog")) === null && (await shown(app, "walletPasswordField")) === null) await click(app, "walletConnectButton", 60000);
  if ((await shown(app, "walletPhraseField")) === null) await click(app, "walletRestoreModeButton");
  await type(app, "walletPhraseField", process.env.RESTORE_PHRASE);
  await type(app, "walletPasswordField", password);
  await type(app, "walletConfirmPasswordField", password);
  await click(app, "createWalletButton");
}

async function opened(app) {
  await app.waitFor(async () => {
    const now = await state(app);
    if (now[0] !== true) throw new Error(JSON.stringify(now));
  }, { timeout: 300000, interval: 1000, description: "the wallet to open" });
}

const parts = {
  async make(app) {
    await click(app, "walletConnectButton", 60000);
    await create(app);
    await phraseShown(app);
    equal(existsSync(note), true, "the note beside the wallet");
  },
  async said(app) {
    await new Promise((done) => setTimeout(done, 5000));
    equal(JSON.stringify(await state(app)), JSON.stringify([false, "closed", "phrase_unconfirmed"]), "after the start");
    await click(app, "walletConnectButton", 60000);
    await says(app, "walletUnconfirmedText", /Nobody confirmed/);
    await shot(app, `phrase-${process.env.PHRASE_SHOT || "said"}`);
  },
  async beside(app) {
    await parts.said(app);
    await click(app, "walletOpenUnconfirmedButton");
    await says(app, "walletUnconfirmedError", /another copy of Basecamp/);
    await click(app, "walletReplaceButton");
    await create(app);
    await says(app, "walletCreateError", /another copy of Basecamp/);
    await shot(app, "phrase-beside");
    equal(existsSync(note), true, "the note");
    equal((await state(app))[0], false, "open");
  },
  async open(app) {
    await click(app, "walletConnectButton", 60000);
    await click(app, "walletOpenUnconfirmedButton");
    await type(app, "unlockWalletPasswordField", password);
    await click(app, "unlockWalletButton");
    await opened(app);
    equal(existsSync(note), false, "the note");
  },
  async replace(app) {
    await click(app, "walletConnectButton", 60000);
    await click(app, "walletReplaceButton");
    await create(app);
    await phraseShown(app);
    await confirm(app);
    await opened(app);
    equal(existsSync(note), false, "the note");
    equal(readdirSync(walletHome).filter((name) => /^storage\.json\.unfinished-\d+$/.test(name)).length, 1, "the first wallet beside it");
  },
  async ready(app) {
    await new Promise((done) => setTimeout(done, 5000));
    equal((await state(app))[2] === "phrase_unconfirmed", false, "still asks");
  },
  async full(app) {
    await click(app, "walletConnectButton", 60000);
    await create(app);
    await app.waitFor(async () => {
      if ((await shown(app, "walletMnemonic")) === null && (await shown(app, "walletCreateError")) === null) throw new Error("still making it");
    }, { timeout: 150000, interval: 300, description: "an end" });
    const begun = (await shown(app, "walletMnemonic")) !== null;
    await says(app, begun ? "walletSyncStatus" : "walletCreateError", begun ? /could not be saved/ : /Nothing can be written/);
    equal(existsSync(mark), begun, "the mark");
    equal((await state(app))[0], false, "open");
    console.log(begun ? "made, and not saved" : "nothing was begun");
    if (!begun) await shot(app, "phrase-full");
  },
  async room(app) {
    await create(app);
    await phraseShown(app);
    await confirm(app);
    await opened(app);
  },
  async unsaved(app) {
    await click(app, "walletConnectButton", 60000);
    await says(app, "walletCreateError", /wasn't finished/);
    await shot(app, "phrase-unsaved");
  },
  async half(app) {
    await restore(app);
    await app.waitFor(async () => {
      const now = await state(app);
      if (now[1] !== "restoring" || !existsSync(mark)) throw new Error(JSON.stringify(now));
    }, { timeout: 60000, interval: 100, description: "the search to start" });
  },
  async again(app) {
    await parts.unsaved(app);
    await restore(app);
    await waitShown(app, "walletRestored", 900000);
    equal(existsSync(mark), false, "the mark");
  },
};
if (!parts[part]) throw new Error(`set PHRASE_PART to ${Object.keys(parts).join(", ")}`);
test(`phrase: ${part}`, async (app) => {
  if (part !== "room") await enter(app);
  await parts[part](app);
});

run();
