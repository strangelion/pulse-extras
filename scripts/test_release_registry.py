import json
from pathlib import Path
import tempfile
import unittest

import release_registry


class ReleaseRegistryTests(unittest.TestCase):
    def add(self, root, folder="convert", key="convert", ident="strangelion.convert",
            library="pulse_convert.dll", profile="native", members="[]"):
        directory = root / "extensions" / folder
        directory.mkdir(parents=True)
        (directory / "manifest.release.json").write_text(
            json.dumps({"apiVersion": 1, "id": ident}), encoding="utf-8")
        descriptor = directory / "release.toml"
        descriptor.write_text(
            f'key = "{key}"\nid = "{ident}"\nmanifest = "manifest.release.json"\n'
            f'library = "{library}"\nbuild_profile = "{profile}"\nmembers = {members}\n',
            encoding="utf-8")
        return descriptor

    def test_discover_new_product_and_ignore_test_packages(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            self.add(root)
            (root / "extensions" / "abi-probe").mkdir()
            products = release_registry.discover(root)
            self.assertEqual(set(products), {"convert"})
            self.assertEqual(products["convert"]["library"], "pulse_convert.dll")
            self.assertEqual(products["convert"]["build_profile"], "native")

    def test_duplicate_keys_or_ids(self):
        for key, ident in (("convert", "strangelion.other"), ("other", "strangelion.convert")):
            with self.subTest(key=key), tempfile.TemporaryDirectory() as temp:
                root = Path(temp)
                self.add(root)
                self.add(root, "other", key, ident)
                with self.assertRaises(ValueError):
                    release_registry.discover(root)

    def test_invalid_descriptors(self):
        for kwargs in ({"key": "all"}, {"library": "../outside.dll"},
                       {"profile": "shell"}, {"members": '["a.dll", "A.dll"]'},
                       {"profile": "companion"}):
            with self.subTest(kwargs=kwargs), tempfile.TemporaryDirectory() as temp:
                root = Path(temp)
                self.add(root, **kwargs)
                with self.assertRaises(ValueError):
                    release_registry.discover(root)

    def test_share_profile_has_fixed_composition(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            descriptor = self.add(root, folder="share", key="share",
                                  ident="strangelion.share", library="pulse_share.dll",
                                  profile="share", members=json.dumps(release_registry.SHARE_MEMBERS))
            self.assertEqual(release_registry.discover(root)["share"]["members"],
                             release_registry.SHARE_MEMBERS)
            descriptor.write_text(descriptor.read_text(encoding="utf-8").replace(
                "pulse-share-go-notices.txt", "other.txt"), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "share profile"):
                release_registry.discover(root)

    def test_shelf_profile_has_fixed_composition(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            descriptor = self.add(root, folder="smart-shelf", key="smart-shelf",
                                  ident="strangelion.smart-shelf", library="pulse_smart_shelf.dll",
                                  profile="smart-shelf", members=json.dumps(release_registry.SHELF_MEMBERS))
            self.assertEqual(release_registry.discover(root)["smart-shelf"]["members"],
                             release_registry.SHELF_MEMBERS)
            descriptor.write_text(descriptor.read_text(encoding="utf-8").replace(
                "Lua-LICENSE.txt", "other.txt"), encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "smart-shelf profile"):
                release_registry.discover(root)

    def test_manifest_mismatch(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            descriptor = self.add(root)
            (descriptor.parent / "manifest.release.json").write_text(
                '{"apiVersion":1,"id":"other.id"}', encoding="utf-8")
            with self.assertRaises(ValueError):
                release_registry.discover(root)


if __name__ == "__main__":
    unittest.main()
