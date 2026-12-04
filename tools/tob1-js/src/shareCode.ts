// TOB1 share codes: "TOB1:" + base64url (no padding) of
//   [length of the JSON, uint32 big-endian][the UTF-8 JSON as a zlib stream, level 9].
// Spec: TorchOfBuilding's share-code-format.md and build-format.md §1.
// decode() never throws; encode() throws only for input JSON.stringify itself refuses.
// Two reading modes: the default follows TorchOfBuilding's next version (strict); `compat: "0.10.0"` reads like
// TorchOfBuilding 0.10.0 (Qt qUncompress: the declared length is only a hint, no build-field check).
import { inflateSync, Unzlib, zlibSync } from "fflate";
import type { Build } from "./types.js";

/** The tag every TOB1 code starts with. */
export const TAG = "TOB1:";

/** Largest build JSON accepted, in bytes (16 MiB). Checked before and during inflation. */
export const MAX_JSON_BYTES = 16 * 1024 * 1024;

/** Longest code accepted by default, in characters (tag included, whitespace removed): 256K. Checked before decoding. */
export const MAX_CODE_CHARS = 256 * 1024;

/** Reading modes: `"strict"` (default, TorchOfBuilding after 0.10.0) or `"0.10.0"` (TorchOfBuilding 0.10.0). */
export type Compat = "strict" | "0.10.0";

/**
 * Top-level fields of a build. A code whose object has none of them is refused by default (build-format.md §1);
 * `requireBuildField: false` or `compat: "0.10.0"` turn that check off.
 */
export const BUILD_FIELDS = [
  "skills",
  "items",
  "inventory",
  "equipped",
  "traits",
  "hero",
  "talents",
  "pactspirits",
  "slates",
  "hero_memories",
  "config",
  "character_level",
  "follower",
  "loadouts",
] as const;

/** Why a code was refused. */
export type DecodeError =
  /** Does not start with `TOB1:` (after whitespace is removed). */
  | "not-tob1"
  /** Longer than `MAX_CODE_CHARS` (strict mode only). */
  | "too-long"
  /** Not base64url text (the standard alphabet's + and / are refused too). */
  | "bad-base64"
  /** Fewer than 5 bytes: no room for the length and a zlib stream. */
  | "too-short"
  /** The inflated JSON is over the size limit, or (strict mode) the declared length is. */
  | "too-large"
  /** Strict mode: the declared length is 0 or differs from the inflated JSON's length. */
  | "bad-length"
  /** Not a complete zlib stream. */
  | "bad-zlib"
  /** Not UTF-8 JSON. */
  | "bad-json"
  /** JSON, but not an object (array, string, number, null...). */
  | "not-object"
  /** An object without any build field (not with `requireBuildField: false` or `compat: "0.10.0"`). */
  | "not-a-build";

export type DecodeResult<T = Build> =
  | {
      ok: true;
      build: T;
      /** The length the code declares. Equal to `jsonBytes` in strict mode; only a hint in "0.10.0" mode. */
      declaredLength: number;
      /** The real length of the inflated JSON, in bytes. */
      jsonBytes: number;
    }
  | { ok: false; error: DecodeError };

export interface DecodeOptions {
  /**
   * `"strict"` (default): like TorchOfBuilding after 0.10.0. The declared length must equal the JSON's length
   * (and not be 0), the code must be at most `MAX_CODE_CHARS` long, and the object must have a build field.
   * `"0.10.0"`: like TorchOfBuilding 0.10.0. The declared length is only a hint, no code length limit, and no
   * build-field check unless `requireBuildField` is set.
   * Both modes ignore bytes after the zlib stream, refuse + and / in the base64, and cap the JSON at 16 MiB.
   */
  compat?: Compat;
  /** Refuse an object that has none of `BUILD_FIELDS`. Default: true in strict mode, false in "0.10.0" mode. */
  requireBuildField?: boolean;
  /** Size limit in bytes for the JSON. Default and maximum: `MAX_JSON_BYTES`. */
  maxBytes?: number;
}

/** True when `text` looks like a TOB1 code (it starts with the tag, whitespace ignored). It does not decode it. */
export const isShareCode = (text: string): boolean =>
  typeof text === "string" && text.replace(/\s+/g, "").startsWith(TAG);

/** True when `value` is an object with at least one of `BUILD_FIELDS`. */
export const hasBuildField = (value: unknown): boolean =>
  typeof value === "object" &&
  value !== null &&
  !Array.isArray(value) &&
  BUILD_FIELDS.some((f) => Object.prototype.hasOwnProperty.call(value, f));

// The URL-safe alphabet only: Qt's URL-safe mode, which TorchOfBuilding uses, refuses + and /. Trailing "="
// padding is accepted.
const B64URL = /^[A-Za-z0-9_-]*$/;
const B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
const B64_INDEX = (() => {
  const t = new Int16Array(128).fill(-1);
  for (let i = 0; i < B64.length; i++) t[B64.charCodeAt(i)] = i;
  return t;
})();

// Our own base64url so the lib needs neither atob/btoa nor Buffer.
const fromB64Url = (text: string): Uint8Array | undefined => {
  let s = text.replace(/={1,2}$/, "");
  if (!B64URL.test(s)) return undefined;
  // 4n+1 characters cannot come from an encoder; like Qt, drop the dangling character (6 bits, no whole byte).
  if (s.length % 4 === 1) s = s.slice(0, -1);
  const out = new Uint8Array(Math.floor((s.length * 3) / 4));
  let bits = 0;
  let acc = 0;
  let o = 0;
  for (let i = 0; i < s.length; i++) {
    acc = (acc << 6) | B64_INDEX[s.charCodeAt(i)]!;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out[o++] = (acc >> bits) & 0xff;
    }
  }
  return out.subarray(0, o);
};

const toB64Url = (bytes: Uint8Array): string => {
  let s = "";
  let i = 0;
  for (; i + 2 < bytes.length; i += 3) {
    const n = (bytes[i]! << 16) | (bytes[i + 1]! << 8) | bytes[i + 2]!;
    s += B64[n >> 18]! + B64[(n >> 12) & 63]! + B64[(n >> 6) & 63]! + B64[n & 63]!;
  }
  const rest = bytes.length - i;
  if (rest === 1) {
    const n = bytes[i]! << 16;
    s += B64[n >> 18]! + B64[(n >> 12) & 63]!;
  } else if (rest === 2) {
    const n = (bytes[i]! << 16) | (bytes[i + 1]! << 8);
    s += B64[n >> 18]! + B64[(n >> 12) & 63]! + B64[(n >> 6) & 63]!;
  }
  return s;
};

const adler32 = (data: Uint8Array): number => {
  let a = 1;
  let b = 0;
  for (let i = 0; i < data.length; ) {
    const end = Math.min(i + 5552, data.length);
    for (; i < end; i++) {
      a += data[i]!;
      b += a;
    }
    a %= 65521;
    b %= 65521;
  }
  return ((b << 16) | a) >>> 0;
};

// Whether `deflate` (raw deflate data) inflates completely to `len` bytes. fflate refuses data that runs out before
// its final block ends, and ignores what follows it.
const inflatesWhole = (deflate: Uint8Array, len: number): boolean => {
  try {
    return inflateSync(deflate, { out: new Uint8Array(len) }).length === len;
  } catch {
    return false;
  }
};

// fflate does not check the zlib stream's Adler-32, which zlib (and so TorchOfBuilding) does. The checksum is the 4
// bytes right after the deflate data, wherever trailing bytes follow: it is read there, never searched for, so a tail
// cannot stand in for a wrong one. fflate does not say where the deflate data ends: it is the shortest prefix that
// inflates completely (every shorter one runs out first), found by bisection.
const hasChecksum = (data: Uint8Array, out: Uint8Array): boolean => {
  const deflate = data.subarray(2);
  let lo = 1;
  let hi = deflate.length;   // the whole input inflated (the caller saw the stream end)
  while (lo < hi) {
    const mid = (lo + hi) >>> 1;
    if (inflatesWhole(deflate.subarray(0, mid), out.length)) hi = mid;
    else lo = mid + 1;
  }
  const at = 2 + lo;
  if (at + 4 > data.length) return false;
  const stored = ((data[at]! << 24) | (data[at + 1]! << 16) | (data[at + 2]! << 8) | data[at + 3]!) >>> 0;
  return stored === adler32(out);
};

// Inflate in small steps and stop as soon as the output passes `max`: a zlib bomb (a few KB that inflate to
// gigabytes) stops one step after the limit. Like TorchOfBuilding (Qt's qUncompress), bytes after the end of the
// zlib stream are ignored.
const inflateBounded = (
  data: Uint8Array,
  hint: number,
  max: number,
): Uint8Array | "too-large" | "bad-zlib" => {
  let out = new Uint8Array(Math.min(Math.max(hint, 1024), max));
  let len = 0;
  let over = false;
  let ended = false;
  const z = new Unzlib((chunk, final) => {
    if (len + chunk.length > max) {
      over = true;
      return;
    }
    if (len + chunk.length > out.length) {
      const bigger = new Uint8Array(Math.min(max, Math.max(out.length * 2, len + chunk.length)));
      bigger.set(out.subarray(0, len));
      out = bigger;
    }
    out.set(chunk, len);
    len += chunk.length;
    if (final) ended = true;
  });
  try {
    const STEP = 1024;
    for (let i = 0; i < data.length && !over && !ended; i += STEP) {
      const end = Math.min(i + STEP, data.length);
      z.push(data.subarray(i, end), end === data.length);
    }
    if (data.length === 0) z.push(new Uint8Array(0), true);
  } catch {
    // fflate may complain about input after the stream end; the stream itself was complete.
    if (over) return "too-large";
    if (!ended) return "bad-zlib";
  }
  if (over) return "too-large";
  if (!ended) return "bad-zlib";
  const result = out.subarray(0, len);
  return hasChecksum(data, result) ? result : "bad-zlib";
};

/**
 * Decode a TOB1 share code into the build object it holds. Never throws.
 *
 * Whitespace anywhere is dropped and bytes after the zlib stream are ignored. By default it is as strict as
 * TorchOfBuilding after 0.10.0 (exact declared length, at most 256K characters, a build field required);
 * `{ compat: "0.10.0" }` reads like 0.10.0. Safe in both modes: the declared length and the inflated size are
 * capped, and the result is always a plain JSON object.
 */
export function decode<T = Build>(code: string, options: DecodeOptions = {}): DecodeResult<T> {
  if (typeof code !== "string") return { ok: false, error: "not-tob1" };
  const strict = options.compat !== "0.10.0";
  const requireBuildField = options.requireBuildField ?? strict;
  const max = Math.min(options.maxBytes ?? MAX_JSON_BYTES, MAX_JSON_BYTES);
  // Cheap bound before copying a huge string: whitespace can only make it longer.
  if (strict && code.length > MAX_CODE_CHARS && code.replace(/\s+/g, "").length > MAX_CODE_CHARS)
    return { ok: false, error: isShareCode(code) ? "too-long" : "not-tob1" };
  const compact = code.replace(/\s+/g, "");
  if (!compact.startsWith(TAG)) return { ok: false, error: "not-tob1" };
  const raw = fromB64Url(compact.slice(TAG.length));
  if (raw === undefined) return { ok: false, error: "bad-base64" };
  if (raw.length < 5) return { ok: false, error: "too-short" };
  const declaredLength = new DataView(raw.buffer, raw.byteOffset, raw.byteLength).getUint32(0, false);
  // 0.10.0 takes the declared length as a hint only, even past the limit; the inflated size is capped anyway.
  if (strict && declaredLength > max) return { ok: false, error: "too-large" };
  if (strict && declaredLength === 0) return { ok: false, error: "bad-length" };
  const text = inflateBounded(raw.subarray(4), declaredLength, max);
  if (text === "too-large" || text === "bad-zlib") return { ok: false, error: text };
  if (strict && text.length !== declaredLength) return { ok: false, error: "bad-length" };
  let build: unknown;
  try {
    build = JSON.parse(new TextDecoder("utf-8", { fatal: true }).decode(text));
  } catch {
    return { ok: false, error: "bad-json" };
  }
  if (typeof build !== "object" || build === null || Array.isArray(build))
    return { ok: false, error: "not-object" };
  if (requireBuildField && !hasBuildField(build))
    return { ok: false, error: "not-a-build" };
  return { ok: true, build: build as T, declaredLength, jsonBytes: text.length };
}

/**
 * Encode a build object as a TOB1 share code (compact JSON, zlib level 9).
 *
 * Two correct encoders can write different codes for the same build (zlib implementations differ), so compare
 * decoded objects, never code strings. A build whose code passes `MAX_CODE_CHARS` is still encoded, but strict
 * readers refuse it. Throws a TypeError if `build` is not a plain object, and whatever
 * JSON.stringify throws (cycles, BigInt).
 */
export function encode(build: object): string {
  if (typeof build !== "object" || build === null || Array.isArray(build))
    throw new TypeError("TOB1: a build must be a JSON object");
  const text = new TextEncoder().encode(JSON.stringify(build));
  const packed = zlibSync(text, { level: 9 });
  const raw = new Uint8Array(4 + packed.length);
  new DataView(raw.buffer).setUint32(0, text.length, false);
  raw.set(packed, 4);
  return TAG + toB64Url(raw);
}
