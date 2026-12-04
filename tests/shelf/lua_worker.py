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
# Lua 2.0: rich island widget (progress, accent), safe photo slot (island.image), periodic refresh, sdk.context
iw_mask = (1 << 23) | (1 << 24)
runtime(b"local c=sdk.context(); assert(c.selected==1 and c.tray==2); "
        b"sdk.island_set('Focus','Coding',75,'#4fc3f7'); sdk.island_image(2); sdk.island_refresh(5); return sdk.plan()",
        mask=iw_mask,
        expected=b"island.badge=Focus\nisland.detail=Coding\nisland.progress=75\nisland.accent=4FC3F7\nisland.image=2\nisland.refresh=10\n")
runtime(b"sdk.island_image(1)", mask=(1 << 23))  # missing island.image permission
runtime(b"sdk.island_image(5)", mask=iw_mask)    # out of range slot
runtime(b"sdk.island_set('A','B',101)", mask=iw_mask)  # out of range progress
runtime(b"sdk.island_set('A','B',50,'zzzzzz')", mask=iw_mask)  # invalid hex accent
print("Lua runtime conditional, permission, ordering, memory, island 2.0 and instruction tests passed")


# SDK 3 transport on POSIX. Windows runs the corresponding native isolated
# launcher gate; this test deliberately does not claim OS isolation.
if sys.platform != "win32":
    import os
    import struct
    import tempfile

    def rpc_run(source, replies, ok=True, mask=2, expected=b"copy.name\n"):
        read_fd, write_fd = os.pipe()
        request = f"PULSE-SHELF-RUNTIME/1\n{mask}\n1\n2\n".encode() + source
        with tempfile.TemporaryFile() as input_file:
            input_file.write(request)
            input_file.seek(0)
            with subprocess.Popen([worker, "--runtime-rpc", str(read_fd)], stdin=input_file,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                  pass_fds=(read_fd,)) as proc:
                os.close(read_fd)
                try:
                    # Bound the entire exchange even if a regressed worker never replies.
                    import select
                    import time
                    end = time.monotonic() + 5
                    for request_line, reply in replies:
                        assert select.select([proc.stdout], [], [], max(0, end-time.monotonic()))[0]
                        assert proc.stdout.readline() == request_line
                        os.write(write_fd, struct.pack("<5I", *reply))
                    os.close(write_fd)
                    write_fd = -1
                    out, err = proc.communicate(timeout=max(.1, end-time.monotonic()))
                    if ok:
                        assert proc.returncode == 0 and not err
                        assert out == b"PULSE-SHELF-RUNTIME-RESULT/1\n" + expected, out
                    else:
                        assert proc.returncode != 0 and not out, (out, err)
                finally:
                    if write_fd >= 0:
                        os.close(write_fd)
                    if proc.poll() is None:
                        proc.kill()
                        proc.wait()

    rpc_run(b"assert(sdk.version==3); local n=sdk.call('tray.count'); "
            b"local a,b,c=sdk.call('sdk.probe.context_v1'); "
            b"if n==2 and a==1 and b==4 and c==4 then return sdk.plan('copy.name') end return sdk.plan()",
            [(b"PULSE-RPC/1 1 tray.count\n", (1,0,2,0,0)),
             (b"PULSE-RPC/1 2 sdk.probe.context_v1\n", (2,0,1,4,4))])
    rpc_run(b"local n=sdk.call('tray.count'); return sdk.plan('copy.name')",
            [(b"PULSE-RPC/1 1 tray.count\n", (2,0,2,0,0))], False)
    rpc_run(b"return load('return 1')()", [], False)
    rpc_run(b"return pcall(function() while true do end end)", [], False)
    rpc_run(b"return sdk.call('invalid method')", [], False)
    rpc_run(b"local n,err=sdk.call('unknown'); assert(n==nil and err=='unavailable'); "
            b"return sdk.plan('copy.name')",
            [(b"PULSE-RPC/1 1 unknown\n", (1,1,0,0,0))])
    rpc_run(b"local flags,lo,hi=sdk.call('tray.item',0); assert(flags==1 and lo==7 and hi==2); return sdk.plan('copy.name')",
            [(b"PULSE-RPC/1 1 tray.item 0\n", (1,0,1,7,2))])
    for value in (b"-1", b"4294967296", b"1.5", b"'1'", b"1,2"):
        rpc_run(b"return sdk.call('tray.item'," + value + b")", [], False)
    rpc_run(b"local ok=sdk.call('storage.set.15',4294967295); assert(ok==1); return sdk.plan()",
            [(b"PULSE-RPC/1 1 storage.set.15 4294967295\n", (1,0,1,0,0))], mask=64, expected=b"")
    rpc_run(b"return sdk.plan('storage.session')", [], False, mask=64)
    rpc_run(b"return sdk.plan('copy.name')", [], False, mask=64)
    # Dynamic Island Lua widget extension (bit 23 = 8388608) & read-only sdk.time()
    rpc_run(b"local h,m,s,w,y,mo,d=sdk.time(); assert(y>=2020 and h>=0 and h<=23); "
            b"sdk.island_set('Focus', string.format('%02d:%02d', h, m)); return sdk.plan()",
            [], True, mask=8388608, expected=b"island.badge=Focus\nisland.detail=" +
            __import__("time").strftime("%H:%M").encode() + b"\n")
    rpc_run(b"sdk.island_clear()", [], True, mask=8388608, expected=b"island.clear\n")
    rpc_run(b"sdk.island_set('NoPerm', 'Blocked')", [], False, mask=2)
    print("SDK 3 duplex typed replies, island.widget, sdk.time and safe base tests passed")
