"""Verify the generated preview PNG, bounds, and actual pixels from a real atlas."""
import base64
import pathlib
import struct
import subprocess
import sys
import zlib

exe, folder = (pathlib.Path(v).resolve() for v in sys.argv[1:3])
fingerprint = subprocess.check_output(
    [str(exe), "--fingerprint-package-v2", str(folder), "fixture-v1"], timeout=30
).strip().split()[-1].decode("ascii")
run = subprocess.run([str(exe), "--describe-package-v2", str(folder), "fixture-v1",
                      "--expected-fingerprint", fingerprint], capture_output=True, timeout=30)
assert run.returncode == 0, run.stderr
fields = run.stdout.strip().split()
assert fields[0] == b"PULSE_PACKAGE_DETAIL_V2", run.stdout
source = fields[-1]
assert source.startswith(b"data:image/png;base64,") and len(source) <= 4096, run.stderr
data = base64.b64decode(source.split(b",", 1)[1], validate=True)
assert data[:8] == b"\x89PNG\r\n\x1a\n"
pos, compressed = 8, b""
while pos < len(data):
    n, = struct.unpack_from(">I", data, pos)
    tag = data[pos + 4:pos + 8]
    payload = data[pos + 8:pos + 8 + n]
    assert zlib.crc32(tag + payload) == struct.unpack_from(">I", data, pos + 8 + n)[0]
    if tag == b"IHDR":
        assert struct.unpack(">IIBBBBB", payload) == (48, 52, 8, 3, 0, 0, 0)
    if tag == b"IDAT":
        compressed += payload
    pos += 12 + n
assert pos == len(data)
raw = zlib.decompress(compressed)
assert len(raw) == 49 * 52
assert any(raw), "blank preview"
assert b"Companion heap: live=0 allocations=0" in run.stderr
assert b"Companion resources: files=0 codec=0 dib=0 cleanup_failures=0" in run.stderr
assert b"Companion drawing: windows=0" in run.stderr
