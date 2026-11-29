"""Build an in-manifest SDK 3 module bundle without executing Lua."""
from __future__ import annotations
import argparse
import re
import stat
from pathlib import Path

MAGIC = b"PULSE-SHELF-BUNDLE/1\n"
LIMIT = 4096


def read_source(path: Path) -> bytes:
    info = path.lstat()
    if (not stat.S_ISREG(info.st_mode) or getattr(info, "st_file_attributes", 0) & 0x400
            or info.st_size > LIMIT):
        raise ValueError("ordinary bounded source file required")
    with path.open("rb") as stream:
        return stream.read(LIMIT + 1)


def assemble(entry: bytes, modules: list[tuple[str, bytes]]) -> bytes:
    if len(modules) > 8:
        raise ValueError("too many modules")
    names = set()
    parts = [MAGIC]
    for name, source in [*modules, ("entry", entry)]:
        if not re.fullmatch(r"[a-z][a-z0-9_]{0,47}", name) or name in names:
            raise ValueError("invalid or duplicate module name")
        names.add(name)
        if not source or len(source) > LIMIT or b"\0" in source or source.startswith(b"\x1b"):
            raise ValueError("ordinary Lua text required")
        source.decode("utf-8", errors="strict")
        parts.extend((f"{name} {len(source)}\n".encode("ascii"), source))
        if name != "entry":
            parts.append(b"\n")
    bundle = b"".join(parts)
    if len(bundle) > LIMIT:
        raise ValueError("bundle exceeds source cap; manifest metadata also counts toward record cap")
    return bundle


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--entry", type=Path, required=True)
    parser.add_argument("--module", action="append", default=[], metavar="NAME=PATH")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    modules = []
    for item in args.module:
        name, separator, path = item.partition("=")
        if not separator or name == "entry":
            raise ValueError("module must be NAME=PATH; entry is reserved")
        modules.append((name, read_source(Path(path))))
    bundle = assemble(read_source(args.entry), modules)
    with args.out.open("xb") as stream:
        stream.write(bundle)


if __name__ == "__main__":
    main()
