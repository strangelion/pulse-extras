"""Create an inert, digest-bound Lua runtime definition. Never execute source."""
from __future__ import annotations
import argparse
import re
import stat
from pathlib import Path

ALLOWED = frozenset(("copy.path", "copy.name", "select.next", "refresh.none", "reveal.path", "search.name", "island.widget"))
SDK3_CAPABILITIES = frozenset(("storage.session", "events.tray", "storage.persist", "commands.register", "ui.panel", "ui.settings", "ui.statusbar", "ui.data", "file.read", "preview.register", "columns.register", "badges.register", "vfs.mount", "vfs.write", "island.widget"))
MAX_RECORD = 4096
RISK_TOKENS = ("os.execute", "io.popen", "io.open", "loadfile", "dofile", "package.loadlib", "ffi.", "debug.", "getfenv", "setfenv", "rawset", "loadstring", "string.dump", "string.char(", "while true", "http://", "https://", "password", "secret", "appdata", "system32")


def scan_risks(source: bytes, permissions: list[str]) -> list[str]:
    findings: list[str] = []
    for p in permissions:
        if p.startswith("network.https."):
            findings.append(f"high-risk permission: {p}")
        elif p in ("vfs.write", "file.read", "storage.persist") or p.startswith("peer."):
            findings.append(f"elevated permission: {p}")
    lower = source.decode("utf-8", errors="ignore").lower()
    for tok in RISK_TOKENS:
        if tok in lower:
            findings.append(f"suspicious token in source: {tok}")
    return findings


def network_permission(item: str) -> bool:
    prefix = "network.https."
    if not item.startswith(prefix):
        return False
    host = item[len(prefix):]
    labels = host.split(".")
    return (3 <= len(host) <= 96 and len(labels) >= 2
            and all(re.fullmatch(r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?", label) for label in labels)
            and any("a" <= c <= "z" for c in labels[-1]))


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
    admitted = ALLOWED | SDK3_CAPABILITIES if sdk == 3 else ALLOWED
    network = [item for item in items if sdk == 3 and network_permission(item)]
    listeners = [item for item in items if sdk == 3 and re.fullmatch(r"peer\.listen\.[a-z][a-z0-9_]{0,31}", item)]
    peers = [item for item in items if sdk == 3 and re.fullmatch(r"peer\.connect\.[a-z][a-z0-9_]{0,31}", item)]
    if (len(items) != len(set(items)) or len(network) > 1 or len(listeners) > 1 or len(peers) > 1
            or ("vfs.write" in items and "vfs.mount" not in items)
            or not set(items) <= admitted | set(network) | set(listeners) | set(peers)):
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
    warnings = scan_risks(source, args.allow.split(","))
    if warnings:
        print("RISK WARNING (will also be flagged before authorization in Smart Shelf):")
        for item in warnings:
            print(f"  - {item}")
    with args.out.open("xb") as stream:
        stream.write(record)
    print("Inert definition created; review and authorize in Smart Shelf. No script executed.")


if __name__ == "__main__":
    main()
