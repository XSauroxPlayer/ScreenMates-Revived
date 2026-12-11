"""Extracts the files of a Wise (GLBS) installer: they are raw deflate streams in the exe; each one found by trying
to inflate at every offset. Output: <outdir>/f<offset>.<ext> with ext from the content (exe/dll by MZ, bmp, wav...).
usage: python -I tools/wise_extract.py <installer.exe> <outdir>"""
import os
import sys
import zlib

src, out = sys.argv[1], sys.argv[2]
data = open(src, 'rb').read()
os.makedirs(out, exist_ok=True)
pos, found = 0x200, 0
while pos < len(data) - 16:
    d = zlib.decompressobj(-15)
    try:
        res = d.decompress(data[pos:pos + 4_000_000])
    except zlib.error:
        pos += 1
        continue
    used = len(data[pos:pos + 4_000_000]) - len(d.unused_data)
    if not d.eof or len(res) < 64:
        pos += 1
        continue
    head = res[:4]
    ext = ('exe' if head[:2] == b'MZ' else 'bmp' if head[:2] == b'BM' else 'wav' if head == b'RIFF'
           else 'mid' if head == b'MThd' else 'bin')
    name = f'f{pos:08x}.{ext}'
    open(os.path.join(out, name), 'wb').write(res)
    print(name, len(res), used)
    found += 1
    pos += used
print('files:', found)
