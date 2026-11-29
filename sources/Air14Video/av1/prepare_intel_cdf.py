#!/usr/bin/env python3
"""Extract Intel's Gen12 AVP CDF table definitions for the standalone build."""

from hashlib import sha1
from pathlib import Path
import argparse
import re


SOURCES = {
    "codec_def_common_av1.h": "c2194e9328e526e316bce3c9dcc600ea82426b97",
    "decode_av1_basic_feature_g12.cpp": "3283b3a08ad12f5d0f86ef1c9680c1797672d3ec",
}
LAYOUT_ENTRY = re.compile(r"\{\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*"
                          r"\(uint16_t \*\)&(\w+)((?:\[(?:0|index)\])+)\s*\},")


def read_pinned(directory, name):
    data = (directory / name).read_bytes()
    digest = sha1(b"blob " + str(len(data)).encode() + b"\0" + data).hexdigest()
    if digest != SOURCES[name]:
        raise ValueError(f"Unexpected Intel source content: {name}")
    return data.decode()


def generate(directory):
    tables = read_pinned(directory, "codec_def_common_av1.h")
    writer = read_pinned(directory, "decode_av1_basic_feature_g12.cpp")
    layout = writer.split("syntaxElementsLayout[syntaxElementMax] =", 1)[1].split("};", 1)[0]
    entries = LAYOUT_ENTRY.findall(layout)
    if len(entries) != 102:
        raise ValueError("Unexpected number of Gen12 CDF layout entries")
    macros = tables[tables.index("#define AOM_ICDF"):tables.index("#define AOMMIN")]
    declarations = []
    names = dict.fromkeys(entry[3] for entry in entries)
    for name in names:
        match = re.search(rf"^static const uint16_t {name}\s*(?:\[\d+\])+\s*=\s*\{{.*?\}};",
                          tables, re.M | re.S)
        if not match:
            raise ValueError(f"Missing Intel CDF definition: {name}")
        declarations.append(match[0] + "\n")

    descriptors = []
    previous_end = 0
    for width, count, line, name, indices in entries:
        width, count, line = map(int, (width, count, line))
        end = line + (count + width - 1) // width
        if not 1 <= width <= 32 or line < previous_end or end > 236:
            raise ValueError(f"Invalid Gen12 CDF layout: {name}")
        previous_end = end
        quantized = indices.startswith("[index]")
        src = [f"&{name}[{i}]" if quantized else f"&{name}" for i in range(4)]
        extent = f"sizeof({name}[0])" if quantized else f"sizeof({name})"
        descriptors.append(f"    {{{width}, {count}, {line}, {extent}, {{{', '.join(src)}}}}},\n")

    license_end = tables.index("*/") + 2
    generated = (
        tables[:license_end] + "\n"
        "// Generated from intel/media-driver 4f4a07a39f1731ec89838c323df2bc3c0a026fab.\n"
        "// Rebuild with prepare_intel_cdf.py.\n\n" + macros +
        "\n".join(declarations) + "\n"
        "static const Air14CdfSyntax cdf_layout[] = {\n" + "".join(descriptors) + "};\n"
    )
    return "".join(line.rstrip(" \t") + "\n" for line in generated.splitlines())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sources", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.write_text(generate(args.sources))


if __name__ == "__main__":
    main()
