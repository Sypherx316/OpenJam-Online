#!/usr/bin/env python3
"""Re-sorts the .eh_frame_hdr search table by SIGNED value (the order libgcc uses).

lld 21 leaves it sorted unsigned when the code ends up on both sides of the header (large
code model), and exception unwinding fails. Usage: fixhdr.py file [file...]
"""
import struct
import sys


def fix(path):
    with open(path, "r+b") as f:
        data = bytearray(f.read())
    if data[:4] != b"\x7fELF" or data[4] != 2:
        return "not ELF64"
    phoff = struct.unpack_from("<Q", data, 0x20)[0]
    phentsize, phnum = struct.unpack_from("<HH", data, 0x36)
    hdr_off = hdr_size = None
    for i in range(phnum):
        base = phoff + i * phentsize
        p_type = struct.unpack_from("<I", data, base)[0]
        if p_type == 0x6474E550:  # PT_GNU_EH_FRAME
            hdr_off, hdr_size = struct.unpack_from("<QQ", data, base + 8 + 0)[0], 0
            p_offset = struct.unpack_from("<Q", data, base + 8)[0]
            p_filesz = struct.unpack_from("<Q", data, base + 32)[0]
            hdr_off, hdr_size = p_offset, p_filesz
    if hdr_off is None:
        return "no eh_frame_hdr"
    version, eh_enc, cnt_enc, tab_enc = data[hdr_off:hdr_off + 4]
    if version != 1 or cnt_enc != 0x03 or tab_enc != 0x3B:
        return f"unexpected encoding ({eh_enc:#x},{cnt_enc:#x},{tab_enc:#x})"
    count = struct.unpack_from("<I", data, hdr_off + 8)[0]
    table = hdr_off + 12
    if 12 + count * 8 > hdr_size:
        return "table out of range"
    entries = [struct.unpack_from("<ii", data, table + i * 8) for i in range(count)]
    ordered = sorted(entries, key=lambda e: e[0])
    if ordered == entries:
        return "already sorted"
    for i, (loc, fde) in enumerate(ordered):
        struct.pack_into("<ii", data, table + i * 8, loc, fde)
    with open(path, "wb") as f:
        f.write(data)
    return f"re-sorted ({count} entries)"


for name in sys.argv[1:]:
    print(f"{name}: {fix(name)}")
