import tempfile
import unittest
from pathlib import Path
import package_common as pkg
import stage_shelf_test as shelf


class ShelfStageTests(unittest.TestCase):
    def test_inventory(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            binaries, source, out = root / "bin", root / "source", root / "out"
            binaries.mkdir()
            source.mkdir()
            for name in shelf.BINARIES:
                (binaries / name).write_bytes(b"binary fixture")
            for name in (*shelf.DOCS, shelf.TEMPLATE):
                (source / name).write_bytes(b"source fixture")
            resources = source / "package_resources"
            resources.mkdir()
            (resources / "example.lua").write_bytes(b"return 1")
            result = shelf.collect(binaries, out, source)
            self.assertFalse(result["official_package_verified"])
            self.assertEqual(len(result["members"]), len(shelf.BINARIES) + len(shelf.DOCS) + 2)
            for item in result["members"]:
                self.assertEqual(pkg.sha256(out / item["path"]), item["sha256"])
            with self.assertRaises(FileExistsError):
                shelf.collect(binaries, out, source)
            (resources / "AGENTS.md").write_bytes(b"duplicate")
            with self.assertRaises(ValueError):
                shelf.inputs(binaries, source)

    def test_bad_resource(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "bad.exe").write_bytes(b"x")
            with self.assertRaises(ValueError):
                pkg.discover_resources(root, frozenset((".md",)))

    def test_missing_required_member(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            with self.assertRaises(FileNotFoundError):
                shelf.collect(root, root / "out", root)
            self.assertFalse((root / "out").exists())


if __name__ == "__main__":
    unittest.main()
