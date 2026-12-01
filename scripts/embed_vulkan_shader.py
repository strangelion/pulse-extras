"""Embed a validated little-endian SPIR-V module; no shader IO at runtime."""
from __future__ import annotations

import argparse
from pathlib import Path
import struct


def embed(source: Path, destination: Path) -> None:
    with source.open("rb") as stream:
        raw = stream.read(65537)
    if not 20 <= len(raw) <= 65536 or len(raw) % 4:
        raise ValueError("SPIR-V size outside admitted bounds")
    words = struct.unpack(f"<{len(raw) // 4}I", raw)
    if words[0] != 0x07230203 or words[1] != 0x00010000 or not words[3]:
        raise ValueError("expected valid Vulkan 1.0 SPIR-V header")
    rows = [
        "    " + ", ".join(f"0x{word:08x}u" for word in words[i:i + 8]) + ","
        for i in range(0, len(words), 8)
    ]
    content = (
        "/* Generated from validated lens.spv; do not edit. */\n"
        "#include <stdint.h>\n"
        "static const uint32_t pulse_lens_spv[] = {\n"
        + "\n".join(rows)
        + "\n};\n"
    )
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text(content, encoding="ascii", newline="\n")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    embed(args.source, args.destination)


if __name__ == "__main__":
    main()
