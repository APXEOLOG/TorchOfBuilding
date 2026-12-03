// TorchOfBuilding feedback Worker (Cloudflare). The desktop app posts bug reports and, when the player opted in,
// its builds with the lines the calculator left out and what "Import from game" could not read. No secret lives in
// the app: the GitHub token is this Worker's secret (GITHUB_TOKEN), and nothing that names a person is stored (no IP
// address; uploads carry only the app's random install id).
//
// Bindings (wrangler.toml): DB (D1, schema.sql), FILES (KV: files up to 25 MB, no card needed on the free plan), RATE (rate limiter, optional), secrets GITHUB_TOKEN and
// ADMIN_TOKEN, vars GITHUB_REPO ("owner/name") and PUBLIC_URL (this Worker's own address, for file links). Optional
// secrets DISCORD_REPORTS_WEBHOOK and DISCORD_BUILDS_WEBHOOK: each new report / new shared build is also posted to that
// Discord channel (docs/discord-setup.md). A Discord failure never fails the request.
//
//   GET  /v1/health                  {ok, version}
//   POST /v1/report                  a bug or crash report -> GitHub issue (+ build and screenshot in KV)
//   POST /v1/builds                  an opted-in build upload
//   GET  /f/reports/<id>/<file>      a report's build or screenshot (linked from its public issue)
//   GET  /v1/admin/summary           counts and top unsupported lines / log notes (Authorization: Bearer ADMIN_TOKEN)

export const VERSION = 1;

export const LIMITS = {
    reportBytes: 6 * 1024 * 1024,     // a build plus a screenshot
    buildBytes: 2 * 1024 * 1024,
    screenshotBytes: 4 * 1024 * 1024,  // decoded PNG
    title: 120,
    text: 4000,
    lines: 500,
    lineChars: 300,
    notes: 300,
    sheetStats: 400,
    sheetValues: 4,
    reportsPerInstallDay: 5,
    reportsPerDay: 100,
    uploadsPerInstallDay: 200,
};

const JSON_HEADERS = { "content-type": "application/json; charset=utf-8" };

class HttpError extends Error {
    constructor(status, message) {
        super(message);
        this.status = status;
    }
}

function reply(status, body) {
    return new Response(JSON.stringify(body), { status, headers: JSON_HEADERS });
}

function today(now) {
    return now.toISOString().slice(0, 10);
}

function clip(value, max) {
    if (typeof value !== "string") return "";
    return value.replace(/\u0000/g, "").trim().slice(0, max);
}

// "0.10.0-alpha": letters, digits, dots and dashes only (it goes into issue titles and labels).
function appVersion(value) {
    const v = clip(value, 40);
    if (!/^[0-9A-Za-z.\-+]+$/.test(v)) throw new HttpError(400, "app version missing or malformed");
    return v;
}

// The app's random install id: a UUID (any version).
function installId(value) {
    if (typeof value !== "string" || !/^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/i.test(value))
        throw new HttpError(400, "installId must be a UUID");
    return value.toLowerCase();
}

async function readJson(request, maxBytes) {
    const length = Number(request.headers.get("content-length") || 0);
    if (length > maxBytes) throw new HttpError(413, "request too large");
    const text = await request.text();
    if (text.length > maxBytes) throw new HttpError(413, "request too large");
    try {
        const body = JSON.parse(text);
        if (!body || typeof body !== "object" || Array.isArray(body)) throw new Error();
        return body;
    } catch {
        throw new HttpError(400, "body must be a JSON object");
    }
}

export async function sha256Hex(text) {
    const digest = await crypto.subtle.digest("SHA-256", new TextEncoder().encode(text));
    return [...new Uint8Array(digest)].map((b) => b.toString(16).padStart(2, "0")).join("");
}

function randomId() {
    return crypto.randomUUID().replace(/-/g, "").slice(0, 16);
}

function decodeBase64(text, maxBytes) {
    if (typeof text !== "string" || !/^[A-Za-z0-9+/=\s]+$/.test(text)) throw new HttpError(400, "screenshot must be base64");
    const binary = atob(text.replace(/\s/g, ""));
    if (binary.length > maxBytes) throw new HttpError(413, "screenshot too large");
    const bytes = new Uint8Array(binary.length);
    for (let i = 0; i < binary.length; i++) bytes[i] = binary.charCodeAt(i);
    // PNG signature: the app sends PNG only.
    const png = [0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a];
    if (bytes.length < 8 || png.some((b, i) => bytes[i] !== b)) throw new HttpError(400, "screenshot must be a PNG");
    return bytes;
}

// Counts one more for (day, key) and refuses past the cap. The count is taken before the work, so a failing request
// still uses up its share (good enough against floods; a player never reaches these caps).
async function takeDaily(env, day, key, cap) {
    const row = await env.DB.prepare(
        "INSERT INTO daily (day, key, count) VALUES (?1, ?2, 1) ON CONFLICT (day, key) DO UPDATE SET count = count + 1 RETURNING count",
    ).bind(day, key).first();
    if (row && row.count > cap) throw new HttpError(429, "daily limit reached, try again tomorrow");
}

async function rateLimit(env, key) {
    if (!env.RATE) return;
    const { success } = await env.RATE.limit({ key });
    if (!success) throw new HttpError(429, "too many requests, slow down");
}

function fileUrl(env, key) {
    return `${String(env.PUBLIC_URL || "").replace(/\/+$/, "")}/f/${key}`;
}

// Markdown that a player's text cannot break out of: a fenced block with a fence longer than any run of backticks in it.
function fenced(text) {
    const longest = Math.max(2, ...[...text.matchAll(/`+/g)].map((m) => m[0].length));
    const fence = "`".repeat(longest + 1);
    return `${fence}text\n${text}\n${fence}`;
}

export function issueBody(report, links) {
    const parts = [
        `**Sent from the app** (TorchOfBuilding ${report.app}, ${report.os || "unknown OS"})`,
        "",
        "**What happened**",
        fenced(report.description || "(nothing written)"),
    ];
    if (report.expected) parts.push("", "**Expected**", fenced(report.expected));
    if (report.dps) parts.push("", `**App's DPS:** ${report.dps}`);
    if (links.build) parts.push("", `**Build file:** ${links.build}`);
    if (links.screenshot) parts.push("", "**Screenshot**", "", `![screenshot](${links.screenshot})`);
    parts.push("", `<sub>Report ${report.id}</sub>`);
    return parts.join("\n");
}

async function createIssue(env, title, body, labels) {
    const response = await fetch(`https://api.github.com/repos/${env.GITHUB_REPO}/issues`, {
        method: "POST",
        headers: {
            authorization: `Bearer ${env.GITHUB_TOKEN}`,
            accept: "application/vnd.github+json",
            "content-type": "application/json",
            "user-agent": "TorchOfBuilding-feedback-worker",
            "x-github-api-version": "2022-11-28",
        },
        body: JSON.stringify({ title, body, labels }),
    });
    if (!response.ok) throw new HttpError(502, `GitHub refused the issue (${response.status})`);
    const issue = await response.json();
    return issue.html_url;
}

// Posts one message through a Discord webhook. Best effort: Discord being down or the webhook deleted is logged and
// ignored, since the report or upload itself already succeeded. No mention in player text may ping anyone.
export async function postDiscord(webhook, message) {
    if (!webhook) return false;
    try {
        const response = await fetch(webhook, {
            method: "POST",
            headers: { "content-type": "application/json", "user-agent": "TorchOfBuilding-feedback-worker" },
            body: JSON.stringify({ ...message, allowed_mentions: { parse: [] } }),
        });
        if (!response.ok) console.error(`Discord webhook refused the message (${response.status})`);
        return response.ok;
    } catch (error) {
        console.error(`Discord webhook failed: ${error}`);
        return false;
    }
}

// Discord's embed limits: title 256, description 4096, field value 1024.
function cut(text, max) {
    return text.length <= max ? text : `${text.slice(0, max - 1)}…`;
}

export function reportMessage(kind, title, report, issueUrl, links) {
    const fields = [{ name: "Version", value: report.app, inline: true }];
    if (report.dps) fields.push({ name: "App's DPS", value: report.dps, inline: true });
    const attached = [links.build && "build", links.screenshot && "screenshot"].filter(Boolean);
    if (attached.length) fields.push({ name: "Attached", value: attached.join(", "), inline: true });
    return {
        embeds: [{
            title: cut(`[${kind === "crash" ? "Crash" : "Bug"}] ${title}`, 256),
            url: issueUrl,
            description: cut(report.description, 1000),
            color: kind === "crash" ? 0xd9534f : 0xf0ad4e,
            fields,
        }],
    };
}

// "6.204T", as the app's DPS panel shows it (dpsText in app/MainWindowFeedback.cpp).
export function dpsText(dps) {
    if (!(dps > 0)) return "0";
    for (const [scale, unit] of [[1e12, "T"], [1e9, "B"], [1e6, "M"], [1e3, "K"]])
        if (dps >= scale) return `${(dps / scale).toFixed(3)}${unit}`;
    return dps.toFixed(0);
}

// A shared build's summary for a private maintainers' channel. The build file itself stays private (not linked).
export function buildMessage(upload) {
    const fields = [
        { name: "Hero", value: upload.hero || "?", inline: true },
        { name: "Skill", value: upload.skill || "?", inline: true },
        { name: "Version", value: upload.app, inline: true },
    ];
    if (upload.dps !== null) fields.push({ name: "DPS", value: dpsText(upload.dps), inline: true });
    const list = (items, max) => cut(items.slice(0, max).join("\n"), 1024);
    if (upload.lines.length) fields.push({ name: `Unread lines (${upload.lines.length})`, value: list(upload.lines, 15) });
    if (upload.notes.length) fields.push({ name: `Import notes (${upload.notes.length})`, value: list(upload.notes, 10) });
    return { embeds: [{ title: upload.known ? "Shared build (seen before)" : "New shared build", color: 0x5bc0de, fields }] };
}

async function handleReport(request, env, now) {
    const body = await readJson(request, LIMITS.reportBytes);
    const install = installId(body.installId);
    const app = appVersion(body.app);
    const kind = body.kind === "crash" ? "crash" : "bug";
    const title = clip(body.title, LIMITS.title);
    const description = clip(body.description, LIMITS.text);
    if (!title) throw new HttpError(400, "title is required");
    if (!description) throw new HttpError(400, "description is required");
    await rateLimit(env, `report:${install}`);
    const day = today(now);
    await takeDaily(env, day, `report:${install}`, LIMITS.reportsPerInstallDay);
    await takeDaily(env, day, "report:all", LIMITS.reportsPerDay);

    const report = {
        id: randomId(),
        app,
        os: clip(body.os, 80),
        description,
        expected: clip(body.expected, LIMITS.text),
        dps: clip(body.dps, 40),
    };
    const links = {};
    if (body.build !== undefined && body.build !== null) {
        if (typeof body.build !== "object" || Array.isArray(body.build)) throw new HttpError(400, "build must be an object");
        const text = JSON.stringify(body.build);
        if (text.length > LIMITS.buildBytes) throw new HttpError(413, "build too large");
        const key = `reports/${report.id}/build.json`;
        await env.FILES.put(key, text, { metadata: { contentType: "application/json" } });
        links.build = fileUrl(env, key);
    }
    if (body.screenshot) {
        const png = decodeBase64(body.screenshot, LIMITS.screenshotBytes);
        const key = `reports/${report.id}/screenshot.png`;
        await env.FILES.put(key, png, { metadata: { contentType: "image/png" } });
        links.screenshot = fileUrl(env, key);
    }
    const issueTitle = `[${kind === "crash" ? "Crash" : "Bug"}] ${title}`;
    const issueUrl = await createIssue(env, issueTitle, issueBody(report, links), ["from-app", kind, app]);
    await env.DB.prepare(
        "INSERT INTO reports (id, created, app, kind, title, issue_url, has_build, has_screenshot) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8)",
    ).bind(report.id, now.toISOString(), app, kind, title, issueUrl, links.build ? 1 : 0, links.screenshot ? 1 : 0).run();
    await postDiscord(env.DISCORD_REPORTS_WEBHOOK, reportMessage(kind, title, report, issueUrl, links));
    return reply(201, { id: report.id, issue: issueUrl });
}

// The game's character sheet as the app read it from the log: [{name, id, values: [numbers]}], or null when absent.
export function gameSheet(value) {
    if (value === undefined || value === null) return null;
    if (!Array.isArray(value)) throw new HttpError(400, "log.sheet must be a list");
    const out = [];
    for (const stat of value.slice(0, LIMITS.sheetStats)) {
        if (!stat || typeof stat !== "object") throw new HttpError(400, "log.sheet entries must be objects");
        const name = clip(stat.name, 120);
        const values = Array.isArray(stat.values) ? stat.values.slice(0, LIMITS.sheetValues).filter(Number.isFinite) : [];
        if (name) out.push({ name, id: Number.isInteger(stat.id) ? stat.id : 0, values });
    }
    return out.length ? out : null;
}

function stringList(value, maxItems, maxChars) {
    if (value === undefined || value === null) return [];
    if (!Array.isArray(value)) throw new HttpError(400, "expected a list of strings");
    const seen = new Set();
    for (const item of value.slice(0, maxItems)) {
        const s = clip(item, maxChars);
        if (s) seen.add(s);
    }
    return [...seen];
}

async function handleBuild(request, env, now) {
    const body = await readJson(request, LIMITS.buildBytes + 256 * 1024);
    const install = installId(body.installId);
    const app = appVersion(body.app);
    if (!body.build || typeof body.build !== "object" || Array.isArray(body.build)) throw new HttpError(400, "build must be an object");
    const text = JSON.stringify(body.build);
    if (text.length > LIMITS.buildBytes) throw new HttpError(413, "build too large");
    const lines = stringList(body.unsupported, LIMITS.lines, LIMITS.lineChars);
    const notes = stringList(body.log && body.log.notes, LIMITS.notes, LIMITS.lineChars);
    const sheet = gameSheet(body.log && body.log.sheet);
    const dps = Number.isFinite(body.dps) ? body.dps : null;
    const hero = clip(body.hero, 80) || null;
    const skill = clip(body.skill, 80) || null;

    await rateLimit(env, `build:${install}`);
    const day = today(now);
    await takeDaily(env, day, `build:${install}`, LIMITS.uploadsPerInstallDay);

    const hash = await sha256Hex(text);
    const stamp = now.toISOString();
    // A new (install, build) pair counts its lines and notes; the same player re-sending the same build does not.
    const fresh = await env.DB.prepare(
        "INSERT INTO uploads (install, hash, day) VALUES (?1, ?2, ?3) ON CONFLICT (install, hash) DO NOTHING RETURNING hash",
    ).bind(install, hash, day).first();
    if (!fresh) return reply(200, { hash, duplicate: true });

    const known = await env.DB.prepare("SELECT hash FROM builds WHERE hash = ?1").bind(hash).first();
    if (!known) await env.FILES.put(`builds/${hash}.json`, text, { metadata: { contentType: "application/json" } });
    const statements = [
        env.DB.prepare(
            `INSERT INTO builds (hash, first_seen, last_seen, app, hero, skill, dps, installs) VALUES (?1, ?2, ?2, ?3, ?4, ?5, ?6, 1)
             ON CONFLICT (hash) DO UPDATE SET last_seen = ?2, installs = installs + 1`,
        ).bind(hash, stamp, app, hero, skill, dps),
    ];
    for (const line of lines)
        statements.push(env.DB.prepare(
            `INSERT INTO unsupported_lines (line, count, first_seen, last_seen, app) VALUES (?1, 1, ?2, ?2, ?3)
             ON CONFLICT (line) DO UPDATE SET count = count + 1, last_seen = ?2, app = ?3`,
        ).bind(line, stamp, app));
    for (const note of notes)
        statements.push(env.DB.prepare(
            `INSERT INTO log_notes (note, count, first_seen, last_seen, app) VALUES (?1, 1, ?2, ?2, ?3)
             ON CONFLICT (note) DO UPDATE SET count = count + 1, last_seen = ?2, app = ?3`,
        ).bind(note, stamp, app));
    if (sheet)
        statements.push(env.DB.prepare(
            "INSERT INTO game_sheets (install, hash, created, app, sheet) VALUES (?1, ?2, ?3, ?4, ?5) ON CONFLICT (install, hash) DO NOTHING",
        ).bind(install, hash, stamp, app, JSON.stringify(sheet)));
    await env.DB.batch(statements);
    await postDiscord(env.DISCORD_BUILDS_WEBHOOK, buildMessage({ hero, skill, app, dps, lines, notes, known: !!known }));
    return reply(201, { hash, duplicate: false });
}

async function handleFile(env, path) {
    // Only report files are public (their issue links them); uploaded builds stay private.
    const key = decodeURIComponent(path.slice("/f/".length));
    if (!/^reports\/[0-9a-f]{16}\/(build\.json|screenshot\.png)$/.test(key)) throw new HttpError(404, "not found");
    const data = await env.FILES.get(key, { type: "arrayBuffer" });
    if (!data) throw new HttpError(404, "not found");
    const type = key.endsWith(".png") ? "image/png" : "application/json; charset=utf-8";
    return new Response(data, { headers: { "content-type": type, "cache-control": "public, max-age=86400" } });
}

function timingSafeEqual(a, b) {
    if (typeof a !== "string" || typeof b !== "string" || a.length !== b.length) return false;
    let diff = 0;
    for (let i = 0; i < a.length; i++) diff |= a.charCodeAt(i) ^ b.charCodeAt(i);
    return diff === 0;
}

async function handleSummary(request, env) {
    const auth = request.headers.get("authorization") || "";
    if (!env.ADMIN_TOKEN || !timingSafeEqual(auth, `Bearer ${env.ADMIN_TOKEN}`)) throw new HttpError(401, "unauthorized");
    const count = async (table) => (await env.DB.prepare(`SELECT COUNT(*) AS n FROM ${table}`).first()).n;
    const top = async (sql) => (await env.DB.prepare(sql).all()).results;
    return reply(200, {
        reports: await count("reports"),
        builds: await count("builds"),
        gameSheets: await count("game_sheets"),
        installs: (await env.DB.prepare("SELECT COUNT(DISTINCT install) AS n FROM uploads").first()).n,
        topUnsupported: await top("SELECT line, count, last_seen, app FROM unsupported_lines ORDER BY count DESC, last_seen DESC LIMIT 100"),
        topLogNotes: await top("SELECT note, count, last_seen, app FROM log_notes ORDER BY count DESC, last_seen DESC LIMIT 100"),
        topSkills: await top("SELECT skill, COUNT(*) AS builds FROM builds GROUP BY skill ORDER BY builds DESC LIMIT 30"),
        topHeroes: await top("SELECT hero, COUNT(*) AS builds FROM builds GROUP BY hero ORDER BY builds DESC LIMIT 30"),
    });
}

export async function handle(request, env, now = new Date()) {
    const url = new URL(request.url);
    try {
        if (request.method === "GET" && url.pathname === "/v1/health") return reply(200, { ok: true, version: VERSION });
        if (request.method === "POST" && url.pathname === "/v1/report") return await handleReport(request, env, now);
        if (request.method === "POST" && url.pathname === "/v1/builds") return await handleBuild(request, env, now);
        if (request.method === "GET" && url.pathname.startsWith("/f/")) return await handleFile(env, url.pathname);
        if (request.method === "GET" && url.pathname === "/v1/admin/summary") return await handleSummary(request, env);
        throw new HttpError(404, "not found");
    } catch (error) {
        if (error instanceof HttpError) return reply(error.status, { error: error.message });
        console.error(error);
        return reply(500, { error: "internal error" });
    }
}

export default {
    fetch(request, env) {
        return handle(request, env);
    },
};
