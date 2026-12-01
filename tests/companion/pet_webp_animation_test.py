"""Real pinned-libwebp helper animation regression; no third-party Python codec."""
import base64
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

# 4x2 lossless RGBA, opaque red then opaque blue, generated from original
# solid-color pixels. No external artwork.
FIXTURE = base64.b64decode(
    "UklGRoQAAABXRUJQVlA4WAoAAAACAAAAAwAAAQAAQU5JTQYAAAAAAAAAAABBTk1GKAAAAAAAAAAAAAMAAAEAAGQAAAJWUDhMDwAAAC8DQAAABxD9j/4HIqL/AQBBTk1GKAAAAAAAAAAAAAMAAAEAAMgAAABWUDhMDwAAAC8DQAAABxDR//4HIqL/AQA="
)


def main():
    exe = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        image = Path(tmp) / "animation.webp"
        image.write_bytes(FIXTURE)
        result = subprocess.run([str(exe), "--import-webp", str(image)],
                                capture_output=True, timeout=30)
        assert result.returncode == 0, result.stderr
        assert result.stdout[:20] == struct.pack("<4sIIII", b"ANM2", 4, 2, 2, 0), result.stdout[:20]
        assert result.stdout[20:] == (struct.pack("<I", 100) + bytes([255, 0, 0, 255]) * 8
                                      + struct.pack("<I", 200) + bytes([0, 0, 255, 255]) * 8)
        still = subprocess.run([str(exe), "--import-webp-still", str(image)],
                               capture_output=True, timeout=30)
        assert still.returncode != 0 and not still.stdout
        image.write_bytes(FIXTURE[:-1])
        corrupt = subprocess.run([str(exe), "--import-webp", str(image)],
                                 capture_output=True, timeout=30)
        assert corrupt.returncode != 0
    print("PASS: bounded native animated WebP packet and rejection paths")


if __name__ == "__main__":
    main()
