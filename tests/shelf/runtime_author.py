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

    def test_network_and_file_permissions(self):
        args = (b"return sdk.plan()", "user.net", 1, "Network", "Demo", "Tray", "none")
        for permission in ("ui.data", "file.read", "network.https.example.com", "peer.listen.shelf", "peer.connect.share", "preview.register", "columns.register", "badges.register", "vfs.mount", "vfs.mount,vfs.write"):
            with self.assertRaises(ValueError):
                assemble(*args, permission, "a" * 64, sdk=2)
            self.assertIn(permission.encode(), assemble(*args, permission, "a" * 64, sdk=3))
        for permission in ("network.https.127.0.0.1", "network.https.example.com/x", "network.https.example.com:443", "network.https.example.com,network.https.other.com", "peer.connect.../x", "peer.listen.one,peer.listen.two", "peer.connect.UPPER"):
            with self.assertRaises(ValueError):
                assemble(*args, permission, "a" * 64, sdk=3)

    def test_session_permissions(self):
        args = (b"return sdk.plan()", "user.session", 1, "Session", "Demo",
                "Tray", "none", "storage.session,events.tray", "a" * 64)
        with self.assertRaises(ValueError):
            assemble(*args, sdk=2)
        record = assemble(*args, sdk=3)
        self.assertIn(b"\nstorage.session,events.tray\n", record)
        with self.assertRaises(ValueError):
            assemble(*args[:7], "storage.session,storage.session", args[8], sdk=3)
        with self.assertRaises(ValueError):
            assemble(*args[:7], "storage.persist", args[8], sdk=2)
        self.assertIn(b"\nstorage.persist\n", assemble(*args[:7], "storage.persist", args[8], sdk=3))
        with self.assertRaises(ValueError):
            assemble(*args[:7], "commands.register,ui.panel", args[8], sdk=2)
        self.assertIn(b"\ncommands.register,ui.panel\n", assemble(*args[:7], "commands.register,ui.panel", args[8], sdk=3))
        with self.assertRaises(ValueError):
            assemble(*args[:7], "ui.settings,ui.statusbar", args[8], sdk=2)
        self.assertIn(b"\nui.settings,ui.statusbar\n", assemble(*args[:7], "ui.settings,ui.statusbar", args[8], sdk=3))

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
