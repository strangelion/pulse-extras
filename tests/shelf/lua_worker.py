"""Native restricted Lua worker acceptance; no Pulse installation needed."""
import subprocess
import sys

worker = sys.argv[1]


def run(source, ok):
    result = subprocess.run([worker], input=source, capture_output=True, timeout=5)
    if ok:
        assert result.returncode == 0 and result.stdout == b"PULSE-SHELF-ACTION/1\nshelf.copy_path\n", result
    else:
        assert result.returncode != 0 and result.stdout == b"", result


run(b"return sdk.action('shelf.copy_path')", True)
run(b"-- Windows source\r\nreturn sdk.action('shelf.copy_path')\r\n", True)
run(b"return sdk.action('shelf.copy_path')\x1a invalid", False)
for script in (b"return sdk.action('shell.run')", b"return os.execute('echo blocked')",
               b"return io.open('test')", b"return require('x')", b"return load('return 1')()",
               b"while true do end", b"return string.rep('a', 32*1024*1024)",
               b"\x1bLua", b"return 'shelf.copy_path\\0extra'", b"x" * 65537):
    run(script, False)
print("restricted Lua action worker passed")
