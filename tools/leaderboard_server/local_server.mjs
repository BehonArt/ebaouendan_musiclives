// The worker on this PC, over a throwaway in-memory database (no wrangler, nothing online): for tests.
//   node tools/leaderboard_server/local_server.mjs [port] [--without-link]   (as the server was before /v1/link)
// POST /reset empties it; GET /dump is every account and score.
import http from "node:http";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { DatabaseSync } from "node:sqlite";

const here = path.dirname(fileURLToPath(import.meta.url));
const src = fs.readFileSync(path.join(here, "worker.js"), "utf8");
const worker = (await import("data:text/javascript;base64," + Buffer.from(src).toString("base64"))).default;
const noLink = process.argv.includes("--without-link");
let db;
function reset() {
  db = new DatabaseSync(":memory:");
  for (const f of fs.readdirSync(path.join(here, "migrations")).sort()) db.exec(fs.readFileSync(path.join(here, "migrations", f), "utf8"));
}
const stmt = (sql, args = []) => ({
  bind: (...a) => stmt(sql, a),
  first: async () => db.prepare(sql).get(...args) ?? null,
  all: async () => ({ results: db.prepare(sql).all(...args) }),
  run: async () => db.prepare(sql).run(...args),
});
const env = { DB: { prepare: (sql) => stmt(sql), async batch(l) {
  db.exec("BEGIN");
  try { for (const s of l) await s.run(); db.exec("COMMIT"); } catch (e) { db.exec("ROLLBACK"); throw e; }
} } };
reset();
const port = Number(process.argv[2] || 8788);
http.createServer(async (q, r) => {
  let body = "";
  for await (const c of q) body += c;
  const send = (st, t) => { r.writeHead(st, { "content-type": "application/json" }); r.end(t); };
  if (q.url === "/reset") { reset(); return send(200, "{}"); }
  if (q.url === "/dump") return send(200, JSON.stringify({
    accounts: db.prepare("SELECT id, name FROM accounts").all(),
    scores: db.prepare("SELECT a.name, s.game, s.chart, s.diff, s.mode, s.score FROM scores s JOIN accounts a ON a.id = s.account ORDER BY 2, 3").all(),
    clears: db.prepare("SELECT COUNT(*) AS n FROM clears").get().n, identities: db.prepare("SELECT COUNT(*) AS n FROM identities").get().n }));
  if (noLink && q.url.startsWith("/v1/link")) return send(404, '{"error":"not found"}');
  try {
    const a = await worker.fetch(new Request("http://localhost" + q.url, { method: q.method, body: q.method === "POST" ? body : undefined }), env);
    send(a.status, await a.text());
  } catch (e) { console.error(e); send(500, JSON.stringify({ error: String(e) })); }
}).listen(port, "127.0.0.1", () => console.log("on http://127.0.0.1:" + port));
