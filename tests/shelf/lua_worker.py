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


def runtime(source, mask=3, selected=1, tray=2, expected=None, raw=None):
    request = (f"PULSE-SHELF-RUNTIME/1\n{mask}\n{selected}\n{tray}\n".encode() + source
               if raw is None else raw)
    result = subprocess.run([worker, "--runtime"], input=request, capture_output=True, timeout=5)
    if expected is None:
        assert result.returncode != 0 and result.stdout == b"", result
    else:
        assert result.returncode == 0 and result.stderr == b"", result
        assert result.stdout == b"PULSE-SHELF-RUNTIME-RESULT/1\n" + expected, result


conditional = b"if sdk.selection_count == 1 then return sdk.plan('copy.name') end return sdk.plan()"
runtime(conditional, expected=b"copy.name\n")
runtime(conditional, selected=0, expected=b"")
runtime(b"return sdk.plan('copy.name','refresh.none')", mask=10,
        expected=b"copy.name\nrefresh.none\n")
runtime(b"return sdk.plan('copy.path')", mask=2)
runtime(b"return sdk.plan('refresh.none','copy.name')", mask=10)
runtime(b"return sdk.plan('copy.name','copy.name')")
runtime(b"return {'copy.name', extra='refresh.none'}")
runtime(b"return sdk.plan('copy.name','copy.path','copy.name','copy.path','copy.name')")
runtime(b"return sdk.action('shelf.copy_path')")
runtime(b"return os.execute('echo forbidden')")
runtime(b"return io.open('test')")
runtime(b"return require('x')")
runtime(b"while true do end")
runtime(b"return string.rep('a',32*1024*1024)")
runtime(b"\x1bLua")
runtime(b"return sdk.plan()", selected=3, tray=2)
runtime(b"return sdk.plan()", mask=64)
runtime(b"return sdk.plan()", raw=b"PULSE-SHELF-RUNTIME/1\n1\n1\n2\nreturn sdk.plan()\x00")
print("Lua runtime conditional, permission, ordering, memory and instruction tests passed")
