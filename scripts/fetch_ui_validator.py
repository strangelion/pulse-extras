"""Fetch only the pinned upstream UI parser for the independent C ABI gate.

The SDK headers have already been verified by fetch_sdk.py. No upstream
executables or build scripts are run; compile the exact seven source files
against the verified headers and keep them in the ignored SDK cache.
"""
from __future__ import annotations

import hashlib
from pathlib import Path
import shutil
from urllib.request import urlopen

import upstream_pin

ROOT = Path(__file__).resolve().parents[1]
FILES = (
    "src/app/extensions/native/ui_model.cpp",
    "src/app/extensions/native/ui_model.h",
    "src/app/extensions/ui_tree.cpp",
    "src/app/extensions/ui_tree.h",
    "src/app/extensions/ui_continuous_slider.h",
    "src/common/json_value.cpp",
    "src/common/json_value.h",
)
LIMIT = 2 * 1024 * 1024


def main() -> None:
    pin = upstream_pin.load()
    dest = ROOT / ".sdk-cache/ui-validator"
    for relative in FILES:
        url = f"https://raw.githubusercontent.com/jimmgreen/pulse/{pin['revision']}/{relative}"
        with urlopen(url, timeout=30) as response:
            payload = response.read(LIMIT + 1)
        if not payload or len(payload) > LIMIT:
            raise SystemExit(f"invalid upstream parser source: {relative}")
        path = dest / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(payload)
    headers = dest / "sdk/native/include/pulse"
    headers.mkdir(parents=True, exist_ok=True)
    for name, digest in pin["headers"].items():
        source = ROOT / ".sdk-cache/include/pulse" / f"{name}.h"
        if hashlib.sha256(source.read_bytes()).hexdigest() != digest:
            raise SystemExit(f"SDK header drift: {name}")
        shutil.copyfile(source, headers / source.name)
    print(f"Real UI parser sources: {pin['revision']}")


if __name__ == "__main__":
    main()
