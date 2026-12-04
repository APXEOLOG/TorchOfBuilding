# TOB1 conformance set

Test cases for any reader or writer of TOB1 share codes (TorchOfBuilding, TLI Companion, tli-dps-calc, or a new
tool), in plain JSON so any language can run them. Written by `scripts/make-conformance.mjs`: codes are packed
with Node's zlib, not with this library.

## `share-codes.json`

Version 2. `cases[]`: `{ id, description, code, build?, strict, "0.10.0", withoutBuildFieldCheck? }`

Each case gives the expected result for two reading modes:

- **`strict`**: TorchOfBuilding after 0.10.0. The declared length equals the JSON's length, is not 0 and is at most 16 MiB, the code
  is at most 262,144 characters (tag included, whitespace removed), and the object has at least one of
  `buildFields`.
- **`"0.10.0"`**: TorchOfBuilding 0.10.0 (Qt's `qUncompress`). The declared length is only a size hint, there is no
  code length limit and no build-field check.
- **Both:** whitespace dropped; URL-safe base64 only (`=` padding accepted, `+` and `/` refused); bytes after the
  zlib stream ignored; a dangling last base64 character dropped, as Qt does; Adler-32 checked; inflated JSON capped at 16 MiB.

Each mode's result is `{ "expect": "accept" }` (the code must decode to `build`) or
`{ "expect": "reject", "error": "..." }` (it must be refused; `error` is the reason this library gives, your tool
only needs to refuse it without crashing). `withoutBuildFieldCheck: "accept"` marks a case a strict reader accepts
once its build-field check is off (the spec's `{"name":"x"}` example).

**Compare parsed objects with deep equality, never code strings or JSON text:** correct encoders write different
bytes, and key order and whitespace differ.

What the set covers:

| Group | Cases |
|---|---|
| Accepted in both modes | the minimal build of build-format.md §15, an empty build, Unicode and a tool's own key, a wrapped code, `=` padding, trailing bytes, a level 1 stream, a dangling base64 character around a real build |
| Strict refuses, 0.10.0 accepts | the spec's example (no build field), the same with a dangling base64 character, declared length too small / too large / 0 / 4 GiB, trailing bytes with a wrong length, a code over 262,144 characters |
| Refused in both | the standard base64 alphabet, empty, no tag, other tag, lowercase tag, bad base64 characters, tag only, too short, a zlib bomb (16 KB → 16 MiB + 1), not zlib, raw deflate, truncated stream, bad checksum, bad checksum followed by trailing bytes ending in the right one, bad JSON, bad UTF-8, JSON array / string / number / null |

The `length-zero` case's 0.10.0 result is how this library reads a size hint of 0; it was not checked in
TorchOfBuilding 0.10.0 itself.

`run.py` runs these cases against a Python decoder: `python conformance/run.py mymodule:decode --mode strict`
(or `--mode 0.10.0`), where `decode(code)` returns the build as a dict or raises to refuse. Without a decoder it
checks its own small one, on stock zlib.

For writers: encode every accepted `build`, decode the result with your reader (or this library), and compare
objects.

## `slates.json`

Cells are `[column, row]`, 0-based, row 0 at the top. Compare cell lists as sets.

- `board.usableCells`: the 24 usable cells.
- `shapes`: base cells of each shape.
- `shapeCells[]`: `{shape, rotation, cell, flip}` → `cells`.
- `netherKing.anchors`, `netherKing.cases[]` (`divinity, source, rotation, brands` → `cells`),
  `netherKing.rotation[]` (`divinity, source, current` → `rotation`), `netherKing.baseIds`.
- `slateCells[]`: a slate object from the build JSON → `cells`, read as TorchOfBuilding does: a Space Rift is
  always at rotation 0 whatever is stored, and `shape: "Z"` is `S` with `flip` toggled.
- `gameLog[]`: `{index, shapeId, direction}` → `cells` and TorchOfBuilding's `placement`. One placement per game
  shape and direction.

`source: "spec"` cases are the examples of TorchOfBuilding's `slate-placement.md`. `"derived"` cases follow its
rules but were not checked in TorchOfBuilding itself.

## Not included

TorchOfBuilding's two-loadout test build (`two_loadouts.json` and its code) is the best real-world case, but it
is TorchOfBuilding's file and is not redistributed here. Ask its developer for it, or use the copy you were sent.
