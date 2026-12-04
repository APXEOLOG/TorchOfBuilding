# Changelog

## 0.2.2

- Types: `Build.reported` (`Reported`, `ReportedLoadout`, `ReportedSummary`): the app's DPS and stat summary for each loadout, which codes made by
  TorchOfBuilding 0.11.2 on carry (docs/share-code-format.md). Decoding is unchanged.

## 0.2.1

- **Fix:** the zlib Adler-32 is read from the 4 bytes right after the deflate data. 0.2.0 searched the whole input
  for it, so a wrong checksum followed by trailing bytes that ended with the right one was accepted (zlib, and so
  TorchOfBuilding, refuses it).
- Conformance set: `bad-checksum-trailing` (that case) and `bad-base64-length-build` (a dangling base64 character
  around a real build: accepted in both modes). Both suggested by another TOB1 tool's developer.

## 0.2.0 (unreleased)

After review by TorchOfBuilding's developer:

- **Strict by default**, like TorchOfBuilding after 0.10.0: the declared length must equal the JSON's length and
  not be 0 (`bad-length`), codes over 256K characters are refused before decoding (`too-long`, `MAX_CODE_CHARS`),
  and an object needs a build field (`requireBuildField` now defaults to true).
- `{ compat: "0.10.0" }` keeps the 0.10.0 reading: the declared length as a hint, no code length limit, no
  build-field check.
- In "0.10.0" mode a declared length over 16 MiB is only a hint too (the inflated JSON is still capped).
- A dangling last base64 character (a 4n+1 length) is dropped, as Qt does, instead of refusing the code.
- `+` and `/` are refused in both modes (Qt's URL-safe base64 refuses them). `=` padding is still accepted.
- `slateCells`: a Space Rift is read at rotation 0 whatever is stored, and `shape: "Z"` as `S` with `flip`
  toggled.
- Package `@gdefiled/tob1`, ready for npm: repository, homepage and bugs point at TorchOfBuilding;
  author Snoopiisz, contributor Gdefiled.
- Conformance set version 2: each case gives its result in both modes; new cases for a declared length of 0, a
  code over 256K characters, Space Rift and Z slates; `conformance/run.py --mode`.

## 0.1.0

First version.

- `decode(code, options)` / `encode(build)` for TOB1 share codes. Reads as permissively as TorchOfBuilding
  0.10.x: whitespace dropped, the declared length only a hint, trailing bytes after the zlib stream ignored,
  `=` padding and the standard base64 alphabet accepted. Safe: 16 MiB cap checked before and during inflation
  (zlib bombs stop at the limit), Adler-32 checked, the result is always a JSON object; `requireBuildField`
  option. Never throws.
- Divinity slate placement from TorchOfBuilding's `slate-placement.md`: `shapeCells`, `onBoard`,
  `placementOf`, `slateCells`, Nether King (`netherKingCells`, `netherKingRotation`, `netherKingAnchors`),
  and the game log (`gameIndexCell`, `gameCells`, `fromGameLog`).
- TypeScript types for the build JSON of `build-format.md`, with unknown fields allowed.
- Conformance set in `conformance/` (32 share-code cases, slate cases) for any TOB1 implementation.
- ESM and CommonJS builds with type definitions; one dependency, fflate.
