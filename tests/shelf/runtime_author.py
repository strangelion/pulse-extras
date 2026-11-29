import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "extensions/smart-shelf"))
from pack_runtime import assemble


class RuntimeAuthorTests(unittest.TestCase):
    def test_definition(self):
        record = assemble(b"return sdk.plan('copy.name')", "user.demo", 1, "Demo",
                          "Copy selected name", "Tray", "copy", "copy.name", "a" * 64)
        self.assertTrue(record.startswith(b"PULSE-SHELF-LUA/1\nuser.demo\n1\n"))
        self.assertTrue(record.endswith(b"return sdk.plan('copy.name')"))

    def test_sdk3(self):
        record = assemble(b"return sdk.plan()", "user.rpc", 1, "RPC", "Demo",
                          "Tray", "none", "copy.name", "a" * 64, 3)
        self.assertTrue(record.startswith(b"PULSE-SHELF-LUA/2\n"))

    def test_invalid(self):
        for permission in ("copy.name,copy.name", "shell.run", ""):
            with self.assertRaises(ValueError):
                assemble(b"return sdk.plan()", "user.demo", 1, "Demo", "Demo",
                         "Tray", "none", permission, "a" * 64)
        with self.assertRaises(ValueError):
            assemble(b"x" * 4096, "user.demo", 1, "Demo", "Demo",
                     "Tray", "none", "copy.name", "a" * 64)
        with self.assertRaises(ValueError):
            assemble(b"return sdk.plan()", "user.demo", 1, "Demo", "Demo",
                     "Tray", "none", "copy.name", "bad")


if __name__ == "__main__":
    unittest.main()
