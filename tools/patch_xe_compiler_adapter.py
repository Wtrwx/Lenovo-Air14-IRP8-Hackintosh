#!/usr/bin/env python3
"""Patch stock WhateverXe-Graphics v0.4.6 XeCompilerAdapter adapter.dylib (WhateverXe#406).

Reproduces the 68-byte _xe_serialized_state patch at 0x1176..0x11BA so compute
pipelines specifying maxTotalThreadsPerThreadgroup (<= 1024),
ForceVISAPreRAScheduler (0/1), or ForceSimdWidth (0/8/16/32) are accepted,
while still rejecting indirect command buffers (0xd5), 0xd6, other non-zero
bytes in [4..214], and sentinel byte 215 != 1.

Important:
  - This script outputs an UNSIGNED patched dylib.
  - Because macOS Library Validation enforces trusted code signatures when
    MTLCompilerService loads GPU bundles, ad-hoc signing (`codesign -s -`)
    will be rejected. Sign the output with a local certificate chain trusted
    by AMFIAnchor before installing.
  - Risk caveat (WhateverXe#273): allowing mediaanalysisd compute pipelines
    on Raptor Lake 8086:A7A0 has been reported upstream to trigger repeating
    hardwareErrorEvent GPU hang storms. Always keep a backup of stock
    adapter.dylib for rollback.

BSD-3-Clause license; see LICENSE.txt in the repository root.
"""

from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import struct
import subprocess
import sys


EXPECTED_ORIG_SHA256 = "86e952ba60f3ccabe555b6586e2445b21eaff2f76ba2a7b92054673f8cca382f"
PATCH_START = 0x1176
PATCH_LIMIT = 0x11BA
RESUME_ADDR = 0x11C3
ERR_STR_ADDR = 0x25D0
EXPECTED_HEAD = bytes.fromhex("b907000000488d054e140000")
EXPECTED_ERR_STR = "Xe compiler unsupported compute state"


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def build_patch() -> bytes:
    """Build the 68-byte #406 / AbyanDimas/HPCamFix patch at 0x1176..0x11BA."""
    patch = bytearray()

    def cur() -> int:
        return PATCH_START + len(patch)

    fails: list[tuple[int, int]] = []

    def ja_fail() -> None:
        fails.append((len(patch), cur()))
        patch.extend(b"\x77\x00")

    def jne_fail() -> None:
        fails.append((len(patch), cur()))
        patch.extend(b"\x75\x00")

    # leaq "Xe compiler unsupported compute state"(%rip), %rax
    patch += b"\x48\x8d\x05" + struct.pack("<i", ERR_STR_ADDR - (cur() + 7))
    # movl 0x98(%rdi), %edx; testl $0xFFC7FFFE, %edx; jne fail
    # Permits 0x98 in {0, 1} (ForceVISAPreRAScheduler) and 0x9a in {0, 8, 16, 32} (ForceSimdWidth)
    patch += b"\x8b\x97\x98\x00\x00\x00"
    patch += b"\xf7\xc2\xfe\xff\xc7\xff"
    jne_fail()
    # cmpl $1024, 0x9c(%rdi); ja fail (maxTotalThreadsPerThreadgroup <= 1024)
    patch += b"\x81\xbf\x9c\x00\x00\x00\x00\x04\x00\x00"
    ja_fail()
    # push $4; pop %rcx
    patch += b"\x6a\x04\x59"

    loop = cur()
    patch += b"\x80\xf9\x98"
    jb1_i, jb1_a = len(patch), cur()
    patch += b"\x72\x00"
    patch += b"\x80\xf9\xa0"
    jb2_i, jb2_a = len(patch), cur()
    patch += b"\x72\x00"

    chk = cur()
    patch += b"\x80\x3c\x0f\x00"
    jne_fail()

    nxt = cur()
    patch += b"\xff\xc1"
    patch += b"\x80\xf9\xd7"
    patch += b"\x72" + struct.pack("<b", loop - (cur() + 2))
    patch += b"\xeb" + struct.pack("<b", RESUME_ADDR - (cur() + 2))

    patch[jb1_i + 1] = chk - (jb1_a + 2)
    patch[jb2_i + 1] = nxt - (jb2_a + 2)
    for idx, addr in fails:
        disp = PATCH_LIMIT - (addr + 2)
        if not (-128 <= disp <= 127):
            raise RuntimeError(f"branch out of range at {hex(addr)}: {disp}")
        patch[idx + 1] = disp & 0xFF

    if cur() > PATCH_LIMIT:
        raise RuntimeError(f"patch too large: {len(patch)} bytes")
    patch += b"\x90" * (PATCH_LIMIT - cur())
    return bytes(patch)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Patch stock WhateverXe-Graphics v0.4.6 XeCompilerAdapter adapter.dylib (#406)."
    )
    parser.add_argument(
        "--src",
        type=Path,
        required=True,
        help="Path to stock adapter.dylib from WhateverXe-Graphics v0.4.6.",
    )
    parser.add_argument(
        "--dst",
        type=Path,
        required=True,
        help="Output path for the patched (unsigned) adapter.dylib.",
    )
    parser.add_argument(
        "--force",
        action="store_true",
        help="Overwrite --dst if it already exists.",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    src: Path = args.src
    dst: Path = args.dst

    if not src.is_file():
        print(f"Error: source file not found: {src}", file=sys.stderr)
        return 1
    if dst.exists() and not args.force:
        print(f"Error: destination already exists (use --force to overwrite): {dst}", file=sys.stderr)
        return 1

    raw = src.read_bytes()
    orig_sha = sha256_bytes(raw)
    if orig_sha != EXPECTED_ORIG_SHA256:
        print(
            f"Error: unexpected source SHA-256: {orig_sha}\n"
            f"       expected stock v0.4.6:  {EXPECTED_ORIG_SHA256}",
            file=sys.stderr,
        )
        return 1

    data = bytearray(raw)
    head = bytes(data[PATCH_START : PATCH_START + len(EXPECTED_HEAD)])
    if head != EXPECTED_HEAD:
        print(
            f"Error: unexpected bytes at 0x{PATCH_START:x}: {head.hex()} "
            f"(expected {EXPECTED_HEAD.hex()})",
            file=sys.stderr,
        )
        return 1

    try:
        null_end = data.index(b"\x00", ERR_STR_ADDR)
        err_lit = data[ERR_STR_ADDR:null_end].decode("ascii")
    except (ValueError, UnicodeDecodeError) as exc:
        print(f"Error: failed to read error string at 0x{ERR_STR_ADDR:x}: {exc}", file=sys.stderr)
        return 1

    if err_lit != EXPECTED_ERR_STR:
        print(
            f"Error: unexpected string at 0x{ERR_STR_ADDR:x}: {err_lit!r} "
            f"(expected {EXPECTED_ERR_STR!r})",
            file=sys.stderr,
        )
        return 1

    patch = build_patch()
    data[PATCH_START:PATCH_LIMIT] = patch
    patched = bytes(data)
    patched_sha = sha256_bytes(patched)

    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(patched)
    dst.chmod(0o755)

    proc = subprocess.run(
        ["/usr/bin/xcrun", "dyld_info", "-validate_only", str(dst)],
        text=True,
        capture_output=True,
    )
    if proc.returncode != 0:
        print(
            f"Error: dyld_info -validate_only failed ({proc.returncode}):\n"
            f"{proc.stdout}{proc.stderr}",
            file=sys.stderr,
        )
        return 1

    print(f"Source SHA-256:  {orig_sha}")
    print(f"Patched region:  0x{PATCH_START:x}..0x{PATCH_LIMIT:x} ({len(patch)} bytes)")
    print(f"Patched SHA-256: {patched_sha}")
    print("dyld_info -validate_only: OK")
    print()
    print("IMPORTANT:")
    print("  1. The output dylib is UNSIGNED. Under macOS Library Validation, ad-hoc")
    print("     signing (`codesign -s -`) will be rejected by MTLCompilerService.")
    print("     Sign it with a local certificate chain anchored via AMFIAnchor.")
    print("  2. Caveat (WhateverXe#273): allowing mediaanalysisd compute pipelines on")
    print("     Raptor Lake 8086:A7A0 has been reported upstream to trigger repeating")
    print("     hardwareErrorEvent GPU hang storms. Keep a backup of stock adapter.dylib")
    print("     for rollback and monitor GPU logs after installation.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
