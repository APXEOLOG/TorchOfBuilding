// Writes conformance/share-codes.json and conformance/slates.json.
// Share codes are packed here with Node's own zlib, not with this library, so the set does not test the library
// against itself. Slate cases come from TorchOfBuilding's slate-placement.md; the "derived" ones are checked
// against the reference rules written out again below, independently of src/slates.ts.
import { writeFileSync } from "node:fs";
import { deflateRawSync, deflateSync } from "node:zlib";

const TAG = "TOB1:";
const pack = (declared, body) => {
  const b = Buffer.alloc(4 + body.length);
  b.writeUInt32BE(declared >>> 0, 0);
  body.copy(b, 4);
  return TAG + b.toString("base64url");
};
const json = (v) => Buffer.from(JSON.stringify(v), "utf8");
const z9 = (buf) => deflateSync(buf, { level: 9 });
const code = (v) => {
  const j = json(v);
  return pack(j.length, z9(j));
};

const MINIMAL = {
  schema: 1,
  character_level: 90,
  skills: {
    main: "Chain Lightning",
    active: [
      { name: "Chain Lightning", level: 20, supports: [{ name: "Added Lightning Damage" }, null, null, null, null] },
      null,
      null,
      null,
      null,
    ],
    passive: [null, null, null, null],
  },
  items: [{ id: 1, slot: "Main Hand", name: "Withervine Wand", lines: ["+60% Lightning Damage", "+20% Cast Speed"] }],
  talents: [{ board: "Goddess_of_Knowledge", core: [], nodes: [[0, 2, 3]], slot: "main" }],
  config: { enemy: { resistance: 30, armor_physical: 50, armor_non_physical: 30 }, flags: [], vars: {} },
  extra_lines: ["+10% Critical Strike Damage"],
};
const EMPTY = { skills: {}, items: [], config: {} };
const UNICODE = {
  hero: "Scent Weaver|Sage",
  _comment: "Frostfire — 冰火 — Ледяной огонь — 🔥",
  extra_lines: ["+12% 火焰伤害"],
  tlicompanion: { note: "a tool's own key, kept by every reader" },
};

// `strict` and `v0100` are "accept" or the error this library gives.
const result = (r) => (r === "accept" ? { expect: "accept" } : { expect: "reject", error: r });
const kase = (id, description, c, build, strict, v0100 = strict, extra = {}) => ({
  id,
  description,
  code: c,
  ...(build !== undefined ? { build } : {}),
  strict: result(strict),
  "0.10.0": result(v0100),
  ...extra,
});
const accept = (id, description, c, build, extra) => kase(id, description, c, build, "accept", "accept", extra);
const reject = (id, description, c, error) => kase(id, description, c, undefined, error, error);

const minJ = json(MINIMAL);
const minZ = z9(minJ);
const emptyJ = json(EMPTY);
const emptyZ = z9(emptyJ);
const badAdler = Buffer.from(emptyZ);
badAdler[badAdler.length - 1] ^= 0xff;
// The tail after a bad checksum is the right checksum: a reader that reads the Adler-32 from the end of the input
// instead of the end of the stream would accept it.
const badAdlerTail = Buffer.concat([badAdler, emptyZ.subarray(emptyZ.length - 4)]);
// A real build whose base64 is a whole number of 4-character groups, so one more character dangles.
let DANGLING;
for (let k = 0; !DANGLING; k++) {
  const b = { ...MINIMAL, _comment: "x".repeat(k) };
  if (code(b).slice(TAG.length).length % 4 === 0) DANGLING = b;
}
const BOMB = 16 * 1024 * 1024 + 1;
const bombZ = z9(Buffer.alloc(BOMB, 0x20)); // 16 MiB + 1 spaces: valid JSON whitespace, but over the limit

const minCode = code(MINIMAL);
const wrapped = `  ${minCode.slice(0, 3)}\n${minCode.slice(3, 40)}\r\n\t${minCode.slice(40, 90)} ${minCode.slice(90)}\n`;
const b64 = minCode.slice(TAG.length);
const std = b64.replace(/-/g, "+").replace(/_/g, "/");
if (std === b64) throw new Error("the minimal build's code has no - or _: pick another build for standard-alphabet");

// A valid build whose code is over 256K characters: hardly compressible text from a fixed pseudo-random sequence.
let seed = 12345;
const noise = Buffer.alloc(200_000);
for (let i = 0; i < noise.length; i++) noise[i] = (seed = (Math.imul(seed, 1103515245) + 12345) >>> 0) >>> 24;
const LONG = { skills: {}, items: [], config: {}, _comment: noise.toString("base64") };
const longCode = code(LONG);
const MAX_CODE_CHARS = 256 * 1024;
if (longCode.length <= MAX_CODE_CHARS) throw new Error(`long code is only ${longCode.length} characters`);

const shareCodes = {
  format: "tob1-conformance/share-codes",
  version: 2,
  about: [
    "Each case is a code and, for each reading mode, what a reader should do with it: 'accept' (it decodes to `build`) or 'reject'.",
    "`strict` is TorchOfBuilding after 0.10.0: the declared length equals the JSON's length, is not 0 and is at most 16 MiB, the code is at most 262,144 characters (tag included, whitespace removed), the JSON is at most 16 MiB, and the object has at least one of `buildFields`.",
    "`0.10.0` is TorchOfBuilding 0.10.0 (Qt qUncompress): the declared length is only a size hint whatever its value, no code length limit, no build-field check.",
    "In both modes: whitespace is dropped, only the URL-safe base64 alphabet is read ('=' padding is accepted, a dangling last character is dropped as Qt does), bytes after the zlib stream are ignored, and the Adler-32 is checked.",
    "Compare decoded objects (deep equality), never code strings: two correct zlib level 9 encoders can write different bytes.",
    "`error` is the reason this library gives; other tools only need to reject.",
  ],
  buildFields: [
    "skills", "items", "inventory", "equipped", "traits", "hero", "talents", "pactspirits", "slates",
    "hero_memories", "config", "character_level", "follower", "loadouts",
  ],
  cases: [
    kase("spec-example", "The example code from share-code-format.md. It has no build field: strict readers refuse it unless that check is off.", "TOB1:AAAADHjaq1bKS8xNVbJSqlCqBQAZxQPU", { name: "x" }, "not-a-build", "accept", { withoutBuildFieldCheck: "accept" }),
    accept("minimal-build", "The minimal build of build-format.md §15.", minCode, MINIMAL),
    accept("empty-build", "A new, empty build: skills, items and config.", code(EMPTY), EMPTY),
    accept("unicode", "Non-ASCII text and a tool's own top-level key, which readers keep.", code(UNICODE), UNICODE),
    accept("whitespace", "The minimal build wrapped across lines with spaces, tabs and CRLF.", wrapped, MINIMAL),
    accept("padding", "Base64 with '=' padding.", TAG + b64 + "=".repeat((4 - (b64.length % 4)) % 4), MINIMAL),
    accept("trailing-bytes", "Bytes after the end of the zlib stream.", pack(minJ.length, Buffer.concat([minZ, Buffer.from("trailing garbage")])), MINIMAL),
    accept("level-1", "A stream compressed at level 1: any valid zlib stream decodes.", pack(minJ.length, deflateSync(minJ, { level: 1 })), MINIMAL),
    kase("length-too-small", "The declared length is 1; the JSON is longer.", pack(1, minZ), MINIMAL, "bad-length", "accept"),
    kase("length-too-large", "The declared length is 1,000,000; the JSON is shorter.", pack(1_000_000, minZ), MINIMAL, "bad-length", "accept"),
    kase("length-zero", "The declared length is 0. The 0.10.0 result is this library's reading of a size hint, not checked in TorchOfBuilding 0.10.0.", pack(0, minZ), MINIMAL, "bad-length", "accept"),
    kase("trailing-and-wrong-length", "Trailing bytes and a wrong declared length together.", pack(7, Buffer.concat([emptyZ, Buffer.from([0, 0, 0, 0, 0xff])])), EMPTY, "bad-length", "accept"),
    kase("too-long", `A valid build whose code is ${longCode.length} characters, over the strict limit of 262,144.`, longCode, LONG, "too-long", "accept"),

    reject("standard-alphabet", "Base64 with '+' and '/' in place of '-' and '_': Qt's URL-safe mode refuses them.", TAG + std, "bad-base64"),
    reject("empty", "An empty string.", "", "not-tob1"),
    reject("no-tag", "Base64 without the tag.", b64, "not-tob1"),
    reject("wrong-tag", "A different version tag.", "TOB2:AAAADHjaq1bKS8xNVbJSqlCqBQAZxQPU", "not-tob1"),
    reject("lowercase-tag", "The tag is case-sensitive.", "tob1:AAAADHjaq1bKS8xNVbJSqlCqBQAZxQPU", "not-tob1"),
    reject("bad-base64-chars", "Characters outside base64.", "TOB1:AAAA*DHjaq1bK$SlCqBQAZxQPU", "bad-base64"),
    kase("bad-base64-length", "4n+1 characters, which no encoder writes. Qt drops the dangling last character, leaving the spec example, which has no build field.", "TOB1:AAAADHjaq1bKS8xNVbJSqlCqBQAZxQPUA", { name: "x" }, "not-a-build", "accept"),
    accept("bad-base64-length-build", "4n+1 characters around a real build: the dangling last character is dropped and the build opens in both modes (a strict reader still accepts a recognisable build after the trim).", code(DANGLING) + "A", DANGLING),
    reject("tag-only", "The tag with nothing after it.", "TOB1:", "too-short"),
    reject("too-short", "Three bytes: no room for the length and a stream.", "TOB1:AAAA", "too-short"),
    kase("declared-too-large", "A declared length of 4 GiB − 1, over the 16 MiB limit: strict readers refuse it before inflating; 0.10.0 takes it as a hint and opens the small JSON.", pack(0xffffffff, emptyZ), EMPTY, "too-large", "accept"),
    reject("zlib-bomb", "About 16 KB that inflate to 16 MiB + 1 bytes, with a small declared length. A reader must stop inflating at its limit.", pack(100, bombZ), "too-large"),
    reject("not-zlib", "Random bytes in place of the stream.", pack(10, Buffer.from("this is not a zlib stream")), "bad-zlib"),
    reject("raw-deflate", "Deflate data without the zlib header and checksum.", pack(emptyJ.length, deflateRawSync(emptyJ)), "bad-zlib"),
    reject("truncated", "The stream cut in half.", pack(minJ.length, minZ.subarray(0, minZ.length >> 1)), "bad-zlib"),
    reject("bad-checksum", "A wrong Adler-32 checksum.", pack(emptyJ.length, badAdler), "bad-zlib"),
    reject("bad-checksum-trailing", "A wrong Adler-32 followed by trailing bytes that end with the right one: the checksum is read where the stream ends, so the tail cannot stand in for it.", pack(emptyJ.length, badAdlerTail), "bad-zlib"),
    reject("bad-json", "Not JSON.", pack(6, z9(Buffer.from("{name:"))), "bad-json"),
    reject("bad-utf8", "Bytes that are not UTF-8.", pack(4, z9(Buffer.from([0x22, 0xff, 0xfe, 0x22]))), "bad-json"),
    reject("json-array", "A JSON array.", code([EMPTY]), "not-object"),
    reject("json-string", "A JSON string.", code("skills"), "not-object"),
    reject("json-number", "A JSON number.", code(42), "not-object"),
    reject("json-null", "JSON null.", code(null), "not-object"),
  ],
};

// ---------------- Slates ----------------

const SHAPES = {
  L: [[0, 0], [0, 1], [0, 2], [1, 2]],
  T: [[0, 0], [1, 0], [2, 0], [1, 1]],
  Box: [[0, 0], [1, 0], [0, 1], [1, 1]],
  S: [[1, 0], [2, 0], [0, 1], [1, 1]],
  "1x1": [[0, 0]],
  "Fallen Starlight": [[0, 0], [0, 1]],
  "A Corner of Divinity": [[0, 0], [0, 1], [1, 1]],
  "Space Rift": [[0, 0], [0, 1], [0, 2], [0, 3], [0, 4], [0, 5]],
  "Pedigree of Gods": [[0, 0], [1, 0], [0, 1], [1, 1], [2, 1], [1, 2], [2, 2]],
  "Residence of Stars": [[2, 0], [0, 1], [1, 1], [2, 1], [1, 2], [2, 2], [3, 2], [1, 3]],
};
const shapeCells = (shape, rotation, cell, flip) => {
  let pts = SHAPES[shape].map(([c, r]) => [flip ? -c : c, r]);
  for (let i = 0; i < rotation % 4; i++) pts = pts.map(([c, r]) => [-r, c]);
  const c0 = Math.min(...pts.map((p) => p[0]));
  const r0 = Math.min(...pts.map((p) => p[1]));
  return pts.map(([c, r]) => [c - c0 + cell[0], r - r0 + cell[1]]);
};
const sortCells = (cells) => [...cells].sort((a, b) => a[1] - b[1] || a[0] - b[0]);
const onBoard = (c, r) => {
  if (r < 0 || r > 5 || c < 0 || c > 5) return false;
  const inset = r === 0 || r === 5 ? 2 : r === 1 || r === 4 ? 1 : 0;
  return c >= inset && c <= 5 - inset;
};
const GAME = {
  101: [[0, 0], [-1, 0], [-1, -1], [0, 1]], 102: [[0, 0], [0, 1], [1, 0], [1, -1]],
  103: [[0, 0], [1, 0], [2, 0], [0, -1]], 104: [[0, 0], [-1, 0], [-2, 0], [0, -1]],
  105: [[0, 0], [1, 0], [0, 1], [1, 1]], 106: [[0, 0], [-1, 0], [1, 0], [0, 1]],
  201: [[0, 0]], 202: [[0, 0], [0, -1]], 203: [[0, 0], [1, 0], [0, -1]],
  208: [[0, -3], [0, -2], [0, -1], [0, 0], [0, 1], [0, 2]],
  2100: [[1, -2], [1, -1], [0, -1], [-1, -1], [2, 0], [1, 0], [0, 0], [0, 1]],
  2101: [[-1, -2], [-1, -1], [0, -1], [1, -1], [-2, 0], [-1, 0], [0, 0], [0, 1]],
  209: [[-1, -1], [-1, 0], [0, -1], [0, 0], [0, 1], [1, 0], [1, 1]],
};
const CANDIDATES = { 201: ["1x1"], 202: ["Fallen Starlight"], 203: ["A Corner of Divinity"], 208: ["Space Rift"], 2100: ["Residence of Stars"], 2101: ["Residence of Stars"], 209: ["Pedigree of Gods"] };
const SHAPE_IDS = { 101: 1010, 102: 1020, 103: 1030, 104: 1040, 105: 1050, 106: 1060, 201: 2010, 202: 2020, 203: 2030, 208: 2080, 209: 2090, 2100: 2100, 2101: 2101 };
const gameCells = (index, key, direction) => {
  const col = Math.floor(index / 10) - 1;
  const row = (index % 10) - 1;
  return GAME[key].map(([x, y]) => {
    for (let i = 0; i < direction % 4; i++) [x, y] = [-y, x];
    return [col + x, row + y];
  });
};
const same = (a, b) => JSON.stringify(sortCells(a)) === JSON.stringify(sortCells(b));
const fromGame = (index, key, direction) => {
  const cells = gameCells(index, key, direction);
  const corner = [Math.min(...cells.map((c) => c[0])), Math.min(...cells.map((c) => c[1]))];
  for (const shape of CANDIDATES[key] ?? ["L", "T", "Box", "S"])
    for (let rotation = 0; rotation < 4; rotation++)
      for (const flip of [false, true])
        if (same(shapeCells(shape, rotation, corner, flip), cells)) return { cells: sortCells(cells), placement: { shape, rotation, flip, cell: corner } };
  return undefined;
};

const derivedGame = [];
for (const key of Object.keys(GAME).map(Number))
  for (let direction = 0; direction < 4; direction++)
    for (let c = 0; c < 6; c++)
      for (let r = 0; r < 6; r++) {
        const index = (c + 1) * 10 + (r + 1);
        const found = fromGame(index, key, direction);
        // Keep, for each shape and direction, the first placement (by column, then row) that lies wholly on the board.
        if (found && found.cells.every(([a, b]) => onBoard(a, b)) && !derivedGame.some((d) => d.key === key && d.direction === direction)) {
          derivedGame.push({ key, direction, index, ...found });
        }
      }

const usable = [];
for (let r = 0; r < 6; r++) for (let c = 0; c < 6; c++) if (onBoard(c, r)) usable.push([c, r]);

const slates = {
  format: "tob1-conformance/slates",
  version: 2,
  about: [
    "Cells are [column, row], 0-based, column 0 on the left and row 0 at the top. Compare cell lists as sets.",
    "Cases with source 'spec' are the examples of TorchOfBuilding's slate-placement.md; 'derived' cases follow its rules and were not checked in TorchOfBuilding itself.",
  ],
  board: { columns: 6, rows: 6, usableCells: usable },
  shapes: SHAPES,
  shapeCells: [
    { shape: "L", rotation: 0, cell: [2, 1], flip: false, cells: [[2, 1], [2, 2], [2, 3], [3, 3]], source: "spec" },
    { shape: "L", rotation: 1, cell: [2, 1], flip: false, cells: [[2, 1], [3, 1], [4, 1], [2, 2]], source: "spec" },
    { shape: "L", rotation: 0, cell: [2, 1], flip: true, cells: [[3, 1], [3, 2], [2, 3], [3, 3]], source: "spec" },
    { shape: "L", rotation: 1, cell: [2, 1], flip: true, cells: [[2, 1], [2, 2], [3, 2], [4, 2]], source: "spec" },
    { shape: "S", rotation: 0, cell: [1, 2], flip: true, cells: [[1, 2], [2, 2], [2, 3], [3, 3]], source: "spec" },
    { shape: "T", rotation: 2, cell: [2, 3], flip: false, cells: [[3, 3], [2, 4], [3, 4], [4, 4]], source: "spec" },
  ],
  netherKing: {
    anchors: { Judgment: [[1, 4], [1, 1], [4, 1], [4, 4]], Banishment: [[3, 5], [0, 3], [2, 0], [5, 2]], Contamination: [] },
    cases: [
      { divinity: "Judgment", source: [4, 4], rotation: 3, brands: 3, cells: [[4, 4], [1, 4], [1, 1]], from: "spec" },
      { divinity: "Judgment", source: [1, 4], rotation: 0, brands: 3, cells: [[1, 4], [1, 1], [4, 1]], from: "derived" },
      { divinity: "Judgment", source: [1, 4], rotation: 0, brands: 1, cells: [[1, 4]], from: "derived" },
      { divinity: "Banishment", source: [3, 5], rotation: 0, brands: 3, cells: [[3, 5], [4, 4], [5, 3]], from: "derived" },
      { divinity: "Banishment", source: [3, 5], rotation: 0, brands: 2, cells: [[3, 5], [4, 4]], from: "derived" },
      { divinity: "Contamination", source: [2, 2], rotation: 0, brands: 3, cells: [[2, 2], [2, 3], [2, 1]], from: "derived" },
    ],
    rotation: [
      { divinity: "Judgment", source: [4, 4], current: 0, rotation: 3, from: "spec" },
      { divinity: "Judgment", source: [2, 2], current: 2, rotation: 2, from: "spec", note: "not on an anchor: keeps its last turn" },
      { divinity: "Banishment", source: [0, 3], current: 0, rotation: 1, from: "derived" },
      { divinity: "Contamination", source: [3, 3], current: 2, rotation: 0, from: "spec", note: "Contamination never turns" },
    ],
    baseIds: { 394004: "Judgment", 394005: "Contamination", 394006: "Banishment" },
  },
  slateCells: [
    { slate: { kind: "legendary", shape: "Space Rift", rotation: 1, cell: [2, 0] }, cells: shapeCells("Space Rift", 0, [2, 0], false), note: "a Space Rift is read at rotation 0 whatever is stored" },
    { slate: { kind: "legendary", shape: "Space Rift", rotation: 3, flip: false, cell: [3, 0] }, cells: shapeCells("Space Rift", 0, [3, 0], false), note: "a Space Rift is read at rotation 0 whatever is stored" },
    { slate: { kind: "god", shape: "Z", rotation: 0, flip: false, cell: [1, 2] }, cells: shapeCells("S", 0, [1, 2], true), note: "Z is S with flip toggled" },
    { slate: { kind: "god", shape: "Z", rotation: 0, flip: true, cell: [1, 2] }, cells: shapeCells("S", 0, [1, 2], false), note: "Z is S with flip toggled" },
    { slate: { kind: "god", shape: "Z", rotation: 1, flip: false, cell: [2, 1] }, cells: shapeCells("S", 1, [2, 1], true), note: "Z is S with flip toggled" },
    { slate: { kind: "god", shape: "L", rotation: 1, flip: true, cell: [2, 1] }, cells: [[2, 1], [2, 2], [3, 2], [4, 2]], note: "spec example, through slateCells" },
  ],
  gameLog: [
    {
      index: 34, shapeId: 1030, direction: 1,
      cells: [[2, 3], [3, 3], [2, 4], [2, 5]],
      placement: { shape: "L", rotation: 2, flip: true, cell: [2, 3] },
      source: "spec",
    },
    ...derivedGame.map((d) => ({ index: d.index, shapeId: SHAPE_IDS[d.key], direction: d.direction, cells: d.cells, placement: d.placement, source: "derived" })),
  ],
};

// The spec's example must hold under these rules, or the generator itself is wrong.
const spec = slates.gameLog[0];
const check = fromGame(spec.index, 103, spec.direction);
if (!check || JSON.stringify(check.placement) !== JSON.stringify(spec.placement)) throw new Error("generator disagrees with the spec example");
if (JSON.stringify(sortCells(slates.slateCells[2].cells)) !== JSON.stringify(sortCells([[1, 2], [2, 2], [2, 3], [3, 3]]))) throw new Error("Z");
for (const s of slates.shapeCells) if (!same(shapeCells(s.shape, s.rotation, s.cell, s.flip), s.cells)) throw new Error(`shapeCells ${JSON.stringify(s)}`);
if (usable.length !== 24) throw new Error("board");

const out = new URL("../conformance/", import.meta.url);
writeFileSync(new URL("share-codes.json", out), `${JSON.stringify(shareCodes, null, 1)}\n`);
writeFileSync(new URL("slates.json", out), `${JSON.stringify(slates, null, 1)}\n`);
console.log(`share-codes.json: ${shareCodes.cases.length} cases; slates.json: ${slates.gameLog.length} game-log cases`);
