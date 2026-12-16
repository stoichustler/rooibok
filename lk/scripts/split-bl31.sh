#!/bin/bash
# Split BL31 ELF PT_LOAD segments into atf-N.bin and rewrite ITS load addrs.
# Usage: split-bl31.sh BL31.ELF OUTDIR ITS_TEMPLATE ITS_OUT
set -euo pipefail

elf="$1"
outdir="$2"
its_in="$3"
its_out="$4"
mkdir -p "$outdir"

python3 - "$elf" "$outdir" "$its_in" "$its_out" <<'PY'
import os, re, struct, sys

elf_path, outdir, its_in, its_out = sys.argv[1:5]
data = open(elf_path, "rb").read()
if data[:4] != b"\x7fELF" or data[4] != 2:
    sys.exit("not AArch64 ELF")
e_phoff, = struct.unpack_from("<Q", data, 0x20)
e_phentsize, e_phnum = struct.unpack_from("<HH", data, 0x36)
loads = []
for i in range(e_phnum):
    off = e_phoff + e_phentsize * i
    p_type, p_flags = struct.unpack_from("<II", data, off)
    if p_type != 1:
        continue
    p_offset, p_vaddr, p_paddr, p_filesz, p_memsz = struct.unpack_from("<5Q", data, off + 8)
    if p_filesz == 0:
        continue
    n = len(loads) + 1
    blob = data[p_offset:p_offset + p_filesz]
    path = os.path.join(outdir, "atf-%d.bin" % n)
    open(path, "wb").write(blob)
    loads.append((n, p_paddr, len(blob)))
    print("  wrote %s  paddr=0x%08x  %u bytes" % (path, p_paddr, len(blob)))

its = open(its_in).read()
# Fill load = <0x........> on atf-N nodes in order
def repl_atf(m):
    name = m.group(1)
    rest = m.group(2)
    idx = int(name) - 1
    if idx < 0 or idx >= len(loads):
        return m.group(0)
    paddr = loads[idx][1] & 0xffffffff
    rest = re.sub(r"load = <0x[0-9a-fA-F]+>;", "load = <0x%08x>;" % paddr, rest, count=1)
    if "entry =" in rest:
        rest = re.sub(r"entry = <0x[0-9a-fA-F]+>;", "entry = <0x%08x>;" % paddr, rest, count=1)
    return "\t\tatf-%d {%s}" % (int(name), rest)

its2 = re.sub(r"\tatf-(\d+) \{([^}]*?)\}", repl_atf, its, flags=re.S)
# mkimage resolves /incbin/ relative to the ITS file. Generated ITS lives in
# OUTDIR next to atf-N.bin / lk.bin / rk.dtb — use basenames.
its2 = re.sub(r'/incbin/\("[^"]*atf-(\d+)\.bin"\)', r'/incbin/("atf-\1.bin")', its2)
its2 = re.sub(r'/incbin/\("[^"]*lk\.bin"\)', '/incbin/("lk.bin")', its2)
its2 = re.sub(r'/incbin/\("[^"]*rk\.dtb"\)', '/incbin/("rk.dtb")', its2)
open(its_out, "w").write(its2)
print("  wrote", its_out)
PY
