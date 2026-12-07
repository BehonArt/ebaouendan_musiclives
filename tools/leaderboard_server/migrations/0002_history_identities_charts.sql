-- 0002 (7 Dec 2026, before launch): what the later updates build on, so nothing is wiped.
-- clears:     every clear sent, not just bests: XP and levels (v1.4) are computed from it,
--             back to the first day, so launch-day players earn XP retroactively.
-- ruleset:    the scoring rules a score was made under (1 = v1.3.3: Button-mode spinners
--             capped). A later rule change makes ruleset 2; old boards stay readable.
-- identities: the ways into an account (local token today; RecompLauncher, Discord later),
--             so linking a new sign-in keeps every score.
-- charts:     customs registered by hash (c:<sha256>), with what decides their board.
ALTER TABLE scores ADD COLUMN ruleset INTEGER NOT NULL DEFAULT 1;

CREATE TABLE IF NOT EXISTS clears (
  id       INTEGER PRIMARY KEY AUTOINCREMENT,
  account  INTEGER NOT NULL REFERENCES accounts(id),
  game     TEXT NOT NULL,
  chart    TEXT NOT NULL,
  diff     TEXT NOT NULL,
  mode     TEXT NOT NULL,
  score    INTEGER NOT NULL,
  combo    INTEGER NOT NULL DEFAULT 0,
  grades   TEXT,                 -- "300,100,50,miss" when the game sends them
  rank     TEXT,                 -- S A B C D when known
  ruleset  INTEGER NOT NULL DEFAULT 1,
  version  TEXT,
  at       INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS clears_account ON clears (account, at);
-- the scores sent before this migration (launch-day tests) enter the log too, so they earn XP
INSERT INTO clears (account, game, chart, diff, mode, score, combo, ruleset, version, at)
  SELECT account, game, chart, diff, mode, score, combo, 1, version, at FROM scores;

CREATE TABLE IF NOT EXISTS identities (
  account   INTEGER NOT NULL REFERENCES accounts(id),
  provider  TEXT NOT NULL,        -- local, recomplauncher, discord
  subject   TEXT NOT NULL,        -- the token's hash, or the provider's user id
  linked    INTEGER NOT NULL,
  PRIMARY KEY (provider, subject)
);
INSERT OR IGNORE INTO identities (account, provider, subject, linked)
  SELECT id, provider, subject, created FROM accounts;

CREATE TABLE IF NOT EXISTS charts (
  id        TEXT NOT NULL,        -- c:<sha256 of the custom's charts, audio and stage>
  game      TEXT NOT NULL,
  stage     TEXT NOT NULL,
  diff      TEXT NOT NULL,
  title     TEXT,
  artist    TEXT,
  objects   INTEGER NOT NULL,
  seconds   REAL NOT NULL,        -- first note to last
  eligible  INTEGER NOT NULL,     -- 1: it has a board
  why       TEXT,                 -- why not
  first     INTEGER NOT NULL,
  PRIMARY KEY (id, diff)          -- each difficulty judged on its own
);
