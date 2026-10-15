#!/usr/bin/env python3
"""Exit 0 iff the ELF object contains a NUL-bounded b"kfd" literal.
Reads section bytes properly, so "kfdX" or "xkfd" does NOT match."""
import re, subprocess, sys

ko = sys.argv[1]
blob = b''
for line in subprocess.check_output(['objdump', '-s', '-j', '.rodata', ko],
                                    text=True).splitlines():
    m = re.match(r'^ [0-9a-f]+ ((?:[0-9a-f]{8} ){1,4})', line)
    if m:
        blob += bytes.fromhex(m.group(1).replace(' ', ''))
if b'\x00kfd\x00' in blob or blob.endswith(b'\x00kfd'):
    sys.exit(0)
sys.exit(1)
