#!/usr/bin/env python3
"""Exercise the production DDI power hook, with optional matching Tahoe donor verification."""
from pathlib import Path
import hashlib
import re
import subprocess
import sys
from tempfile import TemporaryDirectory

root = Path(__file__).resolve().parents[1]
source = (root / "WhateverXe/kern_xe.cpp").read_text()
reference = re.search(r"bool XE::adlnPowerReference\(.*?\n\}", source, re.S).group()
put_ddi = re.search(r"void XE::wrapAlderLakeNPowerPutDDI\([^\n]+", source).group()
registration = source[source.index("bool XE::processDisplay13Framebuffer("):source.index("const char *clockSymbols[]", source.index("bool XE::processDisplay13Framebuffer("))]
assert "{symbols[4],wrapAlderLakeNPowerPutDDI,orgAlderLakeNPowerReferences[4]}" in registration
assert "display13NativeEmptyHDMIPutReady=display13FBPowerReferencesReady && emptyDDIPutKnown" in registration
assert "fixedHDMI &&\n        Display13Power::nativeEmptyDDIPutKnown" in registration
fixture = (root / "tests/display13_hdmi_power_fixture.cpp").read_text()
arguments = []
if len(sys.argv) == 2:
    donor = Path(sys.argv[1]).resolve()
    assert hashlib.sha256(donor.read_bytes()).hexdigest() in {
        "c004fc1ac9ee4157e2e12736f40fa6639bde025a279326beeb9dd48c9b445731",
        "115a4616e862228a8c82df6e52ba41ac02b9750f116352ff3575aadcc950888e",
    }
    arguments.append(str(donor))
with TemporaryDirectory(prefix="d13-hdmi-power-") as tmp:
    directory = Path(tmp)
    test = directory / "test"
    cpp = directory / "test.cpp"
    cpp.write_text(fixture.replace("// PRODUCTION_WRAPPERS", reference + "\n" + put_ddi))
    subprocess.run(["clang++", "-std=c++17", "-O1", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=all", "-I", str(root / "WhateverXe"),
                    str(cpp), "-o", str(test)], check=True)
    subprocess.run([str(test), *arguments], check=True)
