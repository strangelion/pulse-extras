"""Create an inert, digest-bound Lua runtime definition. Never execute source."""
from __future__ import annotations
import argparse
import re
import stat
from pathlib import Path

ALLOWED = frozenset(("copy.path", "copy.name", "select.next", "refresh.none", "reveal.path", "search.name"))
MAX_RECORD = 4096


def text(value: str, limit: int) -> str:
    encoded = value.encode("utf-8")
    if not encoded or len(encoded) > limit or any(c < 32 or c == 127 for c in encoded):
        raise ValueError("invalid metadata")
    return value


def assemble(source: bytes, action_id: str, revision: int, title: str,
             description: str, category: str, icon: str, allowed: str,
             worker_sha256: str, sdk: int = 2) -> bytes:
    if not re.fullmatch(r"user\.[a-z0-9_.-]{1,59}", action_id) or ".." in action_id or action_id.endswith("."):
        raise ValueError("invalid stable ID")
    if not 1 <= revision <= 0xFFFFFFFF:
        raise ValueError("invalid revision")
    if icon not in ("copy", "cycle", "refresh", "none"):
        raise ValueError("invalid icon")
    items = allowed.split(",")
    if len(items) != len(set(items)) or not set(items) <= ALLOWED:
        raise ValueError("invalid or duplicate permission")
    if not re.fullmatch(r"[0-9a-f]{64}", worker_sha256):
        raise ValueError("approved worker SHA-256 required")
    if not source or len(source) > MAX_RECORD or b"\0" in source:
        raise ValueError("invalid source size or NUL")
    source.decode("utf-8", errors="strict")
    if source.startswith(b"\x1bLua"):
        raise ValueError("text source required")
    if sdk not in (2, 3):
        raise ValueError("unsupported runtime SDK")
    fields = (f"PULSE-SHELF-LUA/{sdk - 1}", action_id, str(revision), text(title, 64),
              text(description, 128), text(category, 32), icon, allowed, worker_sha256)
    record = ("\n".join(fields) + "\n").encode("utf-8") + source
    if len(record) > MAX_RECORD:
        raise ValueError("definition exceeds 4096 bytes")
    return record


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--id", required=True)
    parser.add_argument("--revision", type=int, default=1)
    parser.add_argument("--title", required=True)
    parser.add_argument("--description", required=True)
    parser.add_argument("--category", default="Tray")
    parser.add_argument("--icon", default="none")
    parser.add_argument("--allow", required=True)
    parser.add_argument("--sdk", type=int, choices=(2, 3), default=2)
    parser.add_argument("--worker-sha256", required=True,
                        help="approved digest from a verified development package inventory")
    args = parser.parse_args()
    info = args.source.lstat()
    if (not stat.S_ISREG(info.st_mode) or getattr(info, "st_file_attributes", 0) & 0x400
            or info.st_size > MAX_RECORD):
        raise ValueError("ordinary bounded source file required")
    with args.source.open("rb") as stream:
        source = stream.read(MAX_RECORD + 1)
    record = assemble(source, args.id, args.revision, args.title, args.description,
                      args.category, args.icon, args.allow, args.worker_sha256, args.sdk)
    if not re.fullmatch(r"[A-Za-z0-9_-]{1,64}\.shelf-action", args.out.name, re.I):
        raise ValueError("portable .shelf-action filename required")
    with args.out.open("xb") as stream:
        stream.write(record)
    print("Inert definition created; review and authorize in Smart Shelf. No script executed.")


if __name__ == "__main__":
    main()
