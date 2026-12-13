#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 MNE-CPP Authors
#   Christoph Dinh <christoph.dinh@mne-cpp.org>

#
# @since    3.0.0
# @date     December, 2026
#
#
# @brief    Ed25519 (RFC 8032) in plain Python and the signature file of MNE Launcher's manifests.
"""Ed25519 signatures for the manifests of MNE Launcher (T28.1, D63), without packages.

The launcher verifies ``manifest.json`` against ``manifest.json.sig``::

    {"schema": "mne-cpp.launcher-signature/1",
     "signatures": [{"key": "<first 16 hex digits of SHA-256(public key)>", "ed25519": "<base64 signature>"}]}

each signature over the exact bytes of manifest.json (``mne::verify_manifest_signature()``). This module makes and
checks such files with a plain implementation of RFC 8032 section 5.1 (pure Ed25519: no pre-hash, no context), so
CI and release machines need no cryptography package. It is for signing a few files per release, not for speed, and
not constant-time: sign on a machine whose other processes you trust (a CI runner, the release machine).

A private key is the 32-byte seed as 64 hex digits, in a file or an environment variable (a CI secret); it is never
written into the repository.
"""

from __future__ import annotations

import base64
import hashlib
import json
import os
import secrets

SIGNATURE_SCHEMA = "mne-cpp.launcher-signature/1"

_P = 2**255 - 19
_L = 2**252 + 27742317777372353535851937790883648493
_D = (-121665 * pow(121666, _P - 2, _P)) % _P
_SQRT_M1 = pow(2, (_P - 1) // 4, _P)


def _recover_x(y: int, sign: int) -> int | None:
    if y >= _P:
        return None
    x2 = (y * y - 1) * pow(_D * y * y + 1, _P - 2, _P) % _P
    if x2 == 0:
        return None if sign else 0
    x = pow(x2, (_P + 3) // 8, _P)
    if (x * x - x2) % _P != 0:
        x = x * _SQRT_M1 % _P
    if (x * x - x2) % _P != 0:
        return None
    if (x & 1) != sign:
        x = _P - x
    return x


def _point(x: int, y: int) -> tuple[int, int, int, int]:
    return (x, y, 1, x * y % _P)


_BASE_Y = 4 * pow(5, _P - 2, _P) % _P
_BASE = _point(_recover_x(_BASE_Y, 0) or 0, _BASE_Y)
_NEUTRAL = (0, 1, 1, 0)


def _add(p: tuple[int, int, int, int], q: tuple[int, int, int, int]) -> tuple[int, int, int, int]:
    a = (p[1] - p[0]) * (q[1] - q[0]) % _P
    b = (p[1] + p[0]) * (q[1] + q[0]) % _P
    c = 2 * _D * p[3] * q[3] % _P
    d = 2 * p[2] * q[2] % _P
    e, f, g, h = b - a, d - c, d + c, b + a
    return (e * f % _P, g * h % _P, f * g % _P, e * h % _P)


def _multiply(scalar: int, point: tuple[int, int, int, int]) -> tuple[int, int, int, int]:
    result = _NEUTRAL
    while scalar > 0:
        if scalar & 1:
            result = _add(result, point)
        point = _add(point, point)
        scalar >>= 1
    return result


def _encode(point: tuple[int, int, int, int]) -> bytes:
    z_inverse = pow(point[2], _P - 2, _P)
    x = point[0] * z_inverse % _P
    y = point[1] * z_inverse % _P
    return (y | ((x & 1) << 255)).to_bytes(32, "little")


def _decode(data: bytes) -> tuple[int, int, int, int] | None:
    if len(data) != 32:
        return None
    value = int.from_bytes(data, "little")
    sign = value >> 255
    y = value & ((1 << 255) - 1)
    x = _recover_x(y, sign)
    return None if x is None else _point(x, y)


def _hash_int(*parts: bytes) -> int:
    return int.from_bytes(hashlib.sha512(b"".join(parts)).digest(), "little")


def _expand(seed: bytes) -> tuple[int, bytes]:
    if len(seed) != 32:
        raise ValueError("an Ed25519 private key is 32 bytes")
    digest = hashlib.sha512(seed).digest()
    scalar = int.from_bytes(digest[:32], "little")
    scalar &= (1 << 254) - 8
    scalar |= 1 << 254
    return scalar, digest[32:]


def public_key(seed: bytes) -> bytes:
    """The public key of a 32-byte seed (RFC 8032, 5.1.5)."""
    scalar, _ = _expand(seed)
    return _encode(_multiply(scalar, _BASE))


def sign(seed: bytes, message: bytes) -> bytes:
    """The 64-byte signature of *message* (RFC 8032, 5.1.6)."""
    scalar, prefix = _expand(seed)
    key = _encode(_multiply(scalar, _BASE))
    r = _hash_int(prefix, message) % _L
    encoded_r = _encode(_multiply(r, _BASE))
    k = _hash_int(encoded_r, key, message) % _L
    s = (r + k * scalar) % _L
    return encoded_r + s.to_bytes(32, "little")


def verify(key: bytes, message: bytes, signature: bytes) -> bool:
    """Whether *signature* is a valid signature of *message* by *key* (RFC 8032, 5.1.7)."""
    if len(signature) != 64:
        return False
    point_a = _decode(key)
    point_r = _decode(signature[:32])
    s = int.from_bytes(signature[32:], "little")
    if point_a is None or point_r is None or s >= _L:
        return False
    k = _hash_int(signature[:32], key, message) % _L
    return _encode(_multiply(s, _BASE)) == _encode(_add(point_r, _multiply(k, point_a)))


def key_id(key: bytes) -> str:
    """The id of a public key: the first 16 hex digits of its SHA-256 (``mne::launcher_key_id()``)."""
    return hashlib.sha256(key).hexdigest()[:16]


def new_seed() -> bytes:
    """A new random private key."""
    return secrets.token_bytes(32)


def read_seed(path: str | None = None, variable: str | None = None) -> bytes:
    """A private key from a file or an environment variable, as 64 hex digits."""
    text = ""
    if path:
        with open(path, encoding="utf-8") as handle:
            text = handle.read()
    elif variable:
        text = os.environ.get(variable, "")
    seed = bytes.fromhex(text.strip())
    if len(seed) != 32:
        raise ValueError("a private key is 64 hex digits")
    return seed


def signature_file(manifest: bytes, seeds: list[bytes]) -> str:
    """The text of manifest.json.sig: one signature per key."""
    signatures = [{"key": key_id(public_key(seed)), "ed25519": base64.b64encode(sign(seed, manifest)).decode("ascii")} for seed in seeds]
    return json.dumps({"schema": SIGNATURE_SCHEMA, "signatures": signatures}, indent=2) + "\n"


def verify_signature_file(manifest: bytes, signature_text: str, keys: list[bytes]) -> str | None:
    """The id of the trusted key that signed *manifest*, or None."""
    document = json.loads(signature_text)
    if document.get("schema") != SIGNATURE_SCHEMA:
        return None
    by_id = {key_id(key): key for key in keys}
    for entry in document.get("signatures", []):
        key = by_id.get(entry.get("key", ""))
        if key is None:
            continue
        try:
            signature = base64.b64decode(entry.get("ed25519", ""), validate=True)
        except ValueError:
            continue
        if verify(key, manifest, signature):
            return entry["key"]
    return None
