"""Collect hash-bound development inputs or stage an official package."""
from __future__ import annotations

import argparse
import json
from pathlib import Path

import package_common as pkg

ROOT = Path(__file__).resolve().parents[1] / "extensions/smart-shelf"
BINARIES = ("pulse_smart_shelf.dll", "pulse-shelf-lua.exe", "Lua-LICENSE.txt")
DOCS = ("AGENTS.md", "ACCEPTANCE.md", "copy-path.lua", "compile_actions.py", "ACTION-SDK.md", "copy-name.shelf-action", "PULSE-SDK-BOUNDARIES.md", "RUNTIME-SDK.md", "pack_runtime.py", "runtime-copy.lua", "RUNTIME-SDK-3.md", "runtime-rpc.lua", "bundle_runtime.py", "SDK-METHOD-REFERENCE.md")
TEMPLATE = "manifest.dev.json"
INVENTORY = "input-inventory.json"
RESERVED = {TEMPLATE, INVENTORY, "manifest.json", "package.json", "candidate.pulse-ext",
            "build-evidence.json", "native-manifest.log", "pack.log", "verify.log"}


def inputs(binaries: Path, root: Path = ROOT):
    members = [(binaries / name, name) for name in BINARIES]
    members.extend((root / name, name) for name in DOCS)
    members.extend(pkg.discover_resources(root / "package_resources",
                                         frozenset((".md", ".lua", ".txt", ".json", ".png", ".svg"))))
    names = [pkg.member_name(name).casefold() for _, name in members]
    if len(set(names)) != len(names) or set(names) & RESERVED:
        raise ValueError("duplicate or reserved input name")
    return members


def collect(binaries: Path, out: Path, root: Path = ROOT):
    members = inputs(binaries, root) + [(root / TEMPLATE, TEMPLATE)]
    if sum(pkg.regular_file(path, pkg.FILE_MAX).st_size for path, _ in members) > 256 * 1024 * 1024:
        raise ValueError("input payload exceeds limit")
    hashes = [(path, name, pkg.sha256(path, pkg.FILE_MAX)) for path, name in members]
    out.mkdir(exist_ok=False)
    records = [pkg.copy_checked(path, out / name, digest) for path, name, digest in hashes]
    evidence = {"schema_version": 1, "members": records,
                "official_package_verified": False, "real_host_accepted": False}
    pkg.write_evidence(out / INVENTORY, evidence)
    return evidence


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binaries", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--collect-inputs", action="store_true")
    parser.add_argument("--pulse", type=Path)
    parser.add_argument("--tool", type=Path)
    args = parser.parse_args()
    binaries, out = args.binaries.absolute(), args.out.absolute()
    if args.collect_inputs:
        result = collect(binaries, out)
    else:
        if args.pulse is None or args.tool is None:
            parser.error("official staging requires --pulse and --tool")
        members = inputs(binaries)
        result = pkg.stage(args.pulse.absolute(), args.tool.absolute(), ROOT / TEMPLATE,
                           out, "strangelion.smart-shelf", members[0][0], members[1:])
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
