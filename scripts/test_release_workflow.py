import hashlib
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import release_workflow as release


class CargoHelperStagingTests(unittest.TestCase):
    def test_compiler_hardlink_is_copied_not_packaged_directly(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            compiler, staging = root / "compiler", root / "staging"
            compiler.mkdir()
            staging.mkdir()
            source = compiler / "pulse-share-pake.exe"
            source.write_bytes(b"synthetic compiler output")
            os.link(source, compiler / "fingerprinted.exe")
            with self.assertRaisesRegex(RuntimeError, "invalid bounded regular file"):
                release.common.sha256(source)
            destination = staging / source.name
            self.assertEqual(release.stage_cargo_helper(source, destination),
                             hashlib.sha256(source.read_bytes()).hexdigest())
            self.assertEqual(destination.stat().st_nlink, 1)
            self.assertEqual(release.common.sha256(destination),
                             hashlib.sha256(source.read_bytes()).hexdigest())
            source.write_bytes(b"modified compiler cache")
            self.assertEqual(destination.read_bytes(), b"synthetic compiler output")
            with self.assertRaises(FileExistsError):
                release.stage_cargo_helper(source, destination)
            self.assertEqual(destination.read_bytes(), b"synthetic compiler output")

    def test_invalid_cargo_output_is_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source = root / "pulse-share-pake.exe"
            destination = root / "staging" / source.name
            destination.parent.mkdir()
            source.touch()
            with self.assertRaisesRegex(RuntimeError, "invalid freshly built Cargo helper"):
                release.stage_cargo_helper(source, destination)
            self.assertFalse(destination.exists())
            source.unlink()
            source.mkdir()
            with self.assertRaisesRegex(RuntimeError, "invalid freshly built Cargo helper"):
                release.stage_cargo_helper(source, destination)
            self.assertFalse(destination.exists())


class ShareGoBuildTests(unittest.TestCase):
    def test_workspace_pinned_for_download_verify_build_and_notices(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            lan = root / "lan"
            lan.mkdir()
            workspace = lan / "go.work"
            workspace.write_text("go 1.27.0\n", encoding="utf-8")
            binaries = root / "bin"
            calls = []

            def record(args, **kwargs):
                calls.append((list(args), dict(kwargs["env"]), kwargs["cwd"]))

            with patch.dict(os.environ, {"GOWORK": "off", "GOPROXY": "off"}), patch.object(
                    release.package, "git", return_value="") as git, patch.object(
                    release.subprocess, "run", side_effect=record):
                release.build_share_go(lan, binaries)
            self.assertEqual([args[1:3] for args, _, _ in calls[:2]],
                             [["mod", "download"], ["mod", "verify"]])
            self.assertEqual(calls[2][0][1:3], ["build", "-trimpath"])
            self.assertEqual(calls[3][0][1], "collect_notices.py")
            self.assertEqual(len(calls), 4)
            for i, (_, env, cwd) in enumerate(calls):
                self.assertEqual(cwd, lan)
                self.assertEqual(env["GOWORK"], str(workspace.resolve()))
                self.assertEqual(env["GOFLAGS"], "-mod=readonly")
                self.assertEqual(env["GOSUMDB"], "sum.golang.org")
                self.assertEqual(env["GOPROXY"],
                                 "https://proxy.golang.org" if i < 2 else "off")
            self.assertEqual(git.call_count, 3)
            for call in git.call_args_list:
                self.assertEqual(call.args, ("status", "--porcelain",
                                             "--untracked-files=all", "--",
                                             *release.SHARE_GO_LOCKS))

    def test_missing_workspace_and_changed_locks_fail_closed(self):
        with tempfile.TemporaryDirectory() as temp:
            lan = Path(temp)
            with patch.object(release.subprocess, "run") as run:
                with self.assertRaisesRegex(RuntimeError, "Missing checked-in"):
                    release.build_share_go(lan, lan)
                run.assert_not_called()
            (lan / "go.work").touch()
            with patch.object(release.package, "git",
                              side_effect=["", "?? shared/share/lan/go.work.sum"]), patch.object(
                    release.subprocess, "run") as run:
                with self.assertRaisesRegex(RuntimeError, "changed locked metadata"):
                    release.build_share_go(lan, lan)
                self.assertEqual(run.call_count, 2)


class ReleaseSelectionTests(unittest.TestCase):
    def test_independent_versions(self):
        items = release.plan("companion=0.2.0-rc.1,vcs=1.1.0-rc.1", "draft")
        self.assertEqual([item["tag"] for item in items], ["companion-v0.2.0-rc.1", "vcs-v1.1.0-rc.1"])
        self.assertEqual(items[0]["asset"], "strangelion.companion-0.2.0-rc.1.pulse-ext")

    def test_single_selection(self):
        self.assertEqual(len(release.plan("vcs=0.1.0", "dry-run")), 1)

    def test_share_selection(self):
        items = release.plan("share=0.1.0-rc.1", "dry-run")
        self.assertEqual(len(items), 1)
        self.assertEqual(items[0]["asset"], "strangelion.share-0.1.0-rc.1.pulse-ext")
        self.assertEqual(release.package.PRODUCTS["share"]["build_profile"], "share")

    def test_shelf_selection_and_build_profile(self):
        item = release.plan("smart-shelf=1.0.0-beta.1", "publish-preview")[0]
        self.assertEqual(item["tag"], "smart-shelf-v1.0.0-beta.1")
        self.assertEqual(item["asset"], "strangelion.smart-shelf-1.0.0-beta.1.pulse-ext")
        with tempfile.TemporaryDirectory() as temp, patch.object(release, "run") as run:
            prefix = Path(temp)
            release.build_shelf(prefix, ["-Doptimize=ReleaseSafe", "--prefix", str(prefix)])
            self.assertEqual(run.call_args_list[0].args[:5],
                             ("zig", "build", "smart-shelf-dev", "-Dtarget=x86_64-windows-gnu", "-Dshelf-vulkan=true"))
            self.assertEqual(run.call_args_list[1].args[1], "extensions/smart-shelf/build_lua.py")
            self.assertEqual(run.call_args_list[2].args[1], "tests/shelf/lua_worker.py")

    def test_all(self):
        items = release.plan("all=0.2.0-rc.1", "draft")
        self.assertEqual({item["product"] for item in items}, set(release.package.PRODUCTS))
        self.assertTrue(all(item["version"] == "0.2.0-rc.1" for item in items))

    def test_new_product_needs_no_input_mapping(self):
        products = dict(release.package.PRODUCTS, convert={"id": "strangelion.convert"})
        with patch.object(release.package, "PRODUCTS", products):
            self.assertEqual(release.plan("convert=1.0.0-rc.1", "draft")[0]["tag"], "convert-v1.0.0-rc.1")

    def test_reject_bad_selection_or_version(self):
        for request, mode in (
                ("", "draft"), ("vcs=", "draft"), ("vcs=1.0.0,", "draft"),
                ("vcs=1.0.0,vcs=1.0.1", "draft"), ("hello-panel=1.0.0", "draft"),
                ("vcs=v1.0.0", "draft"), ("vcs=1.0.0+build", "draft"),
                ("vcs=1.0.0", "stable"), ("all=1.0.0,vcs=1.0.1", "draft"),
                ("vcs=1.0.0=2.0.0", "draft"), ("vcs=1.0.0;companion=1.0.0", "draft")):
            with self.subTest(request=request, mode=mode), self.assertRaises(ValueError):
                release.plan(request, mode)

    def test_preview_cannot_consume_stable_tag(self):
        for mode in ("draft", "publish-preview"):
            with self.assertRaises(ValueError):
                release.plan("vcs=1.0.1", mode)
        self.assertEqual(release.plan("vcs=1.0.1", "dry-run")[0]["tag"], "vcs-v1.0.1")

    def test_unsigned_preview_publication_rejected(self):
        from pathlib import Path
        with self.assertRaises(ValueError):
            release.publish(release.plan("vcs=1.0.1-rc.1", "draft"), "draft", Path("."))

    def test_plan_binding(self):
        items = release.plan("vcs=0.1.0", "dry-run")
        release.check_plan(items, release.plan_json(items))
        with self.assertRaises(RuntimeError):
            release.check_plan(items, release.plan_json(release.plan("vcs=0.2.0", "dry-run")))

    def test_candidate_branch_is_not_publishable(self):
        sha = "a" * 40
        with patch.dict(os.environ, {"GITHUB_REF": "refs/heads/deps/pulse-v1.0.61",
                                     "GITHUB_SHA": sha}), patch.object(
                release.package, "git", side_effect=[sha, ""]):
            self.assertEqual(release.source_revision(candidate=True), sha)
            with self.assertRaisesRegex(RuntimeError, "must run on main"):
                release.source_revision()

    @patch.object(release, "repository", return_value="owner/repo")
    @patch.object(release, "gh_pages")
    def test_collision_blocks_batch(self, pages, _repo):
        items = release.plan("companion=0.1.0-rc.1,vcs=0.2.0-rc.1", "draft")
        for tag in ("vcs-v0.2.0-rc.1", "vcs/v0.2.0-rc.1"):
            pages.side_effect = [[], [{"name": tag}]]
            with self.subTest(tag=tag), self.assertRaises(RuntimeError):
                release.preflight(items)


if __name__ == "__main__":
    unittest.main()
