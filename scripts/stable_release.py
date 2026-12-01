"""Promote a successful exact-source candidate; never rebuild tested bytes."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import sys
import subprocess
import zipfile

import release_workflow as release
import package_common as common
import environment_signing as signing

ROOT = release.ROOT
MODES = {"draft-stable", "publish-stable"}


def validate_run(run: dict, workflow: dict, repo: str, revision: str) -> str:
    if (run.get("workflow_id") != workflow.get("id")
            or workflow.get("path") != ".github/workflows/release.yml"
            or run.get("event") != "workflow_dispatch"
            or run.get("status") != "completed" or run.get("conclusion") != "success"
            or run.get("head_branch") != "main"
            or (run.get("head_repository") or {}).get("full_name") != repo):
        raise ValueError("candidate must be a successful Extension release run on main")
    return release.promotion_source(run.get("head_sha"), revision)


def stable_request(value: str) -> tuple[str, str]:
    match = re.fullmatch(r"run=([1-9][0-9]{0,19})\s*,\s*host=([0-9]+\.[0-9]+\.[0-9]+(?:\.[0-9]+)?)", value.strip())
    if not match or len(match[2]) > 32:
        raise ValueError("stable request must be run=<candidate ID>,host=<actual tested Pulse version>")
    return match[1], match[2]


def candidate_hashes(output: Path) -> dict:
    result = {}
    for directory in sorted(output.iterdir()):
        if (directory.name not in release.package.PRODUCTS or not directory.is_dir()
                or directory.is_symlink()):
            raise ValueError("unexpected candidate product")
        evidence = common.read_evidence(directory / "release-evidence.json")
        item = release.plan(f"{directory.name}={evidence['version']}", "dry-run")[0]
        result[directory.name] = common.sha256(directory / item["asset"])
    if not result:
        raise ValueError("no candidate packages")
    return result


def prepare(output: Path, revision: str, run_id: str, hashes: dict,
            host: str, reference: str, actor: str, *,
            promotion_revision: str | None = None) -> tuple[list[dict], dict]:
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(?:\.[0-9]+)?", host) or len(host) > 32:
        raise ValueError("record the actual tested Pulse host version")
    if not reference.strip() or len(reference) > 4000 or not actor:
        raise ValueError("record acceptance evidence reference and actor")
    if {path.name for path in output.iterdir()} != set(hashes):
        raise ValueError("tested hashes must cover exactly the candidate products")
    items, receipts = [], {}
    for key, digest in sorted(hashes.items()):
        directory = output / key
        evidence = common.read_evidence(directory / "release-evidence.json")
        version = evidence["version"]
        candidate = release.plan(f"{key}={version}", "dry-run")[0]
        item = release.stable_item(candidate)
        release.verify_candidate(candidate, directory, revision)
        if evidence["asset_sha256"] != digest:
            raise ValueError("tested package digest differs from candidate: " + key)
        items.append(item)
        receipts[key] = {
            "schema_version": 2, "product": key, "version": item["version"],
            "candidate_version": version, "candidate_asset": candidate["asset"],
            "stable_asset": item["asset"],
            "source_revision": revision, "promotion_revision": promotion_revision or revision, "build_run_id": run_id, "asset_sha256": digest,
            "host_version": host, "reported_by": actor, "evidence_reference": reference,
            "acceptance_kind": "owner-attested-not-automated",
            "attested_scope": "applicable final installed acceptance including lifecycle, settings, coexistence, upgrade/rollback, resource and product-specific checks",
        }
    return items, receipts


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["prepare", "publish"])
    args = parser.parse_args()
    try:
        revision = release.source_revision()
        repo = release.repository()
        run_id, host = stable_request(os.environ["RELEASE_REQUEST"])
        mode = os.environ["STABLE_MODE"]
        if mode not in MODES:
            raise ValueError("invalid stable mode")
        if os.environ.get("ACCEPTANCE_CONFIRMED") != "true":
            raise ValueError("explicit installed acceptance confirmation is required")
        output = ROOT / ".local/stable-candidate"
        signed = ROOT / ".local/stable-signatures"
        workflow = json.loads(release.capture("gh", "api", f"repos/{repo}/actions/workflows/release.yml"))
        run = json.loads(release.capture("gh", "api", f"repos/{repo}/actions/runs/{run_id}"))
        candidate_revision = validate_run(run, workflow, repo, revision)
        if args.action == "prepare":
            if output.exists() or signed.exists():
                raise ValueError("candidate directory already exists")
            release.run("gh", "run", "download", run_id, "--repo", repo, "--name",
                        "extension-release-candidates", "--dir", str(output), timeout=300)
            release.run("gh", "run", "download", run_id, "--repo", repo, "--name",
                        "extension-release-signatures", "--dir", str(signed), timeout=300)
        reference = f"Owner attestation of exact candidate SHA-256 and installed checks: https://github.com/{repo}/actions/runs/{run_id}"
        items, receipts = prepare(output, candidate_revision, run_id, candidate_hashes(output),
                                  host, reference, os.environ["GITHUB_ACTOR"],
                                  promotion_revision=revision)
        if args.action == "prepare":
            release.preflight(items)
        else:
            candidates = [release.plan(f"{key}={receipt['candidate_version']}", "dry-run")[0]
                          for key, receipt in receipts.items()]
            verified = signing.verify_all(candidates, output, signed, candidate_revision)
            release.publish(items, mode, output, stable_receipts=receipts,
                            build_run_id=run_id, signed_assets=verified)
            if mode == "publish-stable" and (step_output := os.environ.get("GITHUB_OUTPUT")):
                with open(step_output, "a", encoding="utf-8") as stream:
                    stream.write("market_request=" + ",".join(f"{item['product']}={item['version']}" for item in items) + "\n")
        return 0
    except (OSError, ValueError, RuntimeError, KeyError, TypeError,
            subprocess.SubprocessError, zipfile.BadZipFile) as exc:
        print(f"Stable promotion failed: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
