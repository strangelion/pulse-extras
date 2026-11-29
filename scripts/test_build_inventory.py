import unittest
from build_inventory import omissions


class InventoryTests(unittest.TestCase):
    def test_valid(self):
        self.assertEqual(omissions(["tests/shelf/discovery_test.zig",
            "tests/shared/new_test.zig", "tests/vcs/new_test.zig",
            "extensions/smart-shelf/island_win32.c",
            "extensions/smart-shelf/new_win32.cpp",
            "extensions/smart-shelf/win32_surface.c",
            "extensions/smart-shelf/lua_action_worker.c",
            "tests/abi/loader.c"]), [])

    def test_omissions(self):
        paths = ["tests/shelf/forgotten.zig", "tests/unknown/new_test.zig",
                 "tests/shelf/nested/new_test.zig",
                 "extensions/smart-shelf/unregistered.c",
                 "extensions/smart-shelf/new_win32.cc",
                 "extensions/smart-shelf/nested/new_win32.cpp"]
        self.assertEqual(len(omissions(paths)), len(paths))


if __name__ == "__main__":
    unittest.main()
