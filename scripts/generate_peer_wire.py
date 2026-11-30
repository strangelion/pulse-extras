"""Keep the CRT-free Zig peer wire constants in sync with the C protocol."""
from pathlib import Path
import argparse
import re

root = Path(__file__).resolve().parents[1] / "shared/process"
source = root / "sdk_peer_protocol.h"
target = root / "sdk_peer_wire.zig"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--check", action="store_true")
args = parser.parse_args()
fields = re.findall(r"^#define PULSE_PEER_(\w+) (\d+)u$", source.read_text(encoding="utf-8"), re.M)
if len(fields) < 16 or len({name for name, _ in fields}) != len(fields):
    raise SystemExit("invalid peer protocol constants")
expected = "// Generated from sdk_peer_protocol.h; do not edit.\n"
expected += "".join(f"pub const {name.lower()}: u32 = {value};\n" for name, value in fields)
if args.check:
    if target.read_text(encoding="utf-8") != expected:
        raise SystemExit("peer protocol constants are stale")
else:
    target.write_text(expected, encoding="utf-8", newline="\n")
