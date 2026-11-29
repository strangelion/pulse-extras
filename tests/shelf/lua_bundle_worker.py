"""POSIX worker integration; no Windows isolation claim."""
import os
import subprocess
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'extensions/smart-shelf'))
from bundle_runtime import assemble, MAGIC


def run(source, ok):
    read_fd, write_fd = os.pipe()
    try:
        os.close(write_fd)
        proc = subprocess.run([sys.argv[1], '--runtime-rpc', str(read_fd)],
                              input=b'PULSE-SHELF-RUNTIME/1\n2\n1\n2\n' + source,
                              pass_fds=(read_fd,), capture_output=True, timeout=5)
        if ok:
            assert proc.returncode == 0 and not proc.stderr, proc
            assert proc.stdout == b'PULSE-SHELF-RUNTIME-RESULT/1\ncopy.name\n', proc
        else:
            assert proc.returncode != 0 and not proc.stdout, proc
    finally:
        os.close(read_fd)


run(assemble(b"local m=sdk.require('m'); assert(m==sdk.require('m')); "
             b"local s=''; sdk.run(function() s=s..'a'; sdk.yield(); s=s..'c' end, "
             b"function() s=s..'b'; sdk.yield(); s=s..'d' end); "
             b"assert(s=='abcd' and m.x==1); return sdk.plan('copy.name')",
             [('m', b'return {x=1}')]), True)
run(b"sdk.run(function() while true do end end); return sdk.plan('copy.name')", False)
run(b"sdk.run(function() while true do sdk.yield() end end); return sdk.plan('copy.name')", False)
run(b"sdk.run(function() sdk.run(function() end) end); return sdk.plan('copy.name')", False)
run(b"sdk.yield(); return sdk.plan('copy.name')", False)
run(b"sdk.require('../x'); return sdk.plan('copy.name')", False)
run(assemble(b"sdk.require('m'); return sdk.plan('copy.name')", [('m', b"return sdk.require('m')")]), False)
run(MAGIC + b'm 9\nreturn 1\nentry 3\nxyz', False)
print('SDK 3 bundle and scheduler regression passed')
