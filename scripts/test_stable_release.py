import tempfile
from pathlib import Path
import unittest
from unittest.mock import patch

import stable_release as stable


class StableReleaseTests(unittest.TestCase):
    def test_exact_run(self):
        sha = "a" * 40
        run = dict(workflow_id=7, event="workflow_dispatch", status="completed",
                   conclusion="success", head_branch="main", head_sha=sha,
                   head_repository={"full_name": "owner/repo"})
        workflow = {"id": 7, "path": ".github/workflows/release.yml"}
        stable.validate_run(run, workflow, "owner/repo", sha)
        for field, value in (("head_sha", "invalid"), ("conclusion", "failure"),
                             ("event", "pull_request"), ("workflow_id", 8),
                             ("head_branch", "dev")):
            with self.subTest(field=field), self.assertRaises(ValueError):
                stable.validate_run(dict(run, **{field: value}), workflow, "owner/repo", sha)

    def test_stable_request(self):
        self.assertEqual(stable.stable_request("run=123,host=1.0.61"), ("123", "1.0.61"))
        for value in ("", "run=0,host=1.0.61", "run=123", "run=123,host=latest",
                      "run=123,host=1.0.61,run=124"):
            with self.subTest(value=value), self.assertRaises(ValueError):
                stable.stable_request(value)

    def test_exact_accepted_artifact(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "vcs").mkdir()
            sha, digest = "a" * 40, "b" * 64
            evidence = {"version": "1.0.1", "asset_sha256": digest}
            with patch.object(stable.common, "read_evidence", return_value=evidence), \
                    patch.object(stable.release, "verify_candidate"):
                items, receipts = stable.prepare(root, sha, "123", {"vcs": digest},
                                                 "1.0.61", "local acceptance record", "owner")
                self.assertEqual(items[0]["tag"], "vcs/v1.0.1")
                self.assertEqual(receipts["vcs"]["asset_sha256"], digest)
                with self.assertRaises(ValueError):
                    stable.prepare(root, sha, "123", {"vcs": "c" * 64},
                                   "1.0.61", "record", "owner")
                evidence["version"] = "1.0.1-rc.1"
                items, receipts = stable.prepare(root, sha, "123", {"vcs": digest},
                                                 "1.0.61", "record", "owner")
                self.assertEqual(items[0]["tag"], "vcs/v1.0.1")
                self.assertEqual(receipts["vcs"]["candidate_version"], "1.0.1-rc.1")
                self.assertEqual(receipts["vcs"]["candidate_asset"], "strangelion.vcs-1.0.1-rc.1.pulse-ext")
                self.assertEqual(receipts["vcs"]["stable_asset"], "strangelion.vcs-1.0.1.pulse-ext")
                self.assertEqual(receipts["vcs"]["asset_sha256"], digest)

    def test_docs_only_ancestor(self):
        import subprocess
        old, new = "a" * 40, "b" * 40
        with patch.object(stable.release, "capture", side_effect=["", "M\0docs/final-host-acceptance.md\0"]) as git:
            self.assertEqual(stable.release.promotion_source(old, new), old)
            git.assert_any_call("git", "merge-base", "--is-ancestor", old, new)
        for changed in ("scripts/stable_release.py", "sdk/upstream.toml",
                        ".github/workflows/zig.yml", "extensions/vcs-panel/main.zig",
                        "docs/acceptance.md\nLICENSE", " docs/acceptance.md"):
            with patch.object(stable.release, "capture", side_effect=["", "M\0" + changed + "\0"]), self.assertRaises(ValueError):
                stable.release.promotion_source(old, new)
        with patch.object(stable.release, "capture", side_effect=subprocess.CalledProcessError(1, "git")), self.assertRaises(subprocess.CalledProcessError):
            stable.release.promotion_source(old, new)

    def test_preview_publication_keeps_archive_and_signature_bytes(self):
        import os
        import json
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            output = root / "candidate"
            directory = output / "vcs"
            directory.mkdir(parents=True)
            candidate = stable.release.plan("vcs=1.0.1-rc.1", "dry-run")[0]
            item = stable.release.stable_item(candidate)
            archive = directory / candidate["asset"]
            archive.write_bytes(b"exact tested package")
            sig = directory / (candidate["asset"].removesuffix(".pulse-ext") + ".sig.json")
            sig.write_bytes(b"exact verified signature")
            evidence = directory / "release-evidence.json"
            digest = stable.common.sha256(archive)
            evidence.write_text(json.dumps({"version": candidate["version"], "asset_sha256": digest}), encoding="utf-8")
            old, current = "a" * 40, "b" * 40
            drafts = []
            def command(*args):
                if args[:3] == ("gh", "release", "create"):
                    assets = [Path(name) for name in args[4:args.index("--repo")]]
                    drafts.append({"tag_name": args[3], "draft": True, "prerelease": False,
                                   "target_commitish": args[args.index("--target") + 1],
                                   "assets": [{"name": path.name, "digest": "sha256:" + stable.common.sha256(path)}
                                              for path in assets]})
            with patch.object(stable.release, "ROOT", root), \
                    patch.object(stable.release, "source_revision", return_value=current), \
                    patch.object(stable.release, "promotion_source", return_value=old), \
                    patch.object(stable.release, "repository", return_value="owner/repo"), \
                    patch.object(stable.release, "capture", return_value='{"private": false}'), \
                    patch.object(stable.release, "verify_candidate", return_value=[archive, evidence]) as verify, \
                    patch.object(stable.release, "preflight"), \
                    patch.object(stable.release.upstream_pin, "load", return_value={"pulse_source_version": "1.0.62"}), \
                    patch.object(stable.release, "run", side_effect=command), \
                    patch.object(stable.release, "gh_pages", side_effect=lambda _: drafts), \
                    patch.dict(os.environ, {"GITHUB_RUN_ID": "456"}):
                receipt = {"product": "vcs", "version": item["version"],
                           "source_revision": old, "promotion_revision": current,
                           "candidate_version": candidate["version"], "candidate_asset": candidate["asset"],
                           "stable_asset": item["asset"], "build_run_id": "123",
                           "asset_sha256": digest, "host_version": "1.0.62"}
                stable.release.publish([item], "draft-stable", output,
                                       stable_receipts={"vcs": receipt}, build_run_id="123",
                                       signed_assets={"vcs": [sig]})
                verify.assert_called_once_with(candidate, directory, old)
            published = root / ".local/publication-receipts/vcs"
            self.assertEqual((published / item["asset"]).read_bytes(), archive.read_bytes())
            self.assertEqual((published / (item["asset"].removesuffix(".pulse-ext") + ".sig.json")).read_bytes(),
                             sig.read_bytes())
            self.assertEqual(drafts[0]["target_commitish"], old)
            self.assertEqual(json.loads(evidence.read_text())["version"], candidate["version"])

    def test_preview_path_cannot_publish_stable_without_receipts(self):
        with self.assertRaises(ValueError):
            stable.release.publish([], "publish-stable", Path("."))


if __name__ == "__main__":
    unittest.main()
