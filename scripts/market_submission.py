"""Prepare official registry metadata from an immutable, public signed Release.

Legacy alias creation is explicitly authorized by a protected workflow job.
No private key, rebuild, official repository write, or automatic PR.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tomllib
import zipfile
from unittest.mock import patch

import package_common as common
import release_workflow as release

ROOT = release.ROOT
LABELS = {
    "companion": ("桌宠增强包", "Pulse Companion", "桌寵增強包",
                  "原生桌宠运行管理、动画和资源导入。", "Native desktop pet management, animation and resource imports.",
                  "原生桌寵執行管理、動畫和資源匯入。", "tools", "puzzle", "#A77550"),
    "vcs": ("版本控制增强包", "Pulse VCS", "版本控制增強包",
            "在 Pulse 中查看和管理版本控制工作区。", "Inspect and manage version control workspaces in Pulse.",
            "在 Pulse 中查看和管理版本控制工作區。", "tools", "git", "#475569"),
    "share": ("文件共享增强包", "Pulse Share", "檔案共享增強包",
              "配对设备之间共享文件与可选内容。", "Share files and optional content between paired devices.",
              "配對裝置之間共享檔案與可選內容。", "tools", "cloud", "#2563EB"),
    "smart-shelf": ("智能暂存架", "Pulse Smart Shelf", "智慧暫存架",
                    "提供暂存区上下文动作与可配置操作入口。", "Context-sensitive staging actions and configurable action surfaces.",
                    "提供暫存區上下文動作與可設定操作入口。", "tools", "puzzle", "#7C3AED"),
}


def selections(request):
    items = release.plan(request, "dry-run")
    for item in items:
        if item["product"] not in LABELS or not re.fullmatch(r"(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})", item["version"]):
            raise ValueError("market requires a reviewed product and numeric MAJOR.MINOR.PATCH")
    return items


def get_release(repo, tag):
    entries = release.gh_pages(f"repos/{repo}/releases?per_page=100")
    matches = [entry for entry in entries if entry["tag_name"] == tag]
    if len(matches) != 1 or matches[0]["draft"] or matches[0]["prerelease"]:
        raise ValueError("expected one public stable release: " + tag)
    return matches[0]


def asset_map(entry):
    assets = {}
    for asset in entry["assets"]:
        name = asset["name"]
        if (not re.fullmatch(r"[A-Za-z0-9._-]{1,128}", name) or name in {".", ".."}
                or name in assets or not re.fullmatch(r"sha256:[0-9a-f]{64}", asset.get("digest") or "")
                or not 0 < asset["size"] <= common.ARCHIVE_MAX):
            raise ValueError("invalid or missing release asset digest/size")
        assets[name] = asset
    return assets


def download(repo, entry, directory):
    assets = asset_map(entry)
    directory.mkdir(parents=True, exist_ok=False)
    release.run("gh", "release", "download", entry["tag_name"], "--repo", repo,
                "--dir", str(directory), timeout=600)
    if {path.name for path in directory.iterdir()} != set(assets):
        raise ValueError("downloaded asset names differ")
    for name, asset in assets.items():
        path = directory / name
        if common.regular_file(path, common.ARCHIVE_MAX).st_size != asset["size"] or "sha256:" + common.sha256(path) != asset["digest"]:
            raise ValueError("release asset bytes differ: " + name)
    return assets


def source_commit(tag):
    return release.capture("git", "rev-parse", "--verify", f"refs/tags/{tag}^{{commit}}")


def localized(zh, en, tw):
    return {"zh": zh, "en": en, "tw": tw}


def metadata(item, directory, entry, repo, revision):
    publisher = common.read_evidence(directory / "publisher.json")
    pin = tomllib.loads(release.capture("git", "show", revision + ":sdk/publisher.toml"))
    if (publisher.get("id") != pin["fingerprint"] or publisher.get("name") != pin["name"]
            or publisher.get("official") is not None
            or hashlib.sha256(bytes.fromhex(publisher["publicKey"])).hexdigest() != publisher["id"]):
        raise ValueError("publisher differs from reviewed source key")
    receipt = common.read_evidence(directory / "stable-acceptance.json")
    if (receipt.get("source_revision") != revision or receipt.get("version") != item["version"]
            or receipt.get("product") != item["product"]
            or receipt.get("asset_sha256") != common.sha256(directory / item["asset"])):
        raise ValueError("stable acceptance receipt does not bind release")
    pin_sdk = tomllib.loads(release.capture("git", "show", revision + ":sdk/upstream.toml"))
    host = pin_sdk["pulse_source_version"]
    tested = receipt["host_version"]
    if not re.fullmatch(r"\d+\.\d+\.\d+", tested):
        raise ValueError("review tested host version before market submission")
    host = max(host, tested, key=lambda value: tuple(map(int, value.split("."))))
    with zipfile.ZipFile(directory / item["asset"]) as archive:
        raw = archive.read("manifest.json")
    if raw != (directory / "manifest.json").read_bytes():
        raise ValueError("standalone manifest differs from archive")
    manifest = json.loads(raw)
    extension_id = release.package.PRODUCTS[item["product"]]["id"]
    if manifest["id"] != extension_id:
        raise ValueError("unexpected extension identity")
    def sidecar(name):
        path = directory / name
        return {"url": f"https://github.com/{repo}/releases/download/{item['tag']}/{name}",
                "size": path.stat().st_size, "sha256": common.sha256(path)}
    zh, en, tw, sz, se, st, category, glyph, color = LABELS[item["product"]]
    entry_version = {
        "version": item["version"], "released": entry["published_at"][:10],
        "minPulse": host, "sdkPreview": pin_sdk["sdk_preview"],
        "manifestSha256": hashlib.sha256(raw).hexdigest(), "resources": manifest["resources"],
        "package": sidecar(item["asset"]),
        "signature": sidecar(item["asset"].removesuffix(".pulse-ext") + ".sig.json"),
        "notes": localized("正式签名发行版本。", "Publisher-signed stable release.", "正式簽章發行版本。"),
    }
    return publisher, {
        "formatVersion": 1, "id": extension_id, "publisher": publisher["id"],
        "name": localized(zh, en, tw), "summary": localized(sz, se, st),
        "description": localized(sz, se, st), "category": category,
        "icon": {"glyph": glyph, "color": color}, "license": "AGPL-3.0-only",
        "source": f"https://github.com/{repo}", "versions": [entry_version],
    }


def merge_entry(existing, proposed):
    if existing["id"] != proposed["id"] or existing["publisher"] != proposed["publisher"]:
        raise ValueError("existing official identity differs")
    new = proposed["versions"][0]
    versions = {version["version"]: version for version in existing["versions"]}
    if new["version"] in versions and versions[new["version"]] != new:
        raise ValueError("never replace an existing official version")
    versions[new["version"]] = new
    if len(versions) > 20:
        raise ValueError("review catalog history limit manually")
    return {**existing, "versions": sorted(versions.values(),
            key=lambda v: tuple(map(int, v["version"].split("."))), reverse=True)}


def stage_catalog(registry, publisher, extension, output):
    relative = [Path("publishers") / (publisher["id"] + ".json"),
                Path("extensions") / extension["id"] / "extension.json"]
    for path, value in zip(relative, (publisher, extension)):
        dest = registry / path
        if dest.exists():
            previous = common.read_evidence(dest)
            if path == relative[0]:
                if previous != value:
                    raise ValueError("existing publisher registration differs")
            else:
                value = merge_entry(previous, value)
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        target = output / path
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(dest, target)


def validate_local(registry, directory, publisher, extension):
    sys.path.insert(0, str(registry / "tools"))
    catalog = importlib.import_module("catalog")
    publishers = catalog.load_publishers()
    extensions = catalog.load_extensions(publishers)
    registered = next(x for x in extensions if x["id"] == extension["id"])
    version = extension["versions"][0]
    if registered["publisher"] != publisher["id"]:
        raise ValueError("registered publisher differs")
    assets = {version[k]["url"]: directory / version[k]["url"].rsplit("/", 1)[-1]
              for k in ("package", "signature")}
    def local_fetch(url, limit):
        path = assets[url]
        common.regular_file(path, limit)
        return path.read_bytes()
    with patch.object(catalog, "fetch", side_effect=local_fetch):
        catalog.check_download(registered, version, publishers)


def sync_registry_data(registry, data):
    # Use reviewed executable tools, but current official JSON history.
    for name, pattern in (("publishers", "*.json"), ("extensions", "*/extension.json")):
        target = registry / name
        source = data / name
        if not source.is_dir() or source.is_symlink():
            raise ValueError("missing current registry metadata")
        shutil.rmtree(target)
        target.mkdir()
        for path in sorted(source.glob(pattern)):
            common.regular_file(path, 1024 * 1024)
            dest = target / path.relative_to(source)
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, dest)


def prepare_one(item, repo, registry, out, migrating):
    tag = item["tag"]
    legacy = f"{item['product']}/v{item['version']}"
    entry = get_release(repo, legacy if migrating else tag)
    revision = source_commit(entry["tag_name"])
    work = ROOT / ".local/market-download" / item["product"]
    assets = download(repo, entry, work)
    publisher, extension = metadata(item, work, entry, repo, revision)
    # Preserve the original publication date for a legacy alias on later runs.
    if not migrating and "Market-compatible alias of " in (entry.get("body") or ""):
        old = get_release(repo, legacy)
        if source_commit(legacy) != revision or asset_map(old).keys() != assets.keys() or any(
                (asset_map(old)[name]["size"], asset_map(old)[name]["digest"]) !=
                (assets[name]["size"], assets[name]["digest"]) for name in assets):
            raise ValueError("alias differs from original release")
        extension["versions"][0]["released"] = old["published_at"][:10]
    stage_catalog(registry, publisher, extension, out)
    validate_local(registry, work, publisher, extension)
    if migrating:
        if any(e["tag_name"] == tag for e in release.gh_pages(f"repos/{repo}/releases?per_page=100")) or any(
                t["name"] == tag for t in release.gh_pages(f"repos/{repo}/tags?per_page=100")):
            raise ValueError("alias tag/release already exists; use prepare or review retained draft")
        notes = (entry.get("body") or "") + f"\n\nMarket-compatible alias of {legacy}; all assets unchanged.\n"
        release.run("gh", "release", "create", tag, *(str(work / name) for name in sorted(assets)),
                    "--repo", repo, "--target", revision, "--draft", "--latest=false",
                    "--title", f"{item['product']} {item['version']} (market-compatible)", "--notes", notes)
        draft = next(e for e in release.gh_pages(f"repos/{repo}/releases?per_page=100") if e["tag_name"] == tag)
        uploaded = asset_map(draft)
        if (not draft["draft"] or draft["prerelease"] or draft["target_commitish"] != revision
                or set(uploaded) != set(assets) or any(
                    (uploaded[n]["size"], uploaded[n]["digest"]) != (assets[n]["size"], assets[n]["digest"]) for n in assets)):
            raise ValueError("alias draft failed verification; retained for review")
        release.run("gh", "release", "edit", tag, "--repo", repo, "--draft=false", "--latest=false")
    return extension["id"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mode", required=True, choices=["prepare", "migrate-legacy"])
    parser.add_argument("--registry", type=Path, required=True)
    parser.add_argument("--registry-data", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    release.source_revision()
    repo = release.repository()
    if json.loads(release.capture("gh", "api", f"repos/{repo}"))["private"]:
        raise ValueError("public source repository required")
    items = selections(os.environ["MARKET_REQUEST"])
    migrating = args.mode == "migrate-legacy"
    if migrating and len(items) != 1:
        raise ValueError("legacy migration requires exactly one stable product")
    registry = args.registry.resolve(strict=True)
    sync_registry_data(registry, args.registry_data.resolve(strict=True))
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    ids = [prepare_one(item, repo, registry, out, migrating) for item in items]
    only = [arg for extension_id in ids for arg in ("--only", extension_id)]
    release.run(sys.executable, str(registry / "tools/catalog.py"), "validate", "--download",
                *only, cwd=registry, timeout=1800)
    print("Verified public market submission files: " + str(out))


if __name__ == "__main__":
    main()
