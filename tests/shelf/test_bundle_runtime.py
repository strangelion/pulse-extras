import sys
import unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'extensions/smart-shelf'))
from bundle_runtime import assemble, MAGIC


class BundleTests(unittest.TestCase):
    def test_bytes(self):
        self.assertEqual(assemble(b'return x', [('x', b'return 1')]),
                         MAGIC + b'x 8\nreturn 1\nentry 8\nreturn x')

    def test_limits(self):
        for modules in ([('x', b'x'), ('x', b'x')], [('entry', b'x')],
                        [('../x', b'x')], [('x', b'\x1bLua')], [('x', b'\0')],
                        [(f'm{i}', b'x') for i in range(9)], [('x', b'x' * 4096)]):
            with self.subTest(modules=modules), self.assertRaises(ValueError):
                assemble(b'return 1', modules)
        with self.assertRaises(ValueError):
            assemble(b'\xff', [])


if __name__ == '__main__':
    unittest.main()
