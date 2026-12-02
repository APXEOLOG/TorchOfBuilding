-- TorchOfBuilding feedback database (Cloudflare D1). No IP addresses or names are stored: an upload carries only a
-- random install id the app makes on first opt-in (and can reset).

-- Bug and crash reports sent from the app's Help -> Report a bug. Each one is also a GitHub issue.
CREATE TABLE IF NOT EXISTS reports (
    id TEXT PRIMARY KEY,
    created TEXT NOT NULL,
    app TEXT NOT NULL,
    kind TEXT NOT NULL,           -- "bug" or "crash"
    title TEXT NOT NULL,
    issue_url TEXT,
    has_build INTEGER NOT NULL DEFAULT 0,
    has_screenshot INTEGER NOT NULL DEFAULT 0
);

-- Distinct builds (by the SHA-256 of their JSON); the file itself is in KV at builds/<hash>.json.
CREATE TABLE IF NOT EXISTS builds (
    hash TEXT PRIMARY KEY,
    first_seen TEXT NOT NULL,
    last_seen TEXT NOT NULL,
    app TEXT NOT NULL,
    hero TEXT,
    skill TEXT,
    dps REAL,
    installs INTEGER NOT NULL DEFAULT 1
);

-- Which install sent which build: one row per pair, so one player saving the same build often counts once.
CREATE TABLE IF NOT EXISTS uploads (
    install TEXT NOT NULL,
    hash TEXT NOT NULL,
    day TEXT NOT NULL,
    PRIMARY KEY (install, hash)
);

-- Affix lines the calculator left out or could not read, counted once per (install, build).
CREATE TABLE IF NOT EXISTS unsupported_lines (
    line TEXT PRIMARY KEY,
    count INTEGER NOT NULL DEFAULT 0,
    first_seen TEXT NOT NULL,
    last_seen TEXT NOT NULL,
    app TEXT NOT NULL
);

-- What "Import from game" could not read (unknown item ids, missing tiers, ...), counted the same way.
CREATE TABLE IF NOT EXISTS log_notes (
    note TEXT PRIMARY KEY,
    count INTEGER NOT NULL DEFAULT 0,
    first_seen TEXT NOT NULL,
    last_seen TEXT NOT NULL,
    app TEXT NOT NULL
);

-- Daily caps (per install and overall), so a broken or abusive client cannot flood the issues or the database.
CREATE TABLE IF NOT EXISTS daily (
    day TEXT NOT NULL,
    key TEXT NOT NULL,
    count INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (day, key)
);

-- The in-game character sheet "Import from game" found in the log with a shared build (the game's own numbers, to
-- compare with the app's Sheet): one row per (install, build), the sheet as JSON [{name, id, values}].
CREATE TABLE IF NOT EXISTS game_sheets (
    install TEXT NOT NULL,
    hash TEXT NOT NULL,
    created TEXT NOT NULL,
    app TEXT NOT NULL,
    sheet TEXT NOT NULL,
    PRIMARY KEY (install, hash)
);
