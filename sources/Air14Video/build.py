#!/usr/bin/env python3
"""Build the Air14 x86-64 AV1 VideoToolbox library and decode command."""

from pathlib import Path
from tempfile import TemporaryDirectory
import argparse
import os
import subprocess
import sys


HERE = Path(__file__).resolve().parent
AV1 = HERE / "av1"
IOACCELERATOR_SYMBOLS = (
    "IOAccelContextCreate", "IOAccelDeviceCreateWithAPIProperty", "IOAccelDeviceRelease", "IOAccelDeviceTestEvent",
    "IOAccelSharedCreate", "IOAccelSharedRelease", "IOAccelVideoContextRelease", "IOAccelVideoContextGetConnect",
    "IOAccelVideoContextGetSidebandBuffer", "IOAccelVideoContextGetFenceBuffer", "IOAccelVideoContextFinishFenceEvent",
    "IOAccelVideoContextSubmitDataBuffers", "IOAccelVideoContextGetDataBufferClassCount",
    "IOAccelVideoContextGetDataBufferResource", "IOAccelVideoContextRequestDataBuffer",
    "IOAccelVideoContextSetDataBufferClassUsedBytes", "IOAccelResourceGetDataBytes", "IOAccelResourceGetDataSize",
    "IOAccelResourceCreate", "IOAccelResourceRelease", "IOAccelResourceGetClientShared",
)


def compiler_frameworks(*names):
    return [argument for name in names for argument in ("-framework", name)]


def ioaccelerator_stub(directory):
    stub = directory / "IOAccelerator.tbd"
    symbols = ", ".join("_" + symbol for symbol in IOACCELERATOR_SYMBOLS)
    stub.write_text(f"""--- !tapi-tbd
tbd-version: 4
targets: [ x86_64-macos ]
install-name: /System/Library/PrivateFrameworks/IOAccelerator.framework/Versions/A/IOAccelerator
exports:
  - targets: [ x86_64-macos ]
    symbols: [ {symbols} ]
...
""")
    return stub


def build_parser(scratch, archive, meson, ninja, jobs):
    extraction = scratch / "parser-source"
    subprocess.run([sys.executable, str(AV1 / "prepare_dav1d.py"), str(archive), str(extraction)], check=True)
    source = extraction / "dav1d-1.5.1"
    build = scratch / "parser-build"
    environment = dict(os.environ, NINJA=ninja)
    subprocess.run([
        meson, "setup", str(build), str(source), "--buildtype=release", "--default-library=static", "-Denable_asm=false",
        "-Denable_tools=false", "-Denable_tests=false", "-Denable_examples=false", "-Denable_docs=false",
    ], env=environment, check=True)
    subprocess.run([ninja, "-C", str(build), "-j", str(jobs)], check=True)
    return source, build


def build_tool(scratch, source, parser, output):
    libraries = output / "Libraries"
    libraries.mkdir(parents=True, exist_ok=True)
    library = libraries / "libAir14AV1.dylib"
    compiler = ["/usr/bin/clang", "-arch", "x86_64", "-D_DARWIN_C_SOURCE", "-std=c11", "-O2", "-fobjc-arc",
                "-Wall", "-Wextra", "-Werror"]
    common = compiler_frameworks("Foundation", "CoreFoundation", "CoreMedia", "CoreVideo", "VideoToolbox")
    subprocess.run([
        *compiler, "-dynamiclib", "-install_name", "@loader_path/Libraries/libAir14AV1.dylib",
        "-Wl,-exported_symbol,_air14_avp_register_videotoolbox_decoder",
        "-Wl,-exported_symbol,_air14_avp_local_decoder_spec", *common, *compiler_frameworks("IOSurface", "IOKit"),
        "-I", str(source / "include"), "-I", str(parser / "include"), str(HERE / "native_video_submit.c"),
        *(str(AV1 / name) for name in ("air14_media_session.c", "air14_avp_decoder.m", "air14_avp_videotoolbox.m",
                                      "air14_avp_input.c", "air14_ivf.c", "air14_avp_job.c", "air14_avp_picture.c",
                                      "air14_avp_tiles.c", "air14_avp_cdf.c")),
        str(parser / "src/libdav1d.a"), str(ioaccelerator_stub(scratch)), "-o", str(library),
    ], check=True)
    subprocess.run([
        *compiler, *common, "-framework", "AVFoundation", str(HERE / "av1tool.m"), str(library),
        "-o", str(output / "air14-av1"),
    ], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dav1d-archive", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--meson", default="meson")
    parser.add_argument("--ninja", default="ninja")
    parser.add_argument("--jobs", type=int, default=2)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    with TemporaryDirectory(prefix="air14-video-build-") as name:
        scratch = Path(name)
        source, build = build_parser(scratch, args.dav1d_archive.resolve(), args.meson, args.ninja, args.jobs)
        build_tool(scratch, source, build, args.output.resolve())


if __name__ == "__main__":
    main()
