"""Execute the exact donor's timeout entry with modeled scheduler and queue objects."""

from hashlib import sha256
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

root = Path(__file__).resolve().parents[1]
source = (root / "WhateverXe/kern_xe.cpp").read_text()
donor = Path(sys.argv[1]).resolve()
assert sha256(donor.read_bytes()).hexdigest() == (
    "6c8ab6cce50b9529679ee4fdf5b1c37d091677d945076f41cb4b7f8196c51449"
)
entry = source[source.index("TGLRecovery::GetActiveContexts tglRecoveryHostContexts"):
               source.index("TGLRecovery::EndReset tglReplayEndReset")]
policy = source[source.index("const bool renderTimeoutRequested ="):
                source.index("const bool replayTailRequested=")]
assert "&& renderTimeoutSafe;" in source
contract = (root / "WhateverXe/kern_tgl_recovery_channel.hpp").read_text()
fixture = (root / "tests/tgl_render_timeout_fixture.inc").read_text()

with TemporaryDirectory(prefix="tgl-render-timeout-") as directory:
    tmp = Path(directory)
    harness = tmp / "timeout.cpp"
    harness.write_text(fixture.replace("// ENTRY", entry).replace("// POLICY", policy))
    binary = tmp / "test"
    for implementation in ("production", "ignore_active_item"):
        text = contract
        if implementation == "ignore_active_item":
            expression = "result.active.currentUnfinished &&"
            assert text.count(expression) == 1
            text = text.replace(expression, "result.active.unfinished &&")
        (tmp / "kern_tgl_recovery_channel.hpp").write_text(text)
        subprocess.run(["clang++", "-std=c++17", "-O1", "-g", "-fsanitize=address,undefined",
                        "-fno-omit-frame-pointer", "-I", str(root / "WhateverXe"),
                        str(harness), "-o", str(binary)], check=True)
        run = subprocess.run([str(binary), str(donor)], capture_output=True, text=True)
        if implementation == "production":
            assert run.returncode == 0, run.stdout + run.stderr
            print(run.stdout, end="")
        else:
            assert run.returncode != 0 and "retired_current_item" in run.stderr, run.stderr
            print("Caught an incorrectly selected active context with a retired current item.")
