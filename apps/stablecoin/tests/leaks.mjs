// Looks for a recovery phrase in everything under the folders named: any two neighbouring words
// of RESTORE_PHRASE, as plain text or as Qt holds it in memory, in any case. Prints the files
// that hold them and never the words.
import { mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { resolve } from "node:path";

const words = (process.env.RESTORE_PHRASE || "").trim().split(/\s+/);
if (words.length < 12 || process.argv.length < 3) throw new Error("set RESTORE_PHRASE and name the folders");
const pairs = words.slice(1).map((word, index) => [words[index], word]);
// A space, a line end, a quote with a comma or the like between them.
const pattern = new RegExp(pairs.map((pair) => pair.join("[^a-z0-9]{1,6}")).join("|"), "i");

function holds(path) {
  const bytes = readFileSync(path);
  // Every other byte is zero in 16-bit text; without them both read the same.
  return pattern.test(bytes.toString("latin1")) || pattern.test(Buffer.from(bytes.filter((byte) => byte !== 0)).toString("latin1"));
}
let read = 0;
function search(folder) {
  const found = [];
  for (const entry of readdirSync(folder, { withFileTypes: true })) {
    const path = resolve(folder, entry.name);
    if (entry.isDirectory()) found.push(...search(path));
    else if (entry.isFile()) {
      ++read;
      if (holds(path)) found.push(path);
    }
  }
  return found;
}

// The search must find what it looks for, or its silence means nothing.
const control = mkdtempSync(resolve(tmpdir(), "leaks-"));
try {
  const two = `x ${words[3]} ${words[4]} x`;
  writeFileSync(resolve(control, "plain"), two);
  writeFileSync(resolve(control, "wide"), Buffer.from(two, "utf16le"));
  writeFileSync(resolve(control, "list"), JSON.stringify(words));
  writeFileSync(resolve(control, "none"), `${words[3]} and then ${words[4]}`);
  const found = search(control).length;
  if (found !== 3) throw new Error(`the search itself is broken: ${found} of 3 found`);
} finally {
  rmSync(control, { recursive: true });
}
read = 0;
const found = process.argv.slice(2).flatMap((folder) => search(resolve(folder)));
console.log(`${read} files searched, ${found.length} hold words of the phrase`);
for (const path of found) console.log(`  ${path}`);
process.exit(found.length > 0 || read === 0 ? 1 : 0);
