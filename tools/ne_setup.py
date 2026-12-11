"""Puts the 16-bit mates of scratch/ne/ (ne_dump.py) in work/w16/<name>/<name>.exe; prints the ones left out."""
import collections, os, re, shutil
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STD = {'KERNEL', 'USER', 'GDI', 'SHELL', 'MMSYSTEM', 'COMMDLG', 'WIN87EM', 'KEYBOARD', 'VER', 'LZEXPAND', 'TOOLHELP', 'SOUND'}
NOT_MATES = re.compile(r'(?i)^(setup|_setup|register|_isdel|ccinstal|minstall|actwinhk|vbrjp200|lha|pikadll|ox16\w*|wavex16b)$')
rows = [l.rstrip('\n').split('\t') for l in open(os.path.join(ROOT, 'scratch', 'ne', 'list.tsv'), encoding='latin1')]
names = collections.Counter()
out = os.path.join(ROOT, 'work', 'w16')
os.makedirs(out, exist_ok=True)
for row in rows:
    if len(row) < 5:
        print("skip (broken row):", row[0][:40]); continue
    f, winver, size, mods, markers = row[:5]
    m = re.match(r'(.+)_([0-9a-f]{6})\.exe$', f)
    if not m:
        print('skip (name):', f[:40]); continue
    base, sha = m.groups()
    other = set(mods.split(',')) - STD - {''}
    if NOT_MATES.match(base) or other:
        print('skip:', base, ','.join(sorted(other)) or 'not a mate'); continue
    clean = re.sub(r'[^A-Za-z0-9_.-]+', '_', base).strip('_')
    key = clean.lower()
    names[key] += 1
    folder = clean if names[key] == 1 else f'{clean}_{sha}'
    os.makedirs(os.path.join(out, folder), exist_ok=True)
    shutil.copy2(os.path.join(ROOT, 'scratch', 'ne', f), os.path.join(out, folder, clean + '.exe'))
print(len(os.listdir(out)), 'mates in work/w16')
