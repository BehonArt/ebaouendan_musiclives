# Music LIVES leaderboard server

The server the games' in-song leaderboards talk to (`src/eba_leaderboard.cpp`): a
Cloudflare Worker and a D1 database. The free tier is plenty for a fan project.

## Live

https://musiclives-leaderboards.neonriffs.workers.dev (deployed 7 Dec 2026, Behon's Cloudflare account;
D1 database `musiclives`). Redeploy after editing worker.js: `npx wrangler deploy`.

## Changing the database (never wipe)

The schema grows by numbered files in `migrations/`; each runs once:

```
npx wrangler d1 migrations apply musiclives --remote
npx wrangler deploy
```

`0001_init.sql` is the launch schema (already applied by hand; it is all `IF NOT EXISTS`).
`0002` adds the clears log (XP later, back to day one), `ruleset` on scores, `identities`
(several sign-ins to one account) and `charts` (customs by hash, with their board rule).

## Deploy (once)

```
npx wrangler login
npx wrangler d1 create musiclives        # put the id it prints into wrangler.toml
npx wrangler d1 execute musiclives --remote --file schema.sql --yes
npx wrangler deploy                          # prints https://musiclives-leaderboards.<you>.workers.dev
```

Then in each game: Game > Leaderboard settings > Server = that URL (or `url=` in
`leaderboard.ini`). A release can ship the URL as the default.

## API

- `GET /v1/board?game=EBA&chart=SS05&diff=n&mode=touch&limit=50&token=...`
  returns `{"entries":[{"rank","name","score","combo"}], "you":{"rank","score"}}`.
- `POST /v1/score` with `{game, chart, diff, mode, name, token, provider, score, combo, version}`.
  Each account keeps its best per board.
- `POST /v1/link` with `{token, old:[tokens]}` joins one player's accounts (each game once made its own
  token): best scores, clears and XP go to `token`'s. **Written 16 Dec 2026, not deployed yet**; until then
  the games get a 404 and try again another time.

Boards: `game` is EBA, OE1 or OE2. `chart` is a stage's stem (SS05, OS03, s03), or later
`c:<hash>` for a custom. `diff` is one of e n h x, and `mode` is touch (red in the game) or
button (blue).

## Accounts: one identity for everything

Today a player is a name plus a random token the game makes (`provider: local`). The
first token to use a name owns it. The `accounts` table is built so that other identities
can attach to the same row later:

1. **RecompLauncher.** When the launcher gives the game its signed-in user (its SDK has
   no such call yet), the game sends `provider: "recomplauncher"` with the launcher's
   user id and a token the server can verify with the launcher's backend. Scores, XP and
   unlocks then follow the launcher account, and the RecompLauncher name is the board
   name. The ask for elripalda is a call like `rl_ach_user(&name, &id, &proof)`, plus a
   way for a third-party server to check `proof`.
2. **Discord**, for players outside the launcher (OAuth on a small web page, linking the
   local token to the Discord id).

XP and levels (`accounts.xp`) are for the roguelike mode later.

## Testing on this PC

`node tools/leaderboard_server/local_server.mjs` runs `worker.js` on a database in memory
(`--without-link`: as it is online today). `python tools/leaderboard_server/test_identity.py` plays
the games' sending against both. Neither touches the real server.

## Not yet

- Checking replays: a run could send its replay's hash, and the replay itself on request.
- Customs' boards: `chart = c:<hash>` of the custom's chart files, audio and stage.
- Rate limits: add Cloudflare's rate-limiting rule on `/v1/score`.
