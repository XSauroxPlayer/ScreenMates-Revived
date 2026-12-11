"""Proves a test left Windows alone: lists every file and registry key changed since a mark, in the places a
contained (low integrity) program could write, and in the usual places a mate tries to write.

Usage: python -I tools/check_clean.py mark      before the test
       python -I tools/check_clean.py check     after it: prints the changes, exit code 1 when there are any
Other programs of the user also write there: the check lists everything, the report says which program each path
belongs to only when it is obvious, so read it."""
import os
import sys
import time
import winreg

MARK = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'scratch', 'clean_mark.txt')
HOME = os.path.expanduser('~')
LOCAL = os.environ.get('LOCALAPPDATA', os.path.join(HOME, 'AppData', 'Local'))
ROAMING = os.environ.get('APPDATA', os.path.join(HOME, 'AppData', 'Roaming'))
FOLDERS = [
    os.path.join(HOME, 'AppData', 'LocalLow'),                       # writable at low integrity
    os.path.join(os.environ.get('TEMP', ''), 'Low'),                  # writable at low integrity
    os.path.join(LOCAL, 'VirtualStore'),                              # UAC file virtualization
    os.path.join(ROAMING, r'Microsoft\Windows\Start Menu\Programs'),  # shortcuts, Startup
    os.path.join(HOME, 'Desktop'),
    os.path.join(HOME, 'Documents'),
    r'C:\Program Files\ScreenMates', r'C:\Program Files (x86)\ScreenMates',
    os.environ.get('WINDIR', r'C:\Windows'),                          # top level only: DeskToppers.ini, mmates.ini...
]
TOP_LEVEL_ONLY = {os.environ.get('WINDIR', r'C:\Windows').lower()}
KEYS = [
    r'Software\AppDataLow',                                           # writable at low integrity
    r'Software\Microsoft\Internet Explorer\LowRegistry',              # writable at low integrity
    r'Software\Classes\VirtualStore',                                 # UAC registry virtualization
    r'Software\Microsoft\Windows\CurrentVersion\Run',
    r'Software\Microsoft\Windows\CurrentVersion\RunOnce',
    r'Software\AdTools, Inc.', r'Software\AdTools', r'Software\CodeHammer', r'Software\ThinkDesktop',
    r'Software\ScreenMates', r'Software\MessageMates',
]
SKIP_FILES = ('desktop.ini',)


def files_since(t):
    out = []
    for root in FOLDERS:
        if not root or not os.path.isdir(root):
            continue
        if root.lower() in TOP_LEVEL_ONLY:
            entries = [(root, [], [f for f in os.listdir(root) if os.path.isfile(os.path.join(root, f))])]
        else:
            entries = os.walk(root)
        for d, _, names in entries:
            for n in names:
                p = os.path.join(d, n)
                try:
                    st = os.stat(p)
                except OSError:
                    continue
                if max(st.st_mtime, st.st_ctime) > t and n.lower() not in SKIP_FILES:
                    out.append(p)
    return out


def key_time(k):
    # QueryInfoKey's third value: last write, 100 ns units since 1601
    return winreg.QueryInfoKey(k)[2] / 1e7 - 11644473600


def keys_since(t, path, depth=0):
    out = []
    try:
        k = winreg.OpenKey(winreg.HKEY_CURRENT_USER, path)
    except OSError:
        return out
    with k:
        if key_time(k) > t:
            out.append('HKCU\\' + path)
        if depth < 6:
            i = 0
            while True:
                try:
                    sub = winreg.EnumKey(k, i)
                except OSError:
                    break
                out += keys_since(t, path + '\\' + sub, depth + 1)
                i += 1
    return out


# Written all the time by other programs, never by a mate: Windows' certificate revocation cache (any HTTPS
# connection of the browser, Windows Update...; the mates have no TLS and no network) and Adobe's updater. The
# check lists them apart, by name, and they do not count as changes.
OTHERS = ['\\AppData\\LocalLow\\Microsoft\\CryptnetUrlCache\\', '\\AppData\\LocalLow\\Adobe\\',
          # Windows' own boot statistics and setup log: system writes (low integrity cannot write C:\Windows)
          'C:\\Windows\\bootstat.dat', 'C:\\Windows\\setupact.log']


# Windows' per-program audio settings: one key per program that opened a sound device, named after its path
AUDIO_STORE = 'PolicyConfig\\PropertyStore'
PROJECT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def audio_entry_of_others(key):
    """a changed key of the audio store that is not one of our mates' (or the store itself)"""
    i = key.lower().find(AUDIO_STORE.lower())
    if i < 0:
        return False
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key.removeprefix('HKCU\\')) as k:
            value = str(winreg.QueryValueEx(k, '')[0])
    except OSError:
        value = ''
    project = PROJECT.split(':', 1)[-1].lower()           # stored as \Device\HarddiskVolumeN\repos\...
    return project not in value.lower()


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else ''
    if cmd == 'mark':
        os.makedirs(os.path.dirname(MARK), exist_ok=True)
        with open(MARK, 'w') as f:
            f.write(repr(time.time()))
        print('mark set')
        return 0
    if cmd != 'check':
        print(__doc__)
        return 64
    t = float(open(MARK).read())
    found = files_since(t) + [k for path in KEYS for k in keys_since(t, path)]
    others = [c for c in found if any(o.lower() in c.lower() for o in OTHERS) or audio_entry_of_others(c)]
    changes = [c for c in found if c not in others]
    if others:
        print(f'{len(others)} files/keys of other programs (certificate cache, Adobe, Windows logs, their audio '
              'settings), '
              'not counted:', ', '.join(sorted({os.path.dirname(c) for c in others})))
    for c in changes:
        print('changed:', c)
    print(f'{len(changes)} changes since the mark ({time.time() - t:.0f} s ago)')
    return 1 if changes else 0


if __name__ == '__main__':
    sys.exit(main())
