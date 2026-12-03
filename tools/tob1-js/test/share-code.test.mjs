// Runs against the built package (dist/), as users get it. `npm test` builds first.
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { createRequire } from "node:module";
import { describe, it } from "node:test";
import { BUILD_FIELDS, MAX_CODE_CHARS, MAX_JSON_BYTES, decode, encode, hasBuildField, isShareCode } from "../dist/index.js";

const conformance = JSON.parse(readFileSync(new URL("../conformance/share-codes.json", import.meta.url), "utf8"));

const rawBytes = (code) => {
  const b64 = code.slice(5).replace(/-/g, "+").replace(/_/g, "/");
  return Uint8Array.from(atob(b64 + "=".repeat((4 - (b64.length % 4)) % 4)), (c) => c.charCodeAt(0));
};

const MODES = { strict: {}, "0.10.0": { compat: "0.10.0" } };

describe("conformance: share codes", () => {
  for (const [mode, options] of Object.entries(MODES))
    for (const c of conformance.cases) {
      const want = c[mode];
      it(`${mode}: ${want.expect}s ${c.id}: ${c.description}`, () => {
        const r = decode(c.code, options);
        if (want.expect === "accept") {
          assert.equal(r.ok, true, r.ok ? "" : r.error);
          assert.deepEqual(r.build, c.build);
        } else {
          assert.deepEqual(r, { ok: false, error: want.error });
        }
      });
    }

  it("accepts the spec example in strict mode with the build-field check off", () => {
    for (const c of conformance.cases.filter((x) => x.withoutBuildFieldCheck))
      assert.equal(decode(c.code, { requireBuildField: false }).ok, c.withoutBuildFieldCheck === "accept", c.id);
  });

  it("applies requireBuildField in 0.10.0 mode when asked", () => {
    const spec = conformance.cases.find((x) => x.id === "spec-example");
    assert.deepEqual(decode(spec.code, { compat: "0.10.0", requireBuildField: true }), { ok: false, error: "not-a-build" });
  });

  it("lists the same build fields as the library", () => {
    assert.deepEqual(conformance.buildFields, [...BUILD_FIELDS]);
  });

  // Compare decoded objects, never codes: another encoder may write other bytes for the same build.
  it("re-encodes every accepted build to a code that decodes to the same object", () => {
    for (const c of conformance.cases.filter((x) => x.build !== undefined)) {
      const r = decode(encode(c.build), { compat: "0.10.0" });
      assert.equal(r.ok, true, c.id);
      assert.deepEqual(r.build, c.build, c.id);
    }
  });
});

describe("encode", () => {
  it("writes the tag, a big-endian length and a zlib level 9 stream, base64url without padding", () => {
    const build = { name: "é", n: [1, 2] };
    const code = encode(build);
    assert.ok(code.startsWith("TOB1:"));
    assert.doesNotMatch(code.slice(5), /[^A-Za-z0-9_-]/);
    const raw = rawBytes(code);
    assert.equal(new DataView(raw.buffer).getUint32(0, false), new TextEncoder().encode(JSON.stringify(build)).length);
    assert.deepEqual([raw[4], raw[5]], [0x78, 0xda]);
  });

  it("round-trips long builds and unicode", () => {
    const build = {
      skills: {},
      lines: Array.from({ length: 5000 }, (_, i) => `+${i}% Spell Damage 冰 🔥`),
      nested: { a: null, b: [true, false], c: 1.5 },
    };
    const r = decode(encode(build));
    assert.equal(r.ok, true);
    assert.deepEqual(r.build, build);
    assert.equal(r.declaredLength, r.jsonBytes);
  });

  it("refuses what is not a JSON object", () => {
    for (const bad of [null, [], "x", 1]) assert.throws(() => encode(bad), TypeError);
  });
});

describe("decode", () => {
  it("never throws, whatever it is given", () => {
    const inputs = [undefined, null, 42, {}, [], "TOB1:", "TOB1:====", "TOB1:\u0000\u0001", "TOB1:" + "A".repeat(10_000)];
    let seed = 1;
    const rand = () => (seed = (seed * 1103515245 + 12345) & 0x7fffffff) / 0x7fffffff;
    const alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    for (let i = 0; i < 500; i++) {
      let s = "TOB1:";
      const n = Math.floor(rand() * 80);
      for (let k = 0; k < n; k++) s += alphabet[Math.floor(rand() * 64)];
      inputs.push(s);
    }
    // Valid codes with one character changed.
    const good = encode({ skills: {}, items: [{ id: 1, slot: "Belt", name: "x", lines: ["+1 Strength"] }] });
    for (let i = 5; i < good.length; i++) inputs.push(good.slice(0, i) + (good[i] === "A" ? "B" : "A") + good.slice(i + 1));
    for (const input of inputs) {
      const r = decode(input);
      assert.equal(typeof r.ok, "boolean");
      if (!r.ok) assert.equal(typeof r.error, "string");
      else assert.equal(typeof r.build, "object");
    }
  });

  it("honours a smaller maxBytes, never a larger one", () => {
    const code = encode({ skills: {}, pad: "x".repeat(2000) });
    assert.equal(decode(code).ok, true);
    assert.deepEqual(decode(code, { maxBytes: 1000 }), { ok: false, error: "too-large" });
    assert.equal(decode(code, { maxBytes: 5000 }).ok, true);
    const bomb = conformance.cases.find((c) => c.id === "zlib-bomb").code;
    assert.deepEqual(decode(bomb, { maxBytes: MAX_JSON_BYTES * 4 }), { ok: false, error: "too-large" });
  });

  it("refuses a code over MAX_CODE_CHARS before decoding it, in strict mode only", () => {
    const long = `TOB1:${"A".repeat(MAX_CODE_CHARS)}`;
    assert.deepEqual(decode(long), { ok: false, error: "too-long" });
    assert.notEqual(decode(long, { compat: "0.10.0" }).error, "too-long");
    // Whitespace does not count.
    const code = encode({ skills: {} });
    assert.equal(decode(code + " ".repeat(MAX_CODE_CHARS)).ok, true);
  });

  it("stops a zlib bomb quickly", () => {
    const bomb = conformance.cases.find((c) => c.id === "zlib-bomb").code;
    const t = performance.now();
    decode(bomb);
    assert.ok(performance.now() - t < 5000);
  });
});

describe("helpers", () => {
  it("isShareCode looks at the tag only", () => {
    assert.equal(isShareCode("  TOB1:abc"), true);
    assert.equal(isShareCode("TO\nB1:abc"), true);
    assert.equal(isShareCode("tob1:abc"), false);
    assert.equal(isShareCode(undefined), false);
  });

  it("hasBuildField", () => {
    assert.equal(hasBuildField({ skills: {} }), true);
    assert.equal(hasBuildField({ loadouts: null }), true);
    assert.equal(hasBuildField({ name: "x" }), false);
    assert.equal(hasBuildField([{ skills: {} }]), false);
    assert.equal(hasBuildField(null), false);
  });
});

describe("TorchOfBuilding's two-loadout fixture", () => {
  // Not shipped with this package. Set TOB1_FIXTURE_DIR to a folder holding two_loadouts.json and
  // two_loadouts.tob1.txt (sent by TorchOfBuilding's developer) to run it.
  const dir = process.env.TOB1_FIXTURE_DIR;
  let files;
  try {
    if (dir) files = { json: readFileSync(`${dir}/two_loadouts.json`, "utf8"), code: readFileSync(`${dir}/two_loadouts.tob1.txt`, "utf8") };
  } catch {
    files = undefined;
  }
  it("decodes to the saved build and keeps its unknown fields", { skip: files ? false : "TOB1_FIXTURE_DIR not set" }, () => {
    const r = decode(files.code, { requireBuildField: true });
    assert.equal(r.ok, true, r.ok ? "" : r.error);
    assert.deepEqual(r.build, JSON.parse(files.json));
    assert.ok("fixture_unknown" in r.build);
    assert.equal(r.build.loadouts.list.length, 2);
    const again = decode(encode(r.build));
    assert.deepEqual(again.build, r.build);
  });
});

describe("CommonJS build", () => {
  it("exposes the same API through require()", () => {
    const cjs = createRequire(import.meta.url)("../dist/index.cjs");
    assert.deepEqual(cjs.decode("TOB1:AAAADHjaq1bKS8xNVbJSqlCqBQAZxQPU", { requireBuildField: false }).build, { name: "x" });
    assert.equal(typeof cjs.fromGameLog, "function");
  });
});
