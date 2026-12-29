// Stands between one running app and the sequencer, to play a network that misbehaves on cue:
//
//   node proxy.mjs <port> <sequencer url> <control file>
//
// The control file says what to do, and can change at any time:
//   (missing or "pass")   passes everything on
//   hold                  keeps back every transaction that is sent, and passes it on once the
//                         file says something else. <control file>.held appears with the first
//   flap <account>...     half of the reads of these accounts fail, in no pattern but the same one
//                         every time for a port: the connection is cut
import { createHash } from "node:crypto";
import { existsSync, readFileSync, writeFileSync } from "node:fs";
import http from "node:http";

const [port, sequencer, control] = process.argv.slice(2);
const say = () => (existsSync(control) ? readFileSync(control, "utf8").trim().split(/\s+/) : ["pass"]);
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
let reads = 0;

http.createServer(async (request, response) => {
  try {
    const parts = [];
    for await (const part of request) parts.push(part);
    const body = Buffer.concat(parts);
    let asked = {};
    try { asked = JSON.parse(body); } catch { /* not a question of ours */ }
    const [mode, ...accounts] = say();
    if (mode === "hold" && /^send/i.test(asked.method || "")) {
      writeFileSync(`${control}.held`, asked.method);
      while (say()[0] === "hold") await sleep(100);
    }
    const account = accounts.find((id) => mode === "flap" && JSON.stringify(asked.params || "").includes(id));
    if (account && /^getAccount/.test(asked.method)) {
      reads++;
      const cut = createHash("sha256").update(`${port} ${reads}`).digest()[0] % 2 === 0;
      console.log(`${cut ? "cut" : "let through"} ${reads} ${asked.method}`);
      if (cut) return request.socket.destroy();
    }
    const headers = { "content-type": "application/json" };
    if (request.headers.authorization) headers.authorization = request.headers.authorization;
    const answer = await fetch(sequencer, { method: request.method, headers, body: body.length ? body : undefined });
    response.writeHead(answer.status, { "content-type": answer.headers.get("content-type") || "application/json" });
    response.end(Buffer.from(await answer.arrayBuffer()));
  } catch { request.socket.destroy(); }
}).listen(Number(port), "127.0.0.1");
