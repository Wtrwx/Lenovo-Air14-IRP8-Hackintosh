#!/usr/bin/env python3
"""Build the Air14 platform-profile driver and its command-line client."""

import argparse
from pathlib import Path
import shutil
import subprocess


SOURCE = Path(__file__).resolve().parent


def run(*args):
    subprocess.run([str(arg) for arg in args], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    sdk = args.sdk.resolve()
    bundle = output / "Air14Power.kext" / "Contents"
    binary = bundle / "MacOS" / "Air14Power"
    binary.parent.mkdir(parents=True, exist_ok=True)

    flags = (
        "-arch", "x86_64", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter",
        "-fapple-kext", "-fno-exceptions", "-fno-rtti", "-fno-stack-protector", "-fno-builtin",
        "-mno-red-zone", "-nostdinc", "-mmacosx-version-min=26.0", "-DKERNEL", "-DKERNEL_PRIVATE", "-DDRIVER_PRIVATE",
        "-DAPPLE", "-DNeXT", "-I", sdk / "Headers",
    )
    objects = []
    for name in ("Air14Power", "module"):
        obj = output / (name + ".o")
        run("xcrun", "clang++", *flags, "-c", SOURCE / (name + ".cpp"), "-o", obj)
        objects.append(obj)
    run("xcrun", "ld", "-arch", "x86_64", "-kext", "-undefined", "dynamic_lookup", "-no_fixup_chains",
        "-macos_version_min", "26.0", "-o", binary, *objects, sdk / "Library/x86_64/libkmod.a")
    shutil.copyfile(SOURCE / "Info.plist", bundle / "Info.plist")
    run("xcrun", "clang", "-arch", "x86_64", "-O2", "-Wall", "-Wextra", "-framework", "IOKit",
        "-framework", "CoreFoundation", SOURCE / "air14-power.c", "-o", output / "air14-power")


if __name__ == "__main__":
    main()
