#!/usr/bin/env python3
"""Fetch the official Anduril Lattice SDK Protobuf FileDescriptorSet (.pbdesc)
from the public Buf Schema Registry mirror (buf.build/anduril/lattice-sdk).

Requires only the Python 3 standard library. The resulting binary
google.protobuf.FileDescriptorSet file can be passed directly to
rtiprotobuftransf via `<descriptor_file>lattice_sdk.pbdesc</descriptor_file>`.
"""

import argparse
import pathlib
import sys
import urllib.request

REFLECT_URL = (
    "https://buf.build/buf.reflect.v1beta1.FileDescriptorSetService/GetFileDescriptorSet"
)
DEFAULT_MODULE = "buf.build/anduril/lattice-sdk"


def _encode_varint(value: int) -> bytes:
    out = bytearray()
    while value >= 0x80:
        out.append((value & 0x7F) | 0x80)
        value >>= 7
    out.append(value & 0x7F)
    return bytes(out)


def _decode_varint(buf: bytes, offset: int) -> tuple[int, int]:
    shift = 0
    result = 0
    while True:
        if offset >= len(buf):
            raise ValueError("Truncated varint in GetFileDescriptorSetResponse")
        byte = buf[offset]
        offset += 1
        result |= (byte & 0x7F) << shift
        if (byte & 0x80) == 0:
            return result, offset
        shift += 7


def fetch_file_descriptor_set(module: str, version: str = "") -> bytes:
    # GetFileDescriptorSetRequest:
    #   string module = 1;
    #   string version = 2;
    mod_bytes = module.encode("utf-8")
    req_payload = b"\x0a" + _encode_varint(len(mod_bytes)) + mod_bytes
    if version:
        ver_bytes = version.encode("utf-8")
        req_payload += b"\x12" + _encode_varint(len(ver_bytes)) + ver_bytes

    req = urllib.request.Request(
        REFLECT_URL,
        data=req_payload,
        headers={
            "Content-Type": "application/proto",
            "Connect-Protocol-Version": "1",
        },
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=30) as resp:
        raw = resp.read()

    # GetFileDescriptorSetResponse:
    #   google.protobuf.FileDescriptorSet file_descriptor_set = 1;
    #   string version = 2;
    offset = 0
    fds_chunks: list[bytes] = []
    while offset < len(raw):
        tag, offset = _decode_varint(raw, offset)
        field_num = tag >> 3
        wire_type = tag & 0x07
        if wire_type == 2:
            length, offset = _decode_varint(raw, offset)
            chunk = raw[offset : offset + length]
            offset += length
            if field_num == 1:
                fds_chunks.append(chunk)
        elif wire_type == 0:
            _, offset = _decode_varint(raw, offset)
        elif wire_type == 1:
            offset += 8
        elif wire_type == 5:
            offset += 4
        else:
            raise ValueError(f"Unexpected Protobuf wire type: {wire_type}")

    if not fds_chunks:
        raise RuntimeError("No FileDescriptorSet returned in response")
    return b"".join(fds_chunks)


def main() -> int:
    repo_root = pathlib.Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--module",
        default=DEFAULT_MODULE,
        help=f"Buf module name (default: {DEFAULT_MODULE})",
    )
    parser.add_argument(
        "--version",
        default="",
        help="Optional commit/tag version (default: latest main)",
    )
    parser.add_argument(
        "-o",
        "--output",
        type=pathlib.Path,
        default=repo_root / "proto" / "lattice_sdk.pbdesc",
        help="Output .pbdesc path",
    )
    args = parser.parse_args()

    fds_bytes = fetch_file_descriptor_set(args.module, args.version)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(fds_bytes)
    print(f"Wrote {len(fds_bytes)} bytes to {args.output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
