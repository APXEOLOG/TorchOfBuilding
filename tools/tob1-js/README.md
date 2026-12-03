# @tlidpscalc/tob1

Read and write **TOB1 share codes**, the build codes for Torchlight: Infinite that
[TorchOfBuilding](https://github.com/tlidpscalc/TorchOfBuilding), TLI Companion's build planner and tli-dps-calc
use to move builds between them.

```
TOB1:AAAADHjaq1bKS8xNVbJSqlCqBQAZxQPU   →   {"name":"x"}
```

- `decode` / `encode`, as strict as TorchOfBuilding's next version by default, or as permissive as 0.10.0 on
  request, and safe against hostile codes either way. Never throws.
- Divinity slate placement: board cells from `shape` / `cell` / `rotation` / `flip`, Nether King slates, and
  slates read from the game log.
- TypeScript types for the build JSON.
- A [conformance test set](conformance/) in plain JSON that any TOB1 implementation, in any language, can run.

Works in Node 18+ and in browsers. ESM and CommonJS, with type definitions. One small dependency:
[fflate](https://github.com/101arrowz/fflate).

The format is defined by TorchOfBuilding's own documents, written by its developer: `share-code-format.md` (the
bytes), `build-format.md` (the build JSON) and `slate-placement.md` (the slate board). This library is an
independent JavaScript implementation written from those documents: it shares no code with the C++ app.

## Status

This folder, `tools/tob1-js`, sits in TorchOfBuilding's repository but is separate from the app: the C++ build
does not use it, and it has its own `package.json` and tests. Version 0.2.0, published on npm as
`@tlidpscalc/tob1` once released. Until then, build it here (`npm install && npm run build`) and depend on the
folder (`"@tlidpscalc/tob1": "file:path/to/tools/tob1-js"`), or copy the conformance files you need.

Once published:

```sh
npm install @tlidpscalc/tob1
```

## Usage

```ts
import { decode, encode } from "@tlidpscalc/tob1";

const result = decode(pastedText);
if (result.ok) {
  console.log(result.build.character_level, result.build.skills?.main);
} else {
  console.log("Not a build code:", result.error); // "not-tob1", "bad-base64", "too-large", ...
}

const code = encode({ schema: 1, skills: {}, items: [], config: { flags: [], vars: {} } });
```

CommonJS works the same way:

```js
const { decode, encode } = require("@tlidpscalc/tob1");
```

In the browser, through any bundler (Vite, webpack, esbuild...), or straight from a CDN:

```html
<script type="module">
  import { decode } from "https://esm.sh/@tlidpscalc/tob1";
  console.log(decode(document.querySelector("textarea").value));
</script>
```

Everything is synchronous. Decoding a real build (about 10,000 characters) takes a few milliseconds.

## API

### Share codes

#### `decode(code, options?)`

Returns `{ ok: true, build, declaredLength, jsonBytes }` or `{ ok: false, error }`. It never throws, whatever
`code` is.

It reads in one of two modes, chosen with `compat`:

| | Strict (default) | `{ compat: "0.10.0" }` |
|---|---|---|
| Matches | TorchOfBuilding after 0.10.0 | TorchOfBuilding 0.10.0 (Qt `qUncompress`) |
| Declared length | must equal the JSON's length, not be 0, and be at most 16 MiB | only a size hint, whatever its value (`declaredLength` and `jsonBytes` tell you both) |
| Code length | at most `MAX_CODE_CHARS` (262,144 characters, tag included, whitespace removed), checked before decoding | no limit |
| Build field | the object needs at least one of `BUILD_FIELDS` | not checked |

Both modes:

- drop whitespace anywhere (codes pasted from chat are often wrapped);
- read URL-safe base64 only (`-` and `_`); `=` padding is accepted, `+` and `/` are refused as in Qt's URL-safe
  mode;
- ignore bytes after the end of the zlib stream;
- check the Adler-32 checksum;
- drop a dangling last base64 character (a 4n+1 length), as Qt does;
- cap the inflated JSON at 16 MiB (zlib bombs stop there).

What it refuses (`error`):

| `error` | When |
|---|---|
| `not-tob1` | no `TOB1:` tag (it is case-sensitive), or not a string |
| `too-long` | strict: the code is over `MAX_CODE_CHARS` |
| `bad-base64` | characters outside URL-safe base64 |
| `too-short` | fewer than 5 bytes after decoding base64 |
| `too-large` | the JSON inflates past 16 MiB, or (strict) the declared length is over it |
| `bad-length` | strict: the declared length is 0 or differs from the JSON's length |
| `bad-zlib` | not a complete zlib stream, or a wrong Adler-32 checksum |
| `bad-json` | not UTF-8 JSON |
| `not-object` | JSON, but an array, string, number or `null` |
| `not-a-build` | an object with none of the build fields (strict, or `requireBuildField: true`) |

Options:

- `compat`: `"strict"` (default) or `"0.10.0"`, as above.
- `requireBuildField`: refuse an object that has none of `BUILD_FIELDS` (`skills`, `items`, `config`, ...).
  Default `true` in strict mode and `false` in `"0.10.0"` mode; set it to override either. The spec's own
  `{"name":"x"}` example needs `requireBuildField: false` in strict mode.
- `maxBytes` (default and maximum `MAX_JSON_BYTES`, 16 MiB): a smaller size limit.

`decode<T>()` takes a type parameter if you want something other than `Build` for `build`.

#### `encode(build)`

Returns a code: the compact JSON, zlib level 9, a 4-byte big-endian length, base64url without padding. A build
whose code is over `MAX_CODE_CHARS` is still encoded, but strict readers refuse it. Throws a
`TypeError` if `build` is not a plain object, and whatever `JSON.stringify` throws (cycles, BigInt).

**Do not compare codes as strings.** Two correct encoders can write different bytes for the same build (zlib
implementations differ even at the same level). Decode both and compare the objects.

#### Helpers

- `isShareCode(text)`: does it start with the tag (whitespace ignored)? It does not decode.
- `hasBuildField(value)`: is it an object with at least one of `BUILD_FIELDS`?
- `TAG`, `MAX_JSON_BYTES`, `MAX_CODE_CHARS`, `BUILD_FIELDS`.

### Divinity slates

Cells are `[column, row]`, 0-based, column 0 on the left and row 0 at the top, as in the build JSON. The board
is 6 × 6 with rows of 2, 4, 6, 6, 4, 2 usable cells, centred.

```ts
import { shapeCells, onBoard, slateCells, fromGameLog, netherKingCells, netherKingRotation } from "@tlidpscalc/tob1";

shapeCells("L", 1, [2, 1], false); // [[4,1], [3,1], [2,1], [2,2]]  (order not significant)
onBoard(0, 0);                     // false: row 0 has only columns 2-3
slateCells(build.slates[0]);       // cells of a slate from the JSON, undefined if not placed

fromGameLog(34, 1030, 1);          // { shape: "L", rotation: 2, flip: true, cell: [2, 3] }

const rotation = netherKingRotation("Judgment", [4, 4]); // 3: the Source sits on the turn-3 anchor
netherKingCells("Judgment", [4, 4], rotation, 3);        // [[4,4], [1,4], [1,1]]
```

| Function | What it does |
|---|---|
| `shapeCells(shape, rotation, cell, flip?)` | The cells of a shape. `cell` is the top-left of the bounding box after `flip` (mirror, first) and `rotation` (quarter turns clockwise). `undefined` for an unknown shape. |
| `onBoard(column, row)` | Is it a usable board cell? |
| `placementOf(shape, cells)` | TorchOfBuilding's `{shape, rotation, flip, cell}` that covers exactly `cells`, in its search order (rotation 0-3, flip false then true). |
| `slateCells(slate)` | The cells of a slate object from the build JSON, Nether King included. Reads it as TorchOfBuilding does: a Space Rift is always at rotation 0, and `shape: "Z"` is `S` with `flip` toggled. |
| `netherKingCells(divinity, source, rotation?, brands?)` | Source plus one Offspring per Brand after the first. |
| `netherKingRotation(divinity, source, current?)` | The turn of the anchor the Source sits on, else `current`. Always 0 for Contamination. |
| `netherKingAnchors(divinity)` | The 4 anchor cells, turns 0 to 3. |
| `gameIndexCell(index)` | The game log's `Index` as a cell (11 is `[0, 0]`). |
| `gameCells(index, shapeId, direction)` | The cells of a slate from the game log. |
| `fromGameLog(index, shapeId, direction)` | Its placement in the build JSON. |

Tables: `SHAPES`, `SHAPE_NAMES`, `GOD_SHAPES`, `NETHER_KING`, `NETHER_KING_BASE_IDS` (game BaseId → divinity),
`GAME_SHAPES`.

This library does not decide whether a slate *counts* (overlaps, per-kind caps on the board): that is the
planner's game logic.

### Types

`Build` and its parts (`Skills`, `Skill`, `Support`, `Item`, `Craft`, `TalentPage`, `Prism`, `Pactspirit`,
`Slate`, `HeroMemory`, `Follower`, `Config`, `Loadouts`...) follow `build-format.md`. Every field is optional and
every object accepts unknown keys, because readers should ignore fields they do not know and writers should keep
them.

## Conformance tests

[`conformance/share-codes.json`](conformance/share-codes.json) and
[`conformance/slates.json`](conformance/slates.json) are plain JSON, for any language. See
[conformance/README.md](conformance/README.md). For Python, `python conformance/run.py module:decode` runs the
share-code cases against your own decoder in either mode (`--mode strict` or `--mode 0.10.0`); with no decoder
it checks its own small one, on stock zlib, which passes all of them in both modes. The files are also exported from the package:

```js
import cases from "@tlidpscalc/tob1/conformance/share-codes.json" with { type: "json" };
```

## What this library does not do

- **Map a build to your planner's model.** It gives you the JSON object; turning `items`, `talents`, `slates`,
  etc. into your own data (and back) is your planner's work, as is knowing skill, item or talent names.
- **Validate the build.** It checks that the code holds a JSON object, not that the fields make sense. The
  types describe the format; nothing checks them at run time.
- **Compute anything** (damage, defences, which slates count).
- **Canonicalise codes.** The same build can have several valid codes.

## Development

```sh
cd tools/tob1-js
npm install
npm test            # builds, then runs the tests against dist/
npm run typecheck
npm run conformance # rewrites conformance/*.json (codes packed with Node's zlib, not this library)
```

TorchOfBuilding's two-loadout test build is not shipped here. To run the tests on it, put `two_loadouts.json` and
`two_loadouts.tob1.txt` in a folder and set `TOB1_FIXTURE_DIR` to it.

## License

This folder is MIT, © Snoopiisz (see `LICENSE` here); the rest of the repository keeps its own GPL-3.0 licence.
TOB1 and the build format are TorchOfBuilding's; this is an independent implementation of their description.
