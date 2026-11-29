"""Standalone action discovery and protocol tests (no executable launch)."""
import importlib.util
from pathlib import Path
import tempfile
import unittest

path = Path(__file__).resolve().parents[2] / "extensions/smart-shelf/compile_actions.py"
spec = importlib.util.spec_from_file_location("shelf_actions", path)
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)


class DiscoveryTests(unittest.TestCase):
    def test_sorted_and_other_files_ignored(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            for name in ("z.lua", "a.lua", "notes.md"):
                (root / name).write_text("x", encoding="utf-8")
            self.assertEqual([p.name for p in mod.discover(root)], ["a.lua", "z.lua"])
            (root / "folder.lua").mkdir()
            with self.assertRaises(ValueError):
                mod.discover(root)

    def test_size_and_count(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            large = root / "large.lua"
            large.write_bytes(b"x" * (mod.MAX_SOURCE + 1))
            with self.assertRaises(ValueError):
                mod.read_bounded(large, mod.MAX_SOURCE)
            for i in range(mod.MAX_ACTIONS):
                (root / f"test{i}.lua").write_bytes(b"x")
            with self.assertRaises(ValueError):
                mod.discover(root)

    def test_protocol(self):
        expected = b"PULSE-SHELF-ACTION/1\nshelf.refresh\n"
        self.assertEqual(mod.validated_plan(expected), expected)
        self.assertEqual(mod.validated_plan(expected.replace(b"\n", b"\r\n")), expected)
        for data in (expected + b"x", b"PULSE-SHELF-ACTION/1\nshell.run\n", b""):
            with self.assertRaises(ValueError):
                mod.validated_plan(data)


if __name__ == "__main__":
    unittest.main()
