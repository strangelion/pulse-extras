"""Synthetic PE64 and unwind fixtures, independent of Windows or Zig."""
import json
from pathlib import Path
import struct
import tempfile
import unittest

from stack_audit import (
    LIMIT, PE, apply_symbols, audit, compare_frames, ranked_regressions, regressions,
    source_location, symbol_regressions,
)


def image(codes, *, flags=0, count=None):
    data = bytearray(0x800)
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 0x3c, 0x80)
    data[0x80:0x84] = b"PE\0\0"
    struct.pack_into("<HH", data, 0x84, 0x8664, 1)
    struct.pack_into("<H", data, 0x94, 240)
    opt = 0x98
    struct.pack_into("<H", data, opt, 0x20b)
    struct.pack_into("<I", data, opt + 108, 16)
    struct.pack_into("<II", data, opt + 112 + 3 * 8, 0x1000, 12)
    struct.pack_into("<IIII", data, opt + 240 + 8, 0x600, 0x1000, 0x600, 0x200)
    struct.pack_into("<III", data, 0x200, 0x1100, 0x1120, 0x1020)
    data[0x220:0x224] = bytes([1 | (flags << 3), 0, len(codes) // 2 if count is None else count, 0])
    data[0x224:0x224 + len(codes)] = codes
    return data


class StackAudit(unittest.TestCase):
    def test_small_and_saved_register(self):
        pe = PE(image(bytes([0, 0x32, 0, 0x30])))
        self.assertEqual(pe.unwind(0x1020), 40)
        self.assertEqual(pe.inventory()["functions"], 1)

    def test_large_forms(self):
        codes = bytes([0, 1]) + struct.pack("<H", 4096)
        self.assertEqual(PE(image(codes)).unwind(0x1020), 32768)
        codes = bytes([0, 0x11]) + struct.pack("<I", 200000)
        report = PE(image(codes)).inventory()
        self.assertEqual(report["over_limit"], [200000])
        self.assertEqual(report["frames"][0]["rva"], "0x00001100")

    def test_chain_and_cycle(self):
        data = image(bytes([0, 0x12]), flags=4)
        struct.pack_into("<III", data, 0x228, 0x1120, 0x1140, 0x1040)
        data[0x240:0x246] = bytes([1, 0, 1, 0, 0, 0x32])
        self.assertEqual(PE(data).unwind(0x1020), 48)
        struct.pack_into("<I", data, 0x230, 0x1020)
        with self.assertRaisesRegex(ValueError, "chain"):
            PE(data).unwind(0x1020)

    def test_malformed(self):
        with self.assertRaisesRegex(ValueError, "truncated ALLOC_LARGE"):
            PE(image(bytes([0, 0x11]))).unwind(0x1020)
        with self.assertRaisesRegex(ValueError, "opcode"):
            PE(image(bytes([0, 7]))).unwind(0x1020)
        with self.assertRaises(ValueError):
            PE(b"MZ")
        data = image(bytes([0, 2]))
        struct.pack_into("<I", data, 0x208, 0x9000)
        with self.assertRaisesRegex(ValueError, "unmapped"):
            PE(data).inventory()

    def test_exports(self):
        data = image(bytes([0, 0x11]) + struct.pack("<I", 200000))
        opt = 0x98
        struct.pack_into("<II", data, opt + 112, 0x1200, 40)
        struct.pack_into("<IIHHIIIIIII", data, 0x400,
                         0, 0, 0, 0, 0, 1, 1, 1, 0x1240, 0x1244, 0x1248)
        struct.pack_into("<IIH", data, 0x440, 0x1100, 0x1250, 0)
        data[0x450:0x450 + 19] = b"PulsePluginEntryV1\0"
        self.assertEqual(PE(data).inventory()["frames"][0]["exports"], ["PulsePluginEntryV1"])

    def test_symbol_address_and_source_identity(self):
        rows = [{"rva": "0x00001100", "bytes": 200000}, {"rva": "0x00001200", "bytes": 70000}]
        base = 0x180000000
        root = Path.cwd()
        good = {"Address": hex(base + 0x1100), "Symbol": [
            {"FunctionName": "vcs.pump", "FileName": str(root / "shared/vcs/host_query.zig"), "Line": 441}]}
        missing = {"Address": hex(base + 0x1200), "Symbol": [{"FunctionName": "??"}]}
        foreign = {"Address": hex(base + 0x1300), "Symbol": [{"FunctionName": "not ours"}]}
        output = "\n".join(json.dumps(item) for item in (foreign, good, missing, good))
        self.assertEqual(apply_symbols(rows, output, base, root), 1)
        self.assertEqual(rows[0]["symbol"]["origin"], "project")
        self.assertEqual(rows[0]["symbol"]["source"], "shared/vcs/host_query.zig")
        self.assertEqual(rows[0]["symbol"]["line"], 441)
        self.assertNotIn("symbol", rows[1])
        self.assertEqual(source_location("C:/zig/lib/std/Io.zig", root), ("zig-stdlib", "std/Io.zig"))
        self.assertEqual(source_location("C:/private/path/foo.c", root), ("other", "foo.c"))

    def test_rank_diagnostics_preserve_limits_and_report_exact_symbols(self):
        rows = [
            {"bytes": LIMIT + 8, "rva": "0x00002000"},
            {"bytes": LIMIT + 24, "rva": "0x00001000",
             "symbol": {"origin": "zig-stdlib", "function": "loadDebugInfo",
                        "source": "std/debug/SelfInfo/Windows.zig", "line": 402}},
            {"bytes": LIMIT, "rva": "0x00003000"},
        ]
        baseline = [LIMIT + 16]
        failures = ranked_regressions(rows, baseline)
        self.assertEqual([value.split(" [", 1)[0] for value in failures],
                         regressions([LIMIT + 24, LIMIT + 8], baseline))
        self.assertIn("0x00001000 zig-stdlib loadDebugInfo", failures[0])
        self.assertIn("0x00002000 unknown <unresolved>", failures[1])
        self.assertEqual(ranked_regressions(rows, [LIMIT + 24, LIMIT + 8]), [])

    def test_rank_baseline(self):
        self.assertEqual(regressions([LIMIT + 8], [LIMIT + 16]), [])
        self.assertEqual(len(regressions([LIMIT + 24, LIMIT + 8], [LIMIT + 16])), 2)
        self.assertEqual(len(regressions([LIMIT + 8], [])), 1)
        with self.assertRaises(ValueError):
            regressions([], [LIMIT])

    def test_symbol_regressions_prevent_rank_cascade_and_project_hiding(self):
        std_a = {"origin": "zig-stdlib", "source": "std/Io/Threaded.zig", "function": "dirCreateFileWindows", "line": 10}
        std_b = {"origin": "zig-stdlib", "source": "std/Io/Threaded.zig", "function": "dirDeleteWindows", "line": 20}
        proj = {"origin": "project", "source": "shared/vcs/panel.zig", "function": "build", "line": 30}
        baseline = {
            "zig-stdlib:std/Io/Threaded.zig:dirCreateFileWindows": 262648,
            "zig-stdlib:std/Io/Threaded.zig:dirDeleteWindows": 262472,
        }
        # Swapping ranks without exceeding each symbol's own ceiling passes.
        swapped = [
            {"rva": "0x00001000", "bytes": 262400, "symbol": std_a},
            {"rva": "0x00002000", "bytes": 262472, "symbol": std_b},
        ]
        self.assertEqual(symbol_regressions(swapped, baseline), [])

        # A new unbaselined project frame >128 KiB fails even if a larger stdlib frame vanished.
        hidden_project = [
            {"rva": "0x00002000", "bytes": 262472, "symbol": std_b},
            {"rva": "0x00003000", "bytes": 150000, "symbol": proj},
        ]
        failures = symbol_regressions(hidden_project, baseline)
        self.assertEqual(len(failures), 1)
        self.assertIn("project:shared/vcs/panel.zig:build", failures[0])
        self.assertIn("unbaselined", failures[0])

        # Growing one baselined symbol reports only that symbol (no cascade to neighbors).
        grown = [
            {"rva": "0x00001000", "bytes": 262656, "symbol": std_a},
            {"rva": "0x00002000", "bytes": 262472, "symbol": std_b},
        ]
        grown_failures = symbol_regressions(grown, baseline)
        self.assertEqual(len(grown_failures), 1)
        self.assertIn("dirCreateFileWindows: 262656 bytes exceeds 262648", grown_failures[0])

        # Extra duplicate instance above 128 KiB is rejected.
        duplicate = [
            {"rva": "0x00001000", "bytes": 262648, "symbol": std_a},
            {"rva": "0x00001100", "bytes": 140000, "symbol": std_a},
        ]
        dup_failures = symbol_regressions(duplicate, baseline)
        self.assertEqual(len(dup_failures), 1)
        self.assertIn("extra instance", dup_failures[0])

        with self.assertRaises(ValueError):
            symbol_regressions([], {"zig-stdlib:std/a.zig:f": LIMIT})

    def test_audit_rejects_unknown_profile_and_missing_required_images(self):
        codes = bytes([0, 0x11]) + struct.pack("<I", 200000)
        pe_bytes = bytes(image(codes))
        profiles = {"normal": {"pulse_a.dll": [200000], "pulse_b.dll": []}}
        symbols = {"normal": {"pulse_a.dll": {"zig-stdlib:std/a.zig:big": 200000}, "pulse_b.dll": {}}}
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "pulse_a.dll").write_bytes(pe_bytes)
            with self.assertRaisesRegex(ValueError, "unknown baseline profile"):
                audit(root, profiles, "typo", symbolizer=None)

            # Without symbolizer, falls back to rank check and succeeds when only pulse_a.dll is required.
            report, failures = audit(
                root, profiles, "normal", symbolizer=None,
                symbol_baselines=symbols, required=["pulse_a.dll"],
            )
            self.assertEqual(failures, [])
            self.assertEqual(report["images"]["pulse_a.dll"]["comparison"], "rank-fallback")

            # Requiring pulse_b.dll explicitly or via require_all catches the missing DLL.
            _, missing_explicit = audit(
                root, profiles, "normal", symbolizer=None,
                symbol_baselines=symbols, required=["pulse_a.dll", "pulse_b.dll"],
            )
            self.assertEqual(missing_explicit, ["missing required image: pulse_b.dll"])

            _, missing_all = audit(
                root, profiles, "normal", symbolizer=None,
                symbol_baselines=symbols, require_all=True,
            )
            self.assertEqual(missing_all, ["missing required image: pulse_b.dll"])

            # Adding pulse_b.dll satisfies require_all.
            (root / "pulse_b.dll").write_bytes(bytes(image(bytes([0, 0x32]))))
            _, present_all = audit(
                root, profiles, "normal", symbolizer=None,
                symbol_baselines=symbols, require_all=True,
            )
            self.assertEqual(present_all, [])

    def test_mixed_symbol_audit_keeps_resolved_checks_and_strict_coverage(self):
        known = {"origin": "project", "source": "shared/vcs/panel.zig", "function": "newFrame"}
        rows = [
            {"rva": "0x1000", "bytes": 150000, "symbol": known},
            {"rva": "0x2000", "bytes": 140000},
        ]
        symbols = {"zig-stdlib:std/a.zig:big": 200000, "zig-stdlib:std/a.zig:other": 160000}
        mode, failures = compare_frames(rows, [200000, 160000], symbols)
        self.assertEqual(mode, "mixed")
        self.assertEqual(len(failures), 1)
        self.assertIn("unbaselined", failures[0])
        _, strict_failures = compare_frames(rows, [200000, 160000], symbols, require_symbols=True)
        self.assertTrue(any("incomplete required symbol coverage" in x for x in strict_failures))
        mode, failures = compare_frames(rows[1:], [200000, 160000], symbols)
        self.assertEqual((mode, failures), ("rank-fallback", []))

    def test_strict_rejects_unregistered_native_images(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "pulse-new.exe").write_bytes(bytes(image(bytes([0, 0x32]))))
            profiles = {"normal": {}}
            _, failures = audit(root, profiles, "normal", symbolizer=None)
            self.assertEqual(failures, [])
            _, failures = audit(root, profiles, "normal", symbolizer=None, strict=True)
            self.assertEqual(failures, ["unregistered native image: pulse-new.exe"])

    def test_repository_baseline_profiles(self):
        baseline_path = Path(__file__).resolve().with_name("stack-baseline.json")
        data = json.loads(baseline_path.read_text(encoding="utf-8"))
        self.assertEqual(data["schema"], 1)
        normal = data["profiles"]["normal"]
        bundled = data["profiles"]["bundled"]
        symbols = data["symbols"]
        for name in ("pulse_abi_probe.dll", "pulse_hello_panel.dll", "pulse_vcs_panel.dll", "pulse_companion.dll"):
            self.assertIn(name, normal)
            self.assertEqual(regressions(normal[name], normal[name]), [])
        self.assertEqual(
            set(bundled.keys()),
            {"pulse-pet.exe", "pulse_companion_runtime.dll", "pulse_companion.dll"},
        )
        for values in bundled.values():
            self.assertEqual(regressions(values, values), [])
        # Every symbol-level baseline must match its ranked profile 1-to-1 with zero relaxation.
        for prof, images in symbols.items():
            self.assertIn(prof, data["profiles"])
            for img, mapping in images.items():
                self.assertIn(img, data["profiles"][prof])
                flat = []
                for val in mapping.values():
                    flat.extend([val] if isinstance(val, int) else val)
                self.assertEqual(sorted(flat, reverse=True), data["profiles"][prof][img])


if __name__ == "__main__":
    unittest.main()
