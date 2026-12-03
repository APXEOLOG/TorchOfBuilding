# Share code format (TOB1)

A share code is a whole build file packed into one line of text, like Path of Building's codes. The app makes
them with **Import / Share → Copy share code** and reads them with **Import share code** (`app/ShareCode.cpp`).

```
TOB1:AAAADHjaq1bKS8xNVbJSqlCqBQAZxQPU
```

That one is the tiny object `{"name":"x"}`; a real build makes a code of about 10,000 characters.

## Layout

A code is `TOB1:` followed by base64url text. Decoded, that text is:

| Bytes | What |
|---|---|
| 0-3 | Length of the build JSON in bytes, unsigned 32-bit, big-endian |
| 4- | That JSON, compressed as a zlib stream (RFC 1950: 2-byte header, deflate data, Adler-32), level 9 |

In detail:

- **Tag:** `TOB1:`. The `1` is the format version. A future change to the layout gets a new tag, and the app
  keeps reading `TOB1:`.
- **Base64:** the URL-safe alphabet (`-` and `_` in place of `+` and `/`), with no `=` padding. When reading,
  drop all whitespace first, because codes pasted from chat may be wrapped across lines.
- **Length prefix:** this is how Qt's `qCompress` stores data. An encoder must write it, or the app rejects the
  code. A decoder can skip the 4 bytes and inflate the rest, but it should check the length against a limit
  first, so a hostile code cannot make it allocate gigabytes.
- **JSON:** UTF-8 and always a JSON object. It is exactly the build file the app saves (`data/builds/*.json`),
  with nothing added or removed.

The build JSON has no written schema yet, and its fields change as the app grows. Gear, talents and other
modifiers are kept as in-game text lines. Readers should ignore fields they do not know. A writer should start
from a build the app saved and keep any fields it does not change.

## Python

```python
import base64, json, struct, zlib

TAG = "TOB1:"
MAX_JSON = 16 * 1024 * 1024  # refuse anything larger

def decode(code: str) -> dict:
    code = "".join(code.split())
    if not code.startswith(TAG):
        raise ValueError("not a TOB1 share code")
    body = code[len(TAG):]
    raw = base64.urlsafe_b64decode(body + "=" * (-len(body) % 4))
    (size,) = struct.unpack(">I", raw[:4])
    if size > MAX_JSON:
        raise ValueError("build too large")
    text = zlib.decompressobj().decompress(raw[4:], MAX_JSON)
    if len(text) != size:
        raise ValueError("length does not match")
    build = json.loads(text.decode("utf-8"))
    if not isinstance(build, dict):
        raise ValueError("not a build")
    return build

def encode(build: dict) -> str:
    text = json.dumps(build, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
    raw = struct.pack(">I", len(text)) + zlib.compress(text, 9)
    return TAG + base64.urlsafe_b64encode(raw).decode("ascii").rstrip("=")
```

## JavaScript (browser)

```js
const TAG = "TOB1:";
const MAX_JSON = 16 * 1024 * 1024;

function fromB64Url(s) {
  s = s.replace(/-/g, "+").replace(/_/g, "/");
  s += "=".repeat((4 - (s.length % 4)) % 4);
  return Uint8Array.from(atob(s), (c) => c.charCodeAt(0));
}

function toB64Url(bytes) {
  let s = "";
  for (let i = 0; i < bytes.length; i += 0x8000) s += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
  return btoa(s).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
}

async function pipe(bytes, stream) {
  const out = new Response(new Blob([bytes]).stream().pipeThrough(stream));
  return new Uint8Array(await out.arrayBuffer());
}

export async function decodeBuild(code) {
  code = code.replace(/\s+/g, "");
  if (!code.startsWith(TAG)) throw new Error("not a TOB1 share code");
  const raw = fromB64Url(code.slice(TAG.length));
  const size = new DataView(raw.buffer).getUint32(0, false);
  if (size > MAX_JSON) throw new Error("build too large");
  const text = await pipe(raw.subarray(4), new DecompressionStream("deflate")); // "deflate" = zlib format
  if (text.length !== size) throw new Error("length does not match");
  const build = JSON.parse(new TextDecoder().decode(text));
  if (typeof build !== "object" || build === null || Array.isArray(build)) throw new Error("not a build");
  return build;
}

export async function encodeBuild(build) {
  const text = new TextEncoder().encode(JSON.stringify(build));
  const packed = await pipe(text, new CompressionStream("deflate"));
  const raw = new Uint8Array(4 + packed.length);
  new DataView(raw.buffer).setUint32(0, text.length, false);
  raw.set(packed, 4);
  return TAG + toB64Url(raw);
}
```

In Node, `zlib.inflateSync` / `zlib.deflateSync(text, { level: 9 })` and
`Buffer.from(s, "base64url")` / `buf.toString("base64url")` do the same work.
