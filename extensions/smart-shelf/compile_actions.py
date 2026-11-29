"""Compile reviewed Lua files in a local directory to inert Smart Shelf bindings.

No automatic execution in Pulse; output can be imported into a chosen slot.
The helper executable must be explicitly selected and SHA-256 approved.
"""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import re
import stat
import subprocess

MAX_ACTIONS = 32
MAX_SOURCE = 64 * 1024
MAX_WORKER = 64 * 1024 * 1024
IDS = (b"shelf.copy_path", b"shelf.select_next", b"shelf.refresh")
NAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9_-]{0,63}\.lua", re.ASCII)


def ordinary(path: Path, *, directory=False):
    info = path.lstat()
    if getattr(info, "st_file_attributes", 0) & getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0):
        raise ValueError(f"reparse point not accepted: {path.name}")
    if not (stat.S_ISDIR(info.st_mode) if directory else stat.S_ISREG(info.st_mode)):
        raise ValueError(f"not an ordinary {'directory' if directory else 'file'}: {path.name}")
    return info


def local_directory(path: Path):
    path = path.absolute()
    if not path.is_absolute() or (path.drive and not re.fullmatch(r"[A-Za-z]:", path.drive)):
        raise ValueError("local absolute directory required")
    for part in reversed((path, *path.parents)):
        ordinary(part, directory=True)
    return path


def read_bounded(path: Path, limit: int) -> bytes:
    before = ordinary(path)
    if before.st_size > limit:
        raise ValueError(f"oversized file: {path.name}")
    with path.open("rb") as stream:
        data = stream.read(limit + 1)
    after = ordinary(path)
    if len(data) > limit or len(data) != before.st_size or (
            before.st_dev, before.st_ino, before.st_size, before.st_mtime_ns
    ) != (after.st_dev, after.st_ino, after.st_size, after.st_mtime_ns):
        raise ValueError(f"file changed while reading: {path.name}")
    return data


def discover(root: Path) -> list[Path]:
    root = local_directory(root)
    result = []
    seen = set()
    for path in root.iterdir():
        if path.suffix.lower() != ".lua":
            continue
        if not NAME.fullmatch(path.name):
            raise ValueError(f"unsupported action filename: {path.name}")
        ordinary(path)
        key = path.stem.casefold()
        if key in seen or len(result) >= MAX_ACTIONS:
            raise ValueError("duplicate or too many actions")
        seen.add(key)
        result.append(path)
    return sorted(result, key=lambda item: item.name.casefold())


def validated_plan(data: bytes) -> bytes:
    for action in IDS:
        canonical = b"PULSE-SHELF-ACTION/1\n" + action + b"\n"
        if data in (canonical, canonical.replace(b"\n", b"\r\n")):
            return canonical
    raise ValueError("worker returned invalid or unsupported action binding")


def compile_directory(root: Path, worker: Path, digest: str, out: Path) -> int:
    if not re.fullmatch(r"[a-fA-F0-9]{64}", digest):
        raise ValueError("explicit SHA-256 approval required")
    worker = worker.absolute()
    local_directory(worker.parent)
    expected = digest.lower()
    if hashlib.sha256(read_bounded(worker, MAX_WORKER)).hexdigest() != expected:
        raise ValueError("worker digest mismatch")
    out = out.absolute()
    local_directory(out.parent)
    if out.exists() or out.is_symlink():
        raise ValueError("output must be a fresh directory")
    plans = []
    for path in discover(root):
        source = read_bounded(path, MAX_SOURCE)
        # Reviewed worker only; recheck the approved image before every launch.
        if hashlib.sha256(read_bounded(worker, MAX_WORKER)).hexdigest() != expected:
            raise ValueError("worker changed")
        result = subprocess.run([str(worker)], input=source, capture_output=True,
                                cwd=worker.parent, timeout=5, check=False)
        if result.returncode != 0:
            raise ValueError(f"action compilation failed: {path.name}")
        plans.append((path.stem + ".shelf-action", validated_plan(result.stdout)))
    # No partial output on script/compiler rejection. Never overwrite.
    out.mkdir(exist_ok=False)
    for name, data in plans:
        with (out / name).open("xb") as stream:
            stream.write(data)
    return len(plans)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("actions", "worker", "out"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--sha256", required=True)
    args = parser.parse_args()
    try:
        count = compile_directory(args.actions, args.worker, args.sha256, args.out)
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        parser.exit(1, f"{exc}\n")
    print(f"Compiled {count} inert action bindings; no action executed.")


if __name__ == "__main__":
    main()
