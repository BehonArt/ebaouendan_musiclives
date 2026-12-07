-- Music LIVES leaderboards (Cloudflare D1, SQLite).
-- An account is a player: today a token the game made (provider 'local'); later
-- RecompLauncher's identity (provider 'recomplauncher') or Discord, linked to the same row.
CREATE TABLE IF NOT EXISTS accounts (
  id        INTEGER PRIMARY KEY AUTOINCREMENT,
  name      TEXT NOT NULL UNIQUE COLLATE NOCASE,
  provider  TEXT NOT NULL DEFAULT 'local',
  subject   TEXT NOT NULL,            -- the token's hash (local) or the provider's user id
  xp        INTEGER NOT NULL DEFAULT 0,   -- for the roguelike's levels later
  created   INTEGER NOT NULL,
  UNIQUE (provider, subject)
);
-- a board: game (EBA OE1 OE2), chart (SS05, or a custom's hash: c:<hash>), diff (e n h x), mode (touch button)
CREATE TABLE IF NOT EXISTS scores (
  account   INTEGER NOT NULL REFERENCES accounts(id),
  game      TEXT NOT NULL,
  chart     TEXT NOT NULL,
  diff      TEXT NOT NULL,
  mode      TEXT NOT NULL,
  score     INTEGER NOT NULL,
  combo     INTEGER NOT NULL DEFAULT 0,
  version   TEXT,
  at        INTEGER NOT NULL,
  PRIMARY KEY (account, game, chart, diff, mode)
);
CREATE INDEX IF NOT EXISTS board ON scores (game, chart, diff, mode, score DESC);
