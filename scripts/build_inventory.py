"""Audit tracked standalone discovery roots without executing source."""
from pathlib import PurePosixPath
import subprocess

TEST_DIRS = {"tests/share", "tests/shelf", "tests/vcs", "tests/companion", "tests/shared"}
SHELF = "extensions/smart-shelf"
EXPLICIT_NATIVE = {"win32_surface.c", "lua_action_worker.c"}


def omissions(paths):
    issues = []
    for raw in sorted(set(paths)):
        path = PurePosixPath(raw)
        parent = str(path.parent)
        if raw.startswith("tests/") and path.suffix.lower() == ".zig":
            if parent not in TEST_DIRS or not path.name.endswith("_test.zig"):
                issues.append(f"{raw}: standalone root must use tests/<product>/*_test.zig")
        if raw.startswith(SHELF + "/") and path.suffix.lower() in {".c", ".cpp", ".cc", ".cxx"}:
            if parent != SHELF or (path.name not in EXPLICIT_NATIVE and
                    not path.name.endswith(("_win32.c", "_win32.cpp"))):
                issues.append(f"{raw}: use *_win32.c or *_win32.cpp for DLL units; other roots require explicit review")
    return issues


def main():
    result = subprocess.run(["git", "ls-files", "-z"], check=True,
                            capture_output=True, timeout=30)
    issues = omissions([p.decode("utf-8") for p in result.stdout.split(b"\0") if p])
    for issue in issues:
        print(issue)
    print(f"discovery convention audit: {len(issues)} issue(s)")
    return int(bool(issues))


if __name__ == "__main__":
    raise SystemExit(main())
