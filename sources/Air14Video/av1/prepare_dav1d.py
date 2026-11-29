#!/usr/bin/env python3
"""Prepare the private AV1 parser from the pinned dav1d 1.5.1 archive."""

from hashlib import sha256
from pathlib import Path
import argparse
import shutil
import subprocess


HERE = Path(__file__).resolve().parent
ARCHIVE_SHA256 = "fa635e2bdb25147b1384007c83e15de44c589582bb3b9a53fc1579cb9d74b695"


def replace_exact(path, original, replacement):
    text = path.read_text()
    if text.count(original) != 1:
        raise ValueError(f"Unexpected dav1d source at {path}")
    path.write_text(text.replace(original, replacement, 1))


def prepare(archive, destination):
    if sha256(archive.read_bytes()).hexdigest() != ARCHIVE_SHA256:
        raise ValueError("The parser integration requires the pinned dav1d 1.5.1 source archive")
    destination.mkdir(parents=True, exist_ok=False)
    subprocess.run(["/usr/bin/tar", "-xf", str(archive), "-C", str(destination)], check=True)
    source = destination / "dav1d-1.5.1"
    replace_exact(source / "src/internal.h", "struct Dav1dContext {\n",
                  "struct Dav1dContext {\n    struct Air14AV1Parser *air14_parser;\n")
    replace_exact(source / "src/obu.h", "ptrdiff_t dav1d_parse_obus(",
                  "int air14_av1_emit_picture(Dav1dContext *c, const Dav1dData *input);\n\n"
                  "ptrdiff_t dav1d_parse_obus(")
    replace_exact(source / "src/obu.c",
                  "    if (c->seq_hdr && c->frame_hdr) {\n        if (c->frame_hdr->show_existing_frame) {",
                  "    if (c->seq_hdr && c->frame_hdr) {\n"
                  "        if (c->air14_parser && (c->frame_hdr->show_existing_frame ||\n"
                  "            c->n_tiles == c->frame_hdr->tiling.cols * c->frame_hdr->tiling.rows)) {\n"
                  "            res = air14_av1_emit_picture(c, in);\n"
                  "            return res < 0 ? res : gb.ptr_end - gb.ptr_start;\n"
                  "        }\n"
                  "        if (c->frame_hdr->show_existing_frame) {")
    replace_exact(source / "src/meson.build", "libdav1d_sources = files(\n",
                  "libdav1d_sources = files(\n    'air14_av1.c',\n")
    shutil.copyfile(HERE / "air14_av1.h", source / "include/dav1d/air14_av1.h")
    shutil.copyfile(HERE / "air14_av1.c", source / "src/air14_av1.c")
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    print(prepare(args.archive.resolve(), args.destination.resolve()))


if __name__ == "__main__":
    main()
