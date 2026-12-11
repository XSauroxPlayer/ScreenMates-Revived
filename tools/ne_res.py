"""Lists an NE file's resources; dumps RT_BITMAP ones as .bmp into the given folder."""
import os, struct, sys
d = open(sys.argv[1], 'rb').read(); out = sys.argv[2] if len(sys.argv) > 2 else None
ne = struct.unpack_from('<I', d, 0x3c)[0]
rt = ne + struct.unpack_from('<H', d, ne + 0x24)[0]
shift = struct.unpack_from('<H', d, rt)[0]; p = rt + 2
names = {2: 'BITMAP', 1: 'CURSOR', 3: 'ICON', 4: 'MENU', 5: 'DIALOG', 6: 'STRING', 10: 'RCDATA', 12: 'GROUP_CURSOR', 14: 'GROUP_ICON', 16: 'VERSION'}
while True:
    tid, count = struct.unpack_from('<HH', d, p); p += 8
    if not tid: break
    tname = names.get(tid & 0x7fff, str(tid & 0x7fff)) if tid & 0x8000 else d[rt + tid + 1: rt + tid + 1 + d[rt + tid]].decode('latin1')
    for i in range(count):
        off, ln, fl, rid = struct.unpack_from('<HHHH', d, p); p += 12
        rname = str(rid & 0x7fff) if rid & 0x8000 else d[rt + rid + 1: rt + rid + 1 + d[rt + rid]].decode('latin1')
        data = d[off << shift: (off << shift) + (ln << shift)]
        print(tname, rname, len(data))
        if out and tname == 'BITMAP':
            hdr = struct.unpack_from('<I', data, 0)[0]
            bits = struct.unpack_from('<H', data, 14)[0]; clr = struct.unpack_from('<I', data, 32)[0]
            ncol = clr or (1 << bits if bits <= 8 else 0)
            offbits = 14 + hdr + ncol * 4
            open(os.path.join(out, f'{rname}.bmp'), 'wb').write(b'BM' + struct.pack('<IHHI', 14 + len(data), 0, 0, offbits) + data)
