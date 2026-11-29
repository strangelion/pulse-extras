"""Verify all public interface versions and method names against generated ABI."""
import re
import tomllib
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class SdkCatalogTests(unittest.TestCase):
    def test_all_versions_and_methods(self):
        raw = (ROOT / "shared/pulse/raw/pulse_all.zig").read_text(encoding="utf-8")
        catalog = (ROOT / "shared/pulse/interfaces.zig").read_text(encoding="utf-8")
        expected = {}
        for match in re.finditer(r"^pub const struct_(Pulse\w+V\d+) = extern struct \{\n(.*?)^\};", raw, re.M | re.S):
            name, body = match.groups()
            if name == "PulseHostV1" or not re.match(r"    size: u32 = 0,\n    version: u32 = 0,\n    context: \?\*anyopaque = null,", body):
                continue
            expected[name] = re.findall(r"^    (\w+): \?\*const fn", body, re.M)
        actual = {}
        for match in re.finditer(r"\.(\w+)_v(\d+) => \.\{ \.table = raw\.(Pulse\w+V\d+), \.name = raw\.(\w+), \.version = (\d+), \.methods = &\.\{([^}]*)\}", catalog):
            header, version, name, constant, requested, methods = match.groups()
            self.assertEqual(version, requested)
            self.assertTrue(name.endswith("V" + version))
            self.assertRegex(raw, rf'pub const {constant} = "pulse\.[^"]+";')
            self.assertNotIn(name, actual)
            actual[name] = re.findall(r'"(\w+)"', methods)
        self.assertEqual(expected, actual)
        pin = tomllib.loads((ROOT / "sdk/upstream.toml").read_text(encoding="utf-8"))
        covered = set(re.findall(r"^\s+\.(\w+)_v\d+ =>", catalog, re.M))
        self.assertEqual(set(pin["headers"]), covered | {"abi", "ui"})


if __name__ == "__main__":
    unittest.main()
