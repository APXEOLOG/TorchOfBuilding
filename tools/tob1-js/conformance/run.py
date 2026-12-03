#!/usr/bin/env python3
"""Run the TOB1 share-code conformance set against any Python decoder.

    python conformance/run.py                          # checks the small decoder below, strict mode
    python conformance/run.py --mode 0.10.0            # the same decoder, read like TorchOfBuilding 0.10.0
    python conformance/run.py mymodule:decode          # checks your own decoder against the strict results
    python conformance/run.py mymodule:decode --mode 0.10.0

Your decode(code) returns the build as a dict, or raises to refuse. Accepted cases are compared as parsed
objects, never as code strings.

Modes: "strict" is TorchOfBuilding after 0.10.0 (exact declared length, not 0; at most 262,144 characters; a build
field required). "0.10.0" reads like TorchOfBuilding 0.10.0 (the declared length is only a hint; no code length
limit; no build-field check). Both drop whitespace, read only URL-safe base64, ignore bytes after the zlib stream
and cap the JSON at 16 MiB.
"""
import base64
import importlib
import json
import pathlib
import struct
import sys
import zlib

TAG = "TOB1:"
MAX_JSON = 16 * 1024 * 1024
MAX_CODE_CHARS = 256 * 1024
URL_SAFE = set("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_")


def decode(code: str, strict: bool = True) -> dict:
    code = "".join(code.split())
    if strict and len(code) > MAX_CODE_CHARS:
        raise ValueError("too-long")
    if not code.startswith(TAG):
        raise ValueError("not-tob1")
    body = code[len(TAG):]
    if body.endswith("=="):
        body = body[:-2]
    elif body.endswith("="):
        body = body[:-1]
    if any(c not in URL_SAFE for c in body):
        raise ValueError("bad-base64")
    if len(body) % 4 == 1:  # like Qt, drop a dangling last character
        body = body[:-1]
    raw = base64.urlsafe_b64decode(body + "=" * (-len(body) % 4))
    if len(raw) < 5:
        raise ValueError("too-short")
    (size,) = struct.unpack(">I", raw[:4])
    if strict and size > MAX_JSON:
        raise ValueError("too-large")
    if strict and size == 0:
        raise ValueError("bad-length")
    d = zlib.decompressobj()
    try:
        text = d.decompress(raw[4:], MAX_JSON + 1)
    except zlib.error:
        raise ValueError("bad-zlib")
    if len(text) > MAX_JSON:
        raise ValueError("too-large")
    if not d.eof:
        raise ValueError("bad-zlib")
    if strict and len(text) != size:
        raise ValueError("bad-length")
    try:
        build = json.loads(text.decode("utf-8"))
    except (UnicodeDecodeError, ValueError):
        raise ValueError("bad-json")
    if not isinstance(build, dict):
        raise ValueError("not-object")
    if strict and not BUILD_FIELDS.intersection(build):
        raise ValueError("not-a-build")
    return build


SET = json.loads((pathlib.Path(__file__).parent / "share-codes.json").read_text("utf-8"))
BUILD_FIELDS = set(SET["buildFields"])


def main() -> int:
    args = sys.argv[1:]
    mode = "strict"
    if "--mode" in args:
        i = args.index("--mode")
        mode = args[i + 1]
        del args[i:i + 2]
    if mode not in ("strict", "0.10.0"):
        print("--mode is strict or 0.10.0")
        return 2
    if args:
        mod, _, name = args[0].partition(":")
        fn = getattr(importlib.import_module(mod), name or "decode")
    else:
        fn = lambda code: decode(code, strict=mode == "strict")  # noqa: E731
    cases = SET["cases"]
    failed = 0
    for c in cases:
        want = c[mode]
        try:
            got, err = fn(c["code"]), None
        except Exception as e:  # a refusal
            got, err = None, e
        ok = (err is None and got == c["build"]) if want["expect"] == "accept" else err is not None
        failed += not ok
        print(f"{'ok  ' if ok else 'FAIL'} {want['expect']:6} {c['id']}" + ("" if ok else f"  ({err or 'accepted'})"))
    print(f"\n{mode}: {len(cases) - failed}/{len(cases)} passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
