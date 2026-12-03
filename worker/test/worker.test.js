// Runs the Worker against stand-ins: D1 on Node's built-in SQLite with the real schema.sql, KV as a Map and GitHub
// as a fake fetch. `node --test` from worker/ (no packages to install).
import { test, beforeEach, afterEach } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { DatabaseSync } from "node:sqlite";
import { handle, issueBody, dpsText, LIMITS } from "../src/index.js";

const schema = readFileSync(new URL("../schema.sql", import.meta.url), "utf8");
const INSTALL = "123e4567-e89b-42d3-a456-426614174000";
const OTHER = "223e4567-e89b-42d3-a456-426614174000";
const PNG = Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 1, 2, 3]).toString("base64");

function fakeD1() {
    const db = new DatabaseSync(":memory:");
    db.exec(schema);
    const statement = (sql, args = []) => ({
        sql,
        args,
        bind: (...values) => statement(sql, values),
        first: async () => db.prepare(sql).get(...args) ?? null,
        run: async () => db.prepare(sql).run(...args),
        all: async () => ({ results: db.prepare(sql).all(...args) }),
    });
    return {
        raw: db,
        prepare: (sql) => statement(sql),
        batch: async (list) => {
            db.exec("BEGIN");
            try {
                for (const s of list) db.prepare(s.sql).run(...s.args);
                db.exec("COMMIT");
            } catch (e) {
                db.exec("ROLLBACK");
                throw e;
            }
        },
    };
}

function fakeKV() {
    const store = new Map();
    return {
        store,
        put: async (key, value) => store.set(key, value),
        get: async (key) => (store.has(key) ? store.get(key) : null),
    };
}

let env, issues, discord, realFetch;
beforeEach(() => {
    env = { DB: fakeD1(), FILES: fakeKV(), GITHUB_TOKEN: "gh-secret", GITHUB_REPO: "owner/repo", PUBLIC_URL: "https://fb.example/", ADMIN_TOKEN: "admin-secret" };
    issues = [];
    discord = [];
    realFetch = globalThis.fetch;
    globalThis.fetch = async (url, init) => {
        if (String(url).startsWith("https://discord.example/")) {
            discord.push({ url, body: JSON.parse(init.body) });
            return new Response(null, { status: url.endsWith("/down") ? 500 : 204 });
        }
        issues.push({ url, init, body: JSON.parse(init.body) });
        return new Response(JSON.stringify({ html_url: `https://github.com/owner/repo/issues/${issues.length}` }), { status: 201 });
    };
});
afterEach(() => {
    globalThis.fetch = realFetch;
});

const post = (path, body) => handle(new Request(`https://fb.example${path}`, { method: "POST", body: JSON.stringify(body) }), env);
const get = (path, headers = {}) => handle(new Request(`https://fb.example${path}`, { headers }), env);
const report = (extra = {}) => ({ installId: INSTALL, app: "0.10.0-alpha", os: "Windows 11", title: "DPS wrong", description: "Too high", ...extra });
const upload = (extra = {}) => ({ installId: INSTALL, app: "0.10.0-alpha", build: { hero: "Rosa", items: [] }, dps: 1.5e12, hero: "Rosa", skill: "Gale Slash", unsupported: ["+5% Foo"], ...extra });

test("health answers", async () => {
    const r = await get("/v1/health");
    assert.equal(r.status, 200);
    assert.deepEqual(await r.json(), { ok: true, version: 1 });
});

test("a report becomes a GitHub issue with its build and screenshot linked", async () => {
    const r = await post("/v1/report", report({ build: { hero: "Rosa" }, screenshot: PNG, expected: "6.1T", dps: "6.20T" }));
    assert.equal(r.status, 201);
    const { id, issue } = await r.json();
    assert.match(id, /^[0-9a-f]{16}$/);
    assert.equal(issue, "https://github.com/owner/repo/issues/1");
    assert.equal(issues.length, 1);
    assert.equal(issues[0].url, "https://api.github.com/repos/owner/repo/issues");
    assert.equal(issues[0].init.headers.authorization, "Bearer gh-secret");
    assert.equal(issues[0].body.title, "[Bug] DPS wrong");
    assert.deepEqual(issues[0].body.labels, ["from-app", "bug", "0.10.0-alpha"]);
    assert.match(issues[0].body.body, new RegExp(`https://fb.example/f/reports/${id}/build.json`));
    assert.match(issues[0].body.body, /!\[screenshot\]\(https:\/\/fb.example\/f\/reports\/[0-9a-f]+\/screenshot.png\)/);
    assert.ok(env.FILES.store.has(`reports/${id}/build.json`));
    const row = env.DB.raw.prepare("SELECT * FROM reports WHERE id = ?").get(id);
    assert.equal(row.has_build, 1);
    assert.equal(row.has_screenshot, 1);
    assert.equal(row.issue_url, issue);

    const file = await get(`/f/reports/${id}/build.json`);
    assert.equal(file.status, 200);
    assert.deepEqual(JSON.parse(await file.text()), { hero: "Rosa" });
});

test("crash reports are labelled crash", async () => {
    await post("/v1/report", report({ kind: "crash" }));
    assert.equal(issues[0].body.title, "[Crash] DPS wrong");
    assert.ok(issues[0].body.labels.includes("crash"));
});

test("a report needs a title, a description, a UUID install id and a clean version", async () => {
    for (const bad of [report({ title: "" }), report({ description: "  " }), report({ installId: "me" }), report({ app: "1.0 <b>" })]) {
        const r = await post("/v1/report", bad);
        assert.equal(r.status, 400);
    }
    assert.equal(issues.length, 0);
});

test("a screenshot must be a PNG", async () => {
    const r = await post("/v1/report", report({ screenshot: Buffer.from("GIF89a....").toString("base64") }));
    assert.equal(r.status, 400);
    assert.equal(issues.length, 0);
});

test("player text cannot break out of its block in the issue", () => {
    const body = issueBody({ id: "x", app: "1", os: "w", description: "```\n# injected\n```" }, {});
    assert.match(body, /````text\n```\n# injected\n```\n````/);
});

test("reports are capped per install per day", async () => {
    for (let i = 0; i < LIMITS.reportsPerInstallDay; i++) assert.equal((await post("/v1/report", report())).status, 201);
    assert.equal((await post("/v1/report", report())).status, 429);
    assert.equal((await post("/v1/report", report({ installId: OTHER }))).status, 201);
});

test("GitHub refusing an issue is reported, not hidden", async () => {
    globalThis.fetch = async () => new Response("no", { status: 403 });
    const r = await post("/v1/report", report());
    assert.equal(r.status, 502);
});

test("only report files are served", async () => {
    await post("/v1/builds", upload());
    const [key] = [...env.FILES.store.keys()];
    assert.match(key, /^builds\/[0-9a-f]{64}\.json$/);
    assert.equal((await get(`/f/${key}`)).status, 404);
    assert.equal((await get("/f/reports/../builds/x.json")).status, 404);
});

test("a build upload stores the build once and counts its lines per install", async () => {
    let r = await post("/v1/builds", upload({ log: { notes: ["Helmet: unknown affix id 107329999"] } }));
    assert.equal(r.status, 201);
    const { hash } = await r.json();
    assert.equal(env.FILES.store.size, 1);

    r = await post("/v1/builds", upload());   // the same player, same build: nothing counted again
    assert.equal(r.status, 200);
    assert.equal((await r.json()).duplicate, true);

    r = await post("/v1/builds", upload({ installId: OTHER }));   // another player, same build
    assert.equal(r.status, 201);
    assert.equal(env.FILES.store.size, 1);

    const build = env.DB.raw.prepare("SELECT * FROM builds WHERE hash = ?").get(hash);
    assert.equal(build.installs, 2);
    assert.equal(build.skill, "Gale Slash");
    assert.equal(build.dps, 1.5e12);
    assert.equal(env.DB.raw.prepare("SELECT count FROM unsupported_lines WHERE line = '+5% Foo'").get().count, 2);
    assert.equal(env.DB.raw.prepare("SELECT count FROM log_notes").get().count, 1);
});

test("an import's game sheet is kept with the build", async () => {
    const sheet = [{ name: "Spell DPS", id: 10103, values: [2606.69] }, { name: "Total Main-Hand Attack Damage", id: 10200, values: [708.4, 1047.7] }];
    const r = await post("/v1/builds", upload({ log: { notes: [], sheet } }));
    const { hash } = await r.json();
    const row = env.DB.raw.prepare("SELECT * FROM game_sheets WHERE hash = ?").get(hash);
    assert.deepEqual(JSON.parse(row.sheet), sheet);
    assert.equal((await post("/v1/builds", upload({ installId: OTHER, log: { sheet: "x" } }))).status, 400);
});

test("a build upload needs a build object", async () => {
    assert.equal((await post("/v1/builds", upload({ build: [] }))).status, 400);
    assert.equal((await post("/v1/builds", upload({ build: undefined }))).status, 400);
    assert.equal((await post("/v1/builds", upload({ unsupported: "x" }))).status, 400);
});

test("oversized bodies are refused", async () => {
    const big = "x".repeat(LIMITS.buildBytes + 10);
    assert.equal((await post("/v1/builds", upload({ build: { big } }))).status, 413);
});

test("no IP address is stored", async () => {
    const request = new Request("https://fb.example/v1/builds", { method: "POST", headers: { "cf-connecting-ip": "203.0.113.9" }, body: JSON.stringify(upload()) });
    await handle(request, env);
    const dump = JSON.stringify(env.DB.raw.prepare("SELECT * FROM uploads").all()) + JSON.stringify(env.DB.raw.prepare("SELECT * FROM builds").all());
    assert.ok(!dump.includes("203.0.113.9"));
});

test("the summary needs the admin token", async () => {
    await post("/v1/builds", upload());
    assert.equal((await get("/v1/admin/summary")).status, 401);
    assert.equal((await get("/v1/admin/summary", { authorization: "Bearer nope" })).status, 401);
    const r = await get("/v1/admin/summary", { authorization: "Bearer admin-secret" });
    assert.equal(r.status, 200);
    const s = await r.json();
    assert.equal(s.builds, 1);
    assert.equal(s.installs, 1);
    assert.equal(s.topUnsupported[0].line, "+5% Foo");
});

test("without webhooks nothing goes to Discord", async () => {
    await post("/v1/report", report());
    await post("/v1/builds", upload());
    assert.equal(discord.length, 0);
});

test("a report is posted to the reports channel with its issue link and no pings", async () => {
    env.DISCORD_REPORTS_WEBHOOK = "https://discord.example/reports";
    await post("/v1/report", report({ title: "@everyone DPS wrong", kind: "crash", dps: "6.20T", screenshot: PNG }));
    assert.equal(discord.length, 1);
    const { url, body } = discord[0];
    assert.equal(url, "https://discord.example/reports");
    assert.deepEqual(body.allowed_mentions, { parse: [] });
    const embed = body.embeds[0];
    assert.equal(embed.title, "[Crash] @everyone DPS wrong");
    assert.equal(embed.url, "https://github.com/owner/repo/issues/1");
    assert.equal(embed.description, "Too high");
    assert.deepEqual(embed.fields.map((f) => f.value), ["0.10.0-alpha", "6.20T", "screenshot"]);
});

test("a Discord failure does not fail the report", async () => {
    env.DISCORD_REPORTS_WEBHOOK = "https://discord.example/down";
    assert.equal((await post("/v1/report", report())).status, 201);
    globalThis.fetch = async (url, init) =>
        String(url).includes("discord") ? Promise.reject(new Error("offline")) : new Response(JSON.stringify({ html_url: "x" }), { status: 201 });
    assert.equal((await post("/v1/report", report({ installId: OTHER }))).status, 201);
});

test("a fresh shared build is posted to the builds channel, a re-send is not", async () => {
    env.DISCORD_BUILDS_WEBHOOK = "https://discord.example/builds";
    await post("/v1/builds", upload());
    await post("/v1/builds", upload());
    await post("/v1/builds", upload({ installId: OTHER }));
    assert.equal(discord.length, 2);
    const [first, second] = discord.map((d) => d.body.embeds[0]);
    assert.equal(first.title, "New shared build");
    assert.equal(second.title, "Shared build (seen before)");
    assert.deepEqual(first.fields.slice(0, 4).map((f) => f.value), ["Rosa", "Gale Slash", "0.10.0-alpha", "1.500T"]);
    assert.equal(first.fields[4].value, "+5% Foo");
    assert.ok(!JSON.stringify(discord).includes("builds/"), "the build file is never linked");
});

test("DPS reads as the app shows it", () => {
    assert.equal(dpsText(6.2041e12), "6.204T");
    assert.equal(dpsText(249e9), "249.000B");
    assert.equal(dpsText(1.5e6), "1.500M");
    assert.equal(dpsText(2500), "2.500K");
    assert.equal(dpsText(812), "812");
    assert.equal(dpsText(0), "0");
});

test("unknown routes are 404", async () => {
    assert.equal((await get("/nope")).status, 404);
});
