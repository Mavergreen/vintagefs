# platform: host-agnostic -- spec: 2026-11-27-vintagefs-design.md -- the emulator gate: zeroes every file record's
#           filStBlk and filRStBlk in a classic HFS volume, which stock hfsutils fills in and classic Mac OS leaves 0
#           (Disk First Aid and 10.9's fsck_hfs refuse anything else); walks the catalog's leaf nodes by its first
#           extent, which is all a fresh floppy's catalog has
# usage: python3 -I zero-first-blocks.py VOLUME
import struct, sys
p = sys.argv[1]
with open(p, "r+b") as f:
    f.seek(1024); m = f.read(162)
    if m[0:2] != b"BD": sys.exit("not classic HFS")
    blksz = struct.unpack(">I", m[20:24])[0]; alblst = struct.unpack(">H", m[28:30])[0]
    start, count = struct.unpack(">HH", m[150:154])
    base = alblst * 512 + start * blksz; size = count * blksz
    f.seek(base); cat = bytearray(f.read(size))
    n = 0
    for node in range(size // 512):
        nd = cat[node * 512:(node + 1) * 512]
        if nd[8] != 0xFF: continue  # platform: a leaf node's kind is -1
        for i in range(struct.unpack(">H", nd[10:12])[0]):
            off = struct.unpack(">H", nd[510 - 2 * i:512 - 2 * i])[0]
            klen = nd[off]; d = off + 1 + klen; d += d & 1
            if nd[d] != 2: continue
            a = node * 512 + d
            cat[a + 24:a + 26] = b"\0\0"; cat[a + 34:a + 36] = b"\0\0"; n += 1
    f.seek(base); f.write(cat)
print("%s: %d file record(s)" % (p, n))
