import struct
import tempfile
import unittest
from pathlib import Path

from embed_vulkan_shader import embed


class EmbedVulkanShaderTests(unittest.TestCase):
    def test_embed_and_reject_bad_header(self):
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "lens.spv"
            destination = Path(directory) / "generated" / "pulse_lens_spv.h"
            source.write_bytes(struct.pack("<5I", 0x07230203, 0x10000, 0, 1, 0))
            embed(source, destination)
            self.assertIn("0x07230203u", destination.read_text(encoding="ascii"))
            self.assertIn("pulse_lens_spv", destination.read_text(encoding="ascii"))
            for invalid in (b"", b"x" * 65537, b"x" * 20):
                source.write_bytes(invalid)
                with self.assertRaises(ValueError):
                    embed(source, destination)
