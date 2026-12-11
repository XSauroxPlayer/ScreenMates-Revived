"""Puts mates in work\\<name>\\ (the only folder Defender leaves alone, see NOTES.md) with our winmm.dll, ready for
tools/run_test.ps1. AdTools wrappers are unwrapped: the program inside (with the wrapper's resources) is written, never the wrapper.

Usage: python -I tools/extract.py <inventory path> [<inventory path> ...]
       ("first path" column of inventory.tsv; add ">inner" for the program inside a wrapper)
       python -I tools/extract.py --family    every 32-bit CodeHammer / AdTools mate of the inventory
Folders are named after the program; a second program with the same name gets its sha1's first digits.
"""
import csv
import os
import re
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import inventory  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DLL = os.path.join(ROOT, 'wrapper', 'build', 'Release', 'winmm.dll')


def folder_name(path):
    name = re.split(r'[\\/]', path.removesuffix('>inner'))[-1]
    return re.sub(r'[^A-Za-z0-9_.-]+', '_', os.path.splitext(name)[0]).strip('_')


# Names Windows treats specially, whatever the program: with install/setup/update/patch in the name it asks for
# administrator rights (installer detection); a name in its compatibility database gets that program's fixes
# (disco.exe: a shim that keeps our winmm.dll from loading and makes the mate crash).
INSTALLER_WORDS = re.compile(r'install|setup|update|patch', re.I)
SHIMMED = {'disco.exe'}


def safe_exe_name(exe):
    stem, ext = os.path.splitext(exe)
    if exe.lower() in SHIMMED:
        return stem + '_mate' + ext
    if INSTALLER_WORDS.search(stem):
        return (INSTALLER_WORDS.sub('', stem).strip('_ -') or 'mate') + ext
    return exe


def as_invoker(data):
    """the 2010-11 ThinkDesktop mates ask for administrator rights (and uiAccess) in their manifest: our copy asks for
    none, the same number of bytes, so nothing else in the file moves"""
    def plain(m):
        new = b'<requestedExecutionLevel level="asInvoker" uiAccess="false"'
        return new + b' ' * (len(m.group(0)) - len(new))
    return re.sub(rb'<requestedExecutionLevel\s+level="(?:requireAdministrator|highestAvailable)"\s+uiAccess="\w+"',
                  plain, data)


def family():
    """inventory paths of the 32-bit mates: plain CodeHammer ones, and AdTools wrappers (as ">inner")"""
    rows = list(csv.DictReader(open(os.path.join(ROOT, 'inventory.tsv'), encoding='utf-8'), delimiter='\t'))
    out = []
    for r in rows:
        path = r['first path']
        if path.endswith('>inner') or not r['format'].startswith('PE32'):
            continue
        if '.zexe' in r['format'] and ' wraps ' in r['format']:
            out.append((path + '>inner', r['sha1']))
        elif 'CHsmate' in r['markers'] or 'ScrMates' in r['markers']:
            out.append((path, r['sha1']))
    return out


def main():
    args = family() if sys.argv[1:] == ['--family'] else [(p, '') for p in sys.argv[1:]]
    wanted = {p.removesuffix('>inner'): p.endswith('>inner') for p, _ in args}
    sha_of = {p.removesuffix('>inner'): sha for p, sha in args}
    used = set()
    if not wanted:
        print(__doc__)
        return 64
    inventory.TMP = os.path.join(ROOT, 'tmp_inventory')
    os.makedirs(inventory.TMP, exist_ok=True)
    tops = sorted({p.split('/', 1)[0] for p in wanted})
    for top in tops:
        for inner, data in inventory.walk_archive(os.path.join(ROOT, 'sources', top), top):
            if inner not in wanted:
                continue
            if wanted.pop(inner):
                data = inventory.rebuild_zexe(data)
                if not data:
                    print('cannot unwrap', inner)
                    continue
            name = folder_name(inner)
            if name.lower() in used:
                name += '_' + (sha_of.get(inner) or 'x')[:6]
            used.add(name.lower())
            dest = os.path.join(ROOT, 'work', name)
            os.makedirs(dest, exist_ok=True)
            exe = re.split(r'[\\/]', inner)[-1]
            if not exe.lower().endswith('.exe'):
                exe += '.exe'
            exe = safe_exe_name(exe)
            data = as_invoker(data)
            with open(os.path.join(dest, exe), 'wb') as f:
                f.write(data)
            shutil.copy2(DLL, dest)
            print(f'work\\{name}\\{exe}')
    for p in wanted:
        print('not found:', p)
    return 0


if __name__ == '__main__':
    sys.exit(main())
