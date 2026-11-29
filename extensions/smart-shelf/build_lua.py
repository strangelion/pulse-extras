"""Build the independent Lua authoring worker from hash-pinned official source."""
from __future__ import annotations
import argparse
import hashlib
import io
from pathlib import Path
import subprocess
import tarfile
import tempfile
import urllib.request

VERSION = "5.4.9"
SHA256 = "2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6"
ROOT = Path(__file__).resolve().parents[2]
NAMES = ("lapi", "lauxlib", "lbaselib", "lcode", "lcorolib", "lctype", "ldebug",
         "ldo", "ldump", "lfunc", "lgc", "llex", "lmathlib", "lmem", "lobject",
         "lopcodes", "lparser", "lstate", "lstring", "lstrlib", "ltable",
         "ltablib", "ltm", "lundump", "lutf8lib", "lvm", "lzio")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--out", required=True, type=Path)
    p.add_argument("--native", action="store_true")
    args = p.parse_args()
    out = args.out.absolute()
    out.parent.mkdir(parents=True, exist_ok=True)
    with urllib.request.urlopen(f"https://www.lua.org/ftp/lua-{VERSION}.tar.gz", timeout=30) as response:
        archive = response.read(2 * 1024 * 1024 + 1)
    if hashlib.sha256(archive).hexdigest() != SHA256:
        raise RuntimeError("Lua source digest mismatch")
    with tempfile.TemporaryDirectory() as temp:
        src = Path(temp)
        with tarfile.open(fileobj=io.BytesIO(archive), mode="r:gz") as tar:
            prefix = f"lua-{VERSION}/src/"
            for member in tar:
                name = member.name.removeprefix(prefix)
                if not member.name.startswith(prefix) or "/" in name:
                    continue
                if not member.isfile() or not name.endswith((".c", ".h")):
                    continue
                if member.size > 1024 * 1024:
                    raise RuntimeError("oversized source member")
                with tar.extractfile(member) as stream:
                    (src / name).write_bytes(stream.read())
        target = [] if args.native else ["-target", "x86_64-windows-gnu"]
        subprocess.run(["zig", "cc", *target, "-O2", "-std=c11", "-I", str(src),
                        str(ROOT / "extensions/smart-shelf/lua_action_worker.c"),
                        *(str(src / (name + ".c")) for name in NAMES),
                        "-o", str(out)], check=True, timeout=180)
        header = (src / "lua.h").read_text(encoding="utf-8")
        start = header.index("Copyright (C)")
        # Preserve the complete upstream header as the notice (including MIT).
        out.with_name("Lua-LICENSE.txt").write_text(header, encoding="utf-8")
        if start < 0:
            raise RuntimeError("missing upstream copyright")


if __name__ == "__main__":
    main()
