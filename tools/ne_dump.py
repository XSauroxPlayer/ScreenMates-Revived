"""Writes every 16-bit (NE) program of the inventory to scratch/ne/ and prints its imported modules."""
import collections, csv, os, re, struct, sys
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import inventory
inventory.TMP = os.path.join(ROOT, 'tmp_inventory')
rows = [r for r in csv.DictReader(open(os.path.join(ROOT, 'inventory.tsv'), encoding='utf-8'), delimiter='\t')
        if r['format'].startswith('NE16')]
want = {r['first path']: r for r in rows}

def ne_info(d):
    ne = struct.unpack_from('<I', d, 0x3c)[0]
    modref, imp = struct.unpack_from('<HH', d, ne + 0x28)
    n = struct.unpack_from('<H', d, ne + 0x1e)[0]
    mods = []
    for i in range(n):
        off = struct.unpack_from('<H', d, ne + modref + 2 * i)[0]
        ln = d[ne + imp + off]
        mods.append(d[ne + imp + off + 1: ne + imp + off + 1 + ln].decode('latin1').upper())
    ver = d[ne + 0x3f] if len(d) > ne + 0x3f else 0
    return mods, struct.unpack_from('<H', d, ne + 0x3e)[0]

count = collections.Counter(); out = []
for top in sorted({p.split('/', 1)[0] for p in want}):
    for inner, data in inventory.walk_archive(os.path.join(ROOT, 'sources', top), top):
        r = want.pop(inner, None)
        if not r: continue
        name = re.split(r'[\\/]', inner)[-1]
        base = os.path.splitext(name)[0]
        path = os.path.join(ROOT, 'scratch', 'ne', f"{base}_{r['sha1'][:6]}.exe")
        open(path, 'wb').write(data)
        try: mods, winver = ne_info(data)
        except Exception as e: mods, winver = ['?' + str(e)], 0
        count.update(set(mods))
        out.append(f"{os.path.basename(path)}\t{winver:04x}\t{len(data)}\t{','.join(mods)}\t{r['markers']}")
open(os.path.join(ROOT, 'scratch', 'ne', 'list.tsv'), 'w').write('\n'.join(out) + '\n')
print(len(out), 'written; missing', len(want))
for m, c in count.most_common(): print(c, m)
