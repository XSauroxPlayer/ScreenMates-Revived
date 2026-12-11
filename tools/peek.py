"""Prints the strings of one program found by the inventory, read in memory (never written to disk).
Usage: python -I tools/peek.py <first path from inventory.tsv> [regex]"""
import re
import sys
import zipfile

sys.path.insert(0, __file__.rsplit('\\', 1)[0].rsplit('/', 1)[0])
import inventory  # noqa: E402


def load(path):
    want_inner = path.endswith('>inner')
    path = path.removesuffix('>inner')
    top, _, rest = path.partition('/')
    inventory.TMP = 'tmp_inventory'
    for inner, data in inventory.walk_archive('sources/' + top, top):
        if inner == path:
            return inventory.unwrap_zexe(data)[0] if want_inner else data
    raise SystemExit('not found')


if __name__ == '__main__':
    sys.stdout.reconfigure(encoding='utf-8')
    data = load(sys.argv[1])
    pat = re.compile(sys.argv[2].encode()) if len(sys.argv) > 2 else None
    for m in re.finditer(rb'[\x20-\x7e]{5,}', data):
        if pat is None or pat.search(m.group()):
            print(hex(m.start()), m.group().decode())
