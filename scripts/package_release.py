#!/usr/bin/env python3
"""Package a Pulse extension release candidate with the pinned official tool.

Explicit local or manual-release workflow invocation: the official author tool remains
authoritative for manifest generation, archive layout and verification.
This script declares each product's package contents, binds every input by
digest, renames the verified archive to its release asset name and writes
evidence. It performs no signing, publication, registry or host install, and
ordinary regression CI never runs it (see docs/release.md).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path

import package_common
import release_registry

ROOT = Path(__file__).resolve().parents[1]

# Discover only explicitly declared release products, never test packages.
PRODUCTS = release_registry.discover(ROOT)

_VERSION = re.compile(
    r"(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)"
    r"(?:-(?:0|[1-9]\d*|\d*[A-Za-z-][0-9A-Za-z-]*)"
    r"(?:\.(?:0|[1-9]\d*|\d*[A-Za-z-][0-9A-Za-z-]*))*)?"
    r"(?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?"
)


def parse_version(text: str) -> str:
    """Accept a strict SemVer 2.0.0 string; no prefix, padding or whitespace."""
    if not isinstance(text, str) or not _VERSION.fullmatch(text):
        raise ValueError("invalid SemVer version: " + repr(text))
    return text


def asset_name(extension_id: str, version: str) -> str:
    return f"{extension_id}-{parse_version(version)}.pulse-ext"


def plan(extension: str, artifacts: Path):
    """Resolve declared inputs under one artifact directory, failing early."""
    product = PRODUCTS.get(extension)
    if product is None:
        raise ValueError("unknown extension: " + extension)
    template = ROOT / product["template"]
    if not template.is_file():
        raise ValueError("missing manifest template: " + str(template))
    library = artifacts / product["library"]
    # Reviewed authoring files come directly from the clean source checkout;
    # only the DLL, worker and upstream notice come from build outputs.
    members = [(template.parent / name if product["build_profile"] == "smart-shelf"
                and name in release_registry.SHELF_DOCS else artifacts / name, name)
               for name in product["members"]]
    missing = [str(path) for path in (library, *(item[0] for item in members)) if not path.is_file()]
    if missing:
        raise ValueError(
            "missing build output(s): " + ", ".join(missing)
            + "; build with: " + "; ".join(product["build"]))
    for member, name in members if product["build_profile"] == "companion" else ():
        if name in release_registry.COMPANION_NOTICES:
            if package_common.sha256(member, 1024 * 1024) != release_registry.COMPANION_NOTICES[name]:
                raise ValueError("pinned libwebp notice mismatch: " + name)
            continue
        digest = package_common.sha256(member, package_common.FILE_MAX)
        if digest.encode("ascii") not in library.read_bytes():
            option = ("-Dcompanion-helper-sha256=" if member.suffix == ".exe"
                      else "-Dcompanion-runtime-sha256=")
            raise ValueError(
                f"{library.name} was not built against {member.name} "
                f"(sha256 {digest}); rebuild with {option}{digest} "
                "and the other digest option as scripts/companion_host_smoke.py does")
    if product["build_profile"] == "smart-shelf":
        for path in (library, *(item[0] for item in members)):
            package_common.regular_file(path, package_common.FILE_MAX)
        notice = artifacts / "Lua-LICENSE.txt"
        package_common.regular_file(notice, 1024 * 1024)
        text = notice.read_text(encoding="utf-8")
        if "Copyright (C)" not in text or "Permission is hereby granted" not in text:
            raise ValueError("missing Lua copyright or MIT license notice")
    if product["build_profile"] == "share":
        package_common.regular_file(library, package_common.FILE_MAX)
        dll = library.read_bytes()
        # The Pulse adapter authenticates the desktop executable, which in
        # turn authenticates the four helpers it actually launches.
        desktop = artifacts / "pulse-share-desktop.exe"
        desktop_digest = package_common.sha256(desktop, package_common.FILE_MAX)
        if desktop_digest.encode("ascii") not in dll:
            raise ValueError(
                f"{library.name} was not built against {desktop.name}; "
                "rebuild both with zig build share-dev")
        desktop_bytes = desktop.read_bytes()
        for key in release_registry.SHARE_HELPERS:
            helper = artifacts / f"pulse-share-{key}.exe"
            digest = package_common.sha256(helper, package_common.FILE_MAX)
            if digest.encode("ascii") not in desktop_bytes:
                raise ValueError(
                    f"{desktop.name} was not built against {helper.name}; "
                    f"rebuild with -Dshare-{key}-sha256={digest}")
        for name in release_registry.SHARE_MEMBERS:
            if not name.endswith("-notices.txt"):
                continue
            notice = artifacts / name
            package_common.regular_file(notice, 4 * 1024 * 1024)
            if not notice.read_text(encoding="utf-8").strip():
                raise ValueError("empty Share dependency notices: " + name)
    return {
        "id": product["id"],
        "versioned_id": product["id"],
        "template": template,
        "library": library,
        "members": members,
    }


def git(*args: str) -> str:
    result = subprocess.run(["git", *args], cwd=ROOT, check=True, capture_output=True,
                            text=True, encoding="utf-8", timeout=60)
    return result.stdout.strip()


def package(args) -> Path:
    version = parse_version(args.version)
    inputs = plan(args.extension, args.artifacts.resolve())
    pulse = args.pulse.resolve(strict=True)
    tool = (args.sdk_root.resolve() / "tools" / "extensions" / "pulse_ext.py").resolve(strict=True)
    out = args.out.resolve()
    if out.exists():
        raise ValueError("output directory already exists: " + str(out))
    if git("status", "--porcelain", "--untracked-files=normal"):
        raise ValueError("release packaging requires a clean source tree")
    revision = git("rev-parse", "HEAD")
    zig_version = (ROOT / ".zig-version").read_text(encoding="utf-8").strip()
    evidence = package_common.stage(
        pulse, tool, inputs["template"], out / "stage", inputs["id"],
        inputs["library"], inputs["members"])
    asset = asset_name(inputs["id"], version)
    archive = out / asset
    (out / "stage" / "candidate.pulse-ext").rename(archive)
    if package_common.sha256(archive) != evidence["package_sha256"]:
        raise RuntimeError("renamed archive digest changed")
    release = {
        "schema_version": 1,
        "extension_id": inputs["id"],
        "version": version,
        "asset": asset,
        "asset_sha256": evidence["package_sha256"],
        "manifest_sha256": evidence["manifest_sha256"],
        "source_revision": revision,
        "source_dirty": False,
        "zig_version": zig_version,
        "sdk_pin_sha256": package_common.sha256(ROOT / "sdk" / "upstream.toml",
                                                package_common.EVIDENCE_MAX),
        "host_sha256": evidence["host_sha256"],
        "author_sha256": evidence["author_sha256"],
        "template_sha256": evidence["template_sha256"],
        "descriptor_sha256": package_common.sha256(ROOT / PRODUCTS[args.extension]["descriptor"],
                                                   package_common.EVIDENCE_MAX),
        "library": evidence["library"],
        "members": evidence["members"],
        "official_verified": evidence["verified"],
        "signed": False,
        "published": False,
        "real_host_accepted": False,
    }
    package_common.write_evidence(out / "release-evidence.json", release)
    (out / "SHA256SUMS.txt").write_text(
        f"{evidence['package_sha256']}  {asset}\n"
        f"{evidence['manifest_sha256']}  stage/manifest.json\n",
        encoding="utf-8")
    return archive


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--extension", required=True, choices=sorted(PRODUCTS))
    parser.add_argument("--version", required=True, help="release SemVer, e.g. 0.1.0")
    parser.add_argument("--pulse", required=True, type=Path, help="trusted Pulse host executable")
    parser.add_argument("--sdk-root", required=True, type=Path,
                        help="SDK root containing tools/extensions/pulse_ext.py")
    parser.add_argument("--artifacts", type=Path, default=ROOT / "zig-out" / "bin",
                        help="directory holding the freshly built binaries")
    parser.add_argument("--out", required=True, type=Path,
                        help="fresh output directory; never overwritten")
    parser.add_argument("--dry-run", action="store_true",
                        help="validate declarations and print the plan without packaging")
    args = parser.parse_args(argv)
    try:
        if args.dry_run:
            version = parse_version(args.version)
            inputs = plan(args.extension, args.artifacts.resolve())
            print(json.dumps({
                "extension_id": inputs["id"],
                "version": version,
                "asset": asset_name(inputs["id"], version),
                "template": str(inputs["template"]),
                "library": str(inputs["library"]),
                "members": [name for _, name in inputs["members"]],
                "out": str(args.out),
                "dry_run": True,
            }, indent=2))
            return 0
        print(package(args))
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as exc:
        print(f"Release packaging failed: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
