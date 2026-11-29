"""Stage a fresh development package using the existing official author tool."""
from __future__ import annotations
import argparse
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import package_common as pkg


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("pulse", "tool", "binaries", "out"):
        parser.add_argument("--" + name, required=True, type=Path)
    args = parser.parse_args()
    root = ROOT / "extensions/smart-shelf"
    binaries = args.binaries.absolute()
    members = [(binaries / name, name) for name in ("pulse-shelf-lua.exe", "Lua-LICENSE.txt")]
    members.extend((root / name, name) for name in ("AGENTS.md", "copy-path.lua", "ACCEPTANCE.md", "compile_actions.py"))
    result = pkg.stage(args.pulse.absolute(), args.tool.absolute(),
                       root / "manifest.dev.json", args.out.absolute(),
                       "strangelion.smart-shelf", binaries / "pulse_smart_shelf.dll", members)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
