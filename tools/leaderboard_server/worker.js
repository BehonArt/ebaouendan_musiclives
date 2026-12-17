// Music LIVES leaderboard server: a Cloudflare Worker over a D1 database (schema.sql).
//   GET  /v1/board?game=EBA&chart=SS05&diff=n&mode=touch&limit=50[&token=...]
//        -> {"entries":[{"rank","name","score","combo"}], "you":{"rank","score"}}
//   POST /v1/score {game, chart, diff, mode, name, token, provider, score, combo, version}
//        -> {"ok":true, "best":N, "rank":N}   (keeps each account's best per board)
//   POST /v1/link {token, old:[tokens]}  -> {"ok":true, "joined":N}
//        the accounts of one player's tokens made one (until v1.3.4 each game had its own)
// A name belongs to the first token that used it; another token gets 409.
const GAMES = new Set(["EBA", "OE1", "OE2"]);
const DIFFS = new Set(["e", "n", "h", "x"]);
const MODES = new Set(["touch", "button"]);
const CHART = /^([A-Za-z0-9]{2,8}|c:[0-9a-f]{16,64})$/;   // a stage's stem, or a custom's hash
const NAME = /^[\p{L}\p{N} _.\-]{2,20}$/u;
const MAX_SCORE = 20_000_000;
const RULESET = 1;                       // v1.3.3's scoring (Button-mode spinners capped)

// A custom difficulty gets a board only if it is a real song's worth of play. From the
// three games' 212 stock charts (7 Dec 2026): the shortest runs 86 s first note to last
// (Ouendan 2's finale part 1), Normal's sparsest 37 objects a minute, Easy's 21. Vanilla
// boards always count, Easy included; a custom difficulty below these still plays, it
// just has no board.
const CUSTOM_MIN_SECONDS = 75;
const CUSTOM_MIN_OBJECTS = 60;
const CUSTOM_MIN_PER_MINUTE = 35;
function eligibility(objects, seconds) {
  if (seconds < CUSTOM_MIN_SECONDS) return `shorter than ${CUSTOM_MIN_SECONDS} s`;
  if (objects < CUSTOM_MIN_OBJECTS) return `fewer than ${CUSTOM_MIN_OBJECTS} notes`;
  if ((objects / seconds) * 60 < CUSTOM_MIN_PER_MINUTE) return `fewer than ${CUSTOM_MIN_PER_MINUTE} notes a minute`;
  return null;
}

const json = (o, status = 200) =>
  new Response(JSON.stringify(o), { status, headers: { "content-type": "application/json", "access-control-allow-origin": "*" } });

async function sha256(s) {
  const d = await crypto.subtle.digest("SHA-256", new TextEncoder().encode(s));
  return [...new Uint8Array(d)].map((b) => b.toString(16).padStart(2, "0")).join("");
}

function board(q) {
  const b = { game: q.game, chart: q.chart, diff: q.diff, mode: q.mode };
  if (!GAMES.has(b.game) || !CHART.test(b.chart || "") || !DIFFS.has(b.diff) || !MODES.has(b.mode)) return null;
  return b;
}

// the account an identity belongs to (local: the game's token, hashed)
async function account(env, provider, token) {
  if (provider !== "local" || !/^[0-9a-f]{32,64}$/.test(token || "")) return null;
  return env.DB.prepare(
    "SELECT a.* FROM identities i JOIN accounts a ON a.id = i.account WHERE i.provider = 'local' AND i.subject = ?")
    .bind(await sha256(token)).first();
}

export default {
  async fetch(req, env) {
    const url = new URL(req.url);
    if (url.pathname === "/v1/board" && req.method === "GET") {
      const q = Object.fromEntries(url.searchParams);
      const b = board(q);
      if (!b) return json({ error: "bad board" }, 400);
      const limit = Math.min(100, Math.max(1, parseInt(q.limit || "50", 10)));
      const rows = await env.DB.prepare(
        `SELECT a.name, s.score, s.combo FROM scores s JOIN accounts a ON a.id = s.account
         WHERE game = ? AND chart = ? AND diff = ? AND mode = ? AND ruleset = ? ORDER BY s.score DESC, s.at ASC LIMIT ?`)
        .bind(b.game, b.chart, b.diff, b.mode, RULESET, limit).all();
      const out = { entries: rows.results.map((r, i) => ({ rank: i + 1, ...r })) };
      const me = await account(env, "local", q.token);
      if (me) {
        const mine = await env.DB.prepare(
          "SELECT score FROM scores WHERE account = ? AND game = ? AND chart = ? AND diff = ? AND mode = ?")
          .bind(me.id, b.game, b.chart, b.diff, b.mode).first();
        if (mine) {
          const above = await env.DB.prepare(
            "SELECT COUNT(*) AS n FROM scores WHERE game = ? AND chart = ? AND diff = ? AND mode = ? AND ruleset = ? AND score > ?")
            .bind(b.game, b.chart, b.diff, b.mode, RULESET, mine.score).first();
          out.you = { rank: above.n + 1, score: mine.score };
        }
      }
      return json(out);
    }
    if (url.pathname === "/v1/score" && req.method === "POST") {
      let p;
      try { p = await req.json(); } catch { return json({ error: "bad json" }, 400); }
      const b = board(p);
      if (!b) return json({ error: "bad board" }, 400);
      const score = Number(p.score), combo = Number(p.combo || 0);
      if (!Number.isInteger(score) || score <= 0 || score > MAX_SCORE) return json({ error: "bad score" }, 400);
      if (!NAME.test(p.name || "")) return json({ error: "bad name" }, 400);
      if ((p.provider || "local") !== "local") return json({ error: "provider not supported yet" }, 400);
      if (!/^[0-9a-f]{32,64}$/.test(p.token || "")) return json({ error: "bad token" }, 400);
      if (b.chart.startsWith("c:")) {                // a custom: only a registered, eligible difficulty
        const c = await env.DB.prepare("SELECT eligible, why FROM charts WHERE id = ? AND diff = ?").bind(b.chart, b.diff).first();
        if (!c) return json({ error: "custom not registered (POST /v1/chart first)" }, 409);
        if (!c.eligible) return json({ ok: false, board: false, why: c.why });
      }
      const subject = await sha256(p.token);
      let me = await account(env, "local", p.token);
      const owner = await env.DB.prepare("SELECT * FROM accounts WHERE name = ?").bind(p.name).first();
      if (owner && (!me || owner.id !== me.id)) return json({ error: "name taken" }, 409);
      const now = Date.now();
      if (!me) {
        await env.DB.prepare("INSERT INTO accounts (name, provider, subject, created) VALUES (?, 'local', ?, ?)")
          .bind(p.name, subject, now).run();
        me = await env.DB.prepare("SELECT * FROM accounts WHERE provider = 'local' AND subject = ?").bind(subject).first();
        await env.DB.prepare("INSERT OR IGNORE INTO identities (account, provider, subject, linked) VALUES (?, 'local', ?, ?)")
          .bind(me.id, subject, now).run();
      } else if (me.name !== p.name) {
        await env.DB.prepare("UPDATE accounts SET name = ? WHERE id = ?").bind(p.name, me.id).run();   // renamed
      }
      const grades = Array.isArray(p.grades) ? p.grades.slice(0, 4).map((x) => Math.max(0, Math.min(9999, x | 0))).join(",") : null;
      const rank = /^[SABCD]$/.test(p.rank || "") ? p.rank : null;
      await env.DB.prepare(               // every clear, for XP later
        `INSERT INTO clears (account, game, chart, diff, mode, score, combo, grades, rank, ruleset, version, at)
         VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`)
        .bind(me.id, b.game, b.chart, b.diff, b.mode, score, combo, grades, rank, RULESET, String(p.version || ""), now).run();
      await env.DB.prepare(
        `INSERT INTO scores (account, game, chart, diff, mode, score, combo, version, at, ruleset) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
         ON CONFLICT (account, game, chart, diff, mode) DO UPDATE SET
           score = excluded.score, combo = excluded.combo, version = excluded.version, at = excluded.at, ruleset = excluded.ruleset
         WHERE excluded.score > scores.score OR excluded.ruleset > scores.ruleset`)
        .bind(me.id, b.game, b.chart, b.diff, b.mode, score, combo, String(p.version || ""), now, RULESET).run();
      const best = await env.DB.prepare(
        "SELECT score FROM scores WHERE account = ? AND game = ? AND chart = ? AND diff = ? AND mode = ?")
        .bind(me.id, b.game, b.chart, b.diff, b.mode).first();
      const above = await env.DB.prepare(
        "SELECT COUNT(*) AS n FROM scores WHERE game = ? AND chart = ? AND diff = ? AND mode = ? AND score > ?")
        .bind(b.game, b.chart, b.diff, b.mode, best.score).first();
      return json({ ok: true, best: best.score, rank: above.n + 1 });
    }
    if (url.pathname === "/v1/link" && req.method === "POST") {    // holding the tokens is the proof they are one player's
      let p;
      try { p = await req.json(); } catch { return json({ error: "bad json" }, 400); }
      const ok = (t) => typeof t === "string" && /^[0-9a-f]{32,64}$/.test(t);
      if (!ok(p.token) || !Array.isArray(p.old) || p.old.length > 8 || !p.old.every(ok)) return json({ error: "bad token" }, 400);
      const others = [...new Set(p.old)].filter((t) => t !== p.token);
      let me = await account(env, "local", p.token);
      for (const t of others) me = me || (await account(env, "local", t));
      if (!me) return json({ ok: true, joined: 0 });       // none has sent a score yet
      const now = Date.now();
      let joined = 0;
      for (const t of [p.token, ...others]) {
        const a = await account(env, "local", t);
        if (a && a.id === me.id) continue;
        if (!a) {                                          // a token with no account yet: this one's
          await env.DB.prepare("INSERT OR IGNORE INTO identities (account, provider, subject, linked) VALUES (?, 'local', ?, ?)")
            .bind(me.id, await sha256(t), now).run();
          continue;
        }
        await env.DB.batch([                               // all of it or none
          env.DB.prepare(
            `INSERT INTO scores (account, game, chart, diff, mode, score, combo, version, at, ruleset)
             SELECT ?, game, chart, diff, mode, score, combo, version, at, ruleset FROM scores WHERE account = ?
             ON CONFLICT (account, game, chart, diff, mode) DO UPDATE SET
               score = excluded.score, combo = excluded.combo, version = excluded.version, at = excluded.at, ruleset = excluded.ruleset
             WHERE excluded.ruleset > scores.ruleset OR (excluded.ruleset = scores.ruleset AND excluded.score > scores.score)`)
            .bind(me.id, a.id),
          env.DB.prepare("DELETE FROM scores WHERE account = ?").bind(a.id),
          env.DB.prepare("UPDATE clears SET account = ? WHERE account = ?").bind(me.id, a.id),
          env.DB.prepare("UPDATE identities SET account = ? WHERE account = ?").bind(me.id, a.id),
          env.DB.prepare("UPDATE accounts SET xp = xp + ? WHERE id = ?").bind(a.xp, me.id),
          env.DB.prepare("DELETE FROM accounts WHERE id = ?").bind(a.id),
        ]);
        joined++;
      }
      return json({ ok: true, joined });
    }
    if (url.pathname === "/v1/chart" && req.method === "POST") {   // a custom difficulty, registered by its hash
      let p;
      try { p = await req.json(); } catch { return json({ error: "bad json" }, 400); }
      if (!/^c:[0-9a-f]{16,64}$/.test(p.chart || "") || !GAMES.has(p.game) || !DIFFS.has(p.diff) ||
          !/^[A-Za-z0-9]{2,8}$/.test(p.stage || "")) return json({ error: "bad chart" }, 400);
      const objects = Number(p.objects) | 0, seconds = Number(p.seconds);
      if (!(objects > 0 && objects < 5000 && seconds > 0 && seconds < 1800)) return json({ error: "bad stats" }, 400);
      const why = eligibility(objects, seconds);
      await env.DB.prepare(
        `INSERT OR IGNORE INTO charts (id, game, stage, diff, title, artist, objects, seconds, eligible, why, first)
         VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`)
        .bind(p.chart, p.game, p.stage, p.diff, String(p.title || "").slice(0, 80), String(p.artist || "").slice(0, 80),
              objects, seconds, why ? 0 : 1, why, Date.now()).run();
      const c = await env.DB.prepare("SELECT eligible, why FROM charts WHERE id = ? AND diff = ?").bind(p.chart, p.diff).first();
      return json({ ok: true, board: !!(c && c.eligible), why: c ? c.why : why });
    }
    return json({ error: "not found" }, 404);
  },
};
