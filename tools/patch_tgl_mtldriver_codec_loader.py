#!/usr/bin/env python3
"""Insert LC_LOAD_WEAK_DYLIB into AppleIntelTGLGraphicsMTLDriver impostor.dylib.

Reproducibly injects a weak load command (default: @loader_path/Air14CodecLdr)
into the zero padding after the Mach-O load commands in stock
AppleIntelTGLGraphicsMTLDriver.bundle/Contents/MacOS/impostor.dylib so Metal
clients automatically load Air14AV1.bundle and XeVPx.bundle when VideoToolbox
is present.

Important:
  - Outputs an UNSIGNED patched Mach-O binary.
  - Because macOS Library Validation enforces trusted code signatures when
    GPU bundles are loaded, sign all three bundles (Air14AV1.bundle,
    XeVPx.bundle, and AppleIntelTGLGraphicsMTLDriver.bundle) with a local
    certificate chain trusted by AMFIAnchor before installing.
  - This repository contains no Apple binaries, certificates, private keys,
    or local AMFIAnchor trust-provider kexts.

BSD-3-Clause license; see LICENSE.txt in the repository root.
"""

from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import struct
import subprocess
import sys


EXPECTED_ORIG_SHA256 = "cd415a30e111d9ad48e6dd1936d848c1e809821aa3770c93ae7c759a4454567c"
MH_MAGIC_64 = 0xFEEDFACF
LC_SEGMENT_64 = 0x19
LC_LOAD_DYLIB = 0xC
LC_LOAD_WEAK_DYLIB = 0x80000018


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def patch_weak_load(data: bytes, loader_name: bytes) -> tuple[bytes, bool, int, int, int]:
    """Return (patched_bytes, already_patched, cmd_offset, cmd_size, pad_left)."""
    if len(data) < 32:
        raise ValueError("Input file is too small to be a 64-bit Mach-O")

    magic, _cpu, _sub, _ft, ncmds, sizeofcmds, _flags, _res = struct.unpack_from("<IiiIIIII", data, 0)
    if magic != MH_MAGIC_64:
        raise ValueError(f"Not a 64-bit little-endian Mach-O (magic=0x{magic:08x})")

    cmd_end = 32 + sizeofcmds
    if cmd_end > len(data):
        raise ValueError("Mach-O load commands extend past end of file")

    offset = 32
    min_sec_offset = len(data)
    for _ in range(ncmds):
        if offset + 8 > cmd_end:
            raise ValueError("Truncated Mach-O load command header")
        cmd, cmdsize = struct.unpack_from("<II", data, offset)
        if cmdsize < 8 or offset + cmdsize > cmd_end:
            raise ValueError(f"Invalid Mach-O load command size {cmdsize} at 0x{offset:x}")

        if cmd in (LC_LOAD_DYLIB, LC_LOAD_WEAK_DYLIB):
            name_bytes = data[offset + 24 : offset + cmdsize]
            if loader_name in name_bytes:
                return data, True, offset, cmdsize, 0
        elif cmd == LC_SEGMENT_64:
            if cmdsize < 72:
                raise ValueError(f"Truncated LC_SEGMENT_64 at 0x{offset:x}")
            nsects = struct.unpack_from("<I", data, offset + 64)[0]
            for k in range(nsects):
                sec_hdr = offset + 72 + 80 * k
                if sec_hdr + 52 > offset + cmdsize:
                    raise ValueError(f"Truncated section header {k} in LC_SEGMENT_64 at 0x{offset:x}")
                sec_off = struct.unpack_from("<I", data, sec_hdr + 48)[0]
                if sec_off:
                    min_sec_offset = min(min_sec_offset, sec_off)
        offset += cmdsize

    need = (24 + len(loader_name) + 1 + 7) & ~7
    avail = min_sec_offset - cmd_end
    if need > avail:
        raise ValueError(f"Insufficient header padding: available={avail} bytes, required={need} bytes")
    if any(b != 0 for b in data[cmd_end : cmd_end + need]):
        raise ValueError(f"Non-zero bytes found in Mach-O header padding at 0x{cmd_end:x}..0x{cmd_end + need:x}")

    lc = struct.pack("<IIIIII", LC_LOAD_WEAK_DYLIB, need, 24, 2, 0x00010000, 0x00010000) + loader_name
    lc += b"\x00" * (need - len(lc))

    out = bytearray(data)
    out[cmd_end : cmd_end + need] = lc
    struct.pack_into("<II", out, 16, ncmds + 1, sizeofcmds + need)
    return bytes(out), False, cmd_end, need, avail - need


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Insert LC_LOAD_WEAK_DYLIB into stock impostor.dylib for codec auto-loading."
    )
    parser.add_argument("--src", type=Path, required=True, help="Path to stock impostor.dylib")
    parser.add_argument("--dst", type=Path, required=True, help="Output path for unsigned patched impostor.dylib")
    parser.add_argument(
        "--loader-name",
        default="@loader_path/Air14CodecLdr",
        help="Install name to inject with LC_LOAD_WEAK_DYLIB (default: @loader_path/Air14CodecLdr)",
    )
    parser.add_argument(
        "--allow-any-sha256",
        action="store_true",
        help="Bypass the expected stock impostor.dylib SHA-256 check",
    )
    parser.add_argument(
        "--skip-dyld-validate",
        action="store_true",
        help="Skip running xcrun dyld_info -validate_only on the output file",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    src = args.src.expanduser().resolve()
    dst = args.dst.expanduser().resolve()

    if not src.is_file():
        print(f"Error: source file not found: {src}", file=sys.stderr)
        return 1

    orig = src.read_bytes()
    orig_sha = sha256_bytes(orig)
    if not args.allow_any_sha256 and orig_sha != EXPECTED_ORIG_SHA256:
        print(
            f"Error: unexpected source SHA-256 {orig_sha} (expected {EXPECTED_ORIG_SHA256}). "
            "Pass --allow-any-sha256 to override.",
            file=sys.stderr,
        )
        return 1

    loader_bytes = args.loader_name.encode("utf-8")
    patched, already_patched, cmd_off, cmd_sz, pad_left = patch_weak_load(orig, loader_bytes)
    new_sha = sha256_bytes(patched)

    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(patched)
    dst.chmod(0o755)

    if already_patched:
        print(f"Already contains {args.loader_name} at 0x{cmd_off:x} ({cmd_sz} bytes).")
    else:
        print(
            f"Inserted LC_LOAD_WEAK_DYLIB {args.loader_name} at 0x{cmd_off:x} "
            f"({cmd_sz} bytes, {pad_left} pad bytes remaining)."
        )
    print(f"Source SHA-256: {orig_sha}")
    print(f"Output SHA-256: {new_sha}")

    if not args.skip_dyld_validate:
        proc = subprocess.run(
            ["/usr/bin/xcrun", "dyld_info", "-validate_only", str(dst)],
            text=True,
            capture_output=True,
        )
        if proc.returncode != 0:
            print(f"Error: dyld_info validation failed:\n{proc.stderr}{proc.stdout}", file=sys.stderr)
            return 1
        print("dyld_info -validate_only: OK")

    print("Note: output is UNSIGNED. Sign all three bundles with a locally trusted AMFIAnchor chain before install.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
