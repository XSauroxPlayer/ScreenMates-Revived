"""Builds the release folder work\\dist\\ScreenMates Revived\\ and work\\dist\\ScreenMates-Revived.zip from the mates in
work\\ (inside work\\: the only folder Defender leaves alone, see NOTES.md) and our build output.

Layout of the release:
  ScreenMates.exe, mates.txt     the launcher and its list
  ScreenMates.ini                settings for every mate (a mate's own ScreenMates.ini, made at run time, comes first)
  ruffle_flash.dll, vcruntime140.dll   Flash player for the Flash mates (found one or two folders up)
  mates\\<name>\\<exe> + winmm.dll       32-bit mates
  mates16\\<name>\\...                    16-bit mates, run by otvdm\\otvdm.exe (with our winmm.dll)
  README-Revived.txt
Only the mates' own files go in: test leftovers (logs, shots, redirected\\, registry.ini, temp files) stay out.
The build fails when a required file is missing.

Usage: python -I tools/make_dist.py [--no-zip]
"""
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WORK = os.path.join(ROOT, 'work')
OUT_PARENT = os.path.join(WORK, 'dist')
OUT = os.path.join(OUT_PARENT, 'ScreenMates Revived')
ZIP = os.path.join(OUT_PARENT, 'ScreenMates-Revived.zip')
BUILD = os.path.join(ROOT, 'wrapper', 'build', 'Release')
RUFFLE = os.path.join(ROOT, 'ruffle_flash', 'target', 'i686-pc-windows-msvc', 'release', 'ruffle_flash.dll')
OTVDM = os.path.join(ROOT, 'third_party', 'otvdm', 'otvdm-v0.9.0')
VCRUNTIME = os.path.join(os.environ.get('WINDIR', r'C:\Windows'), 'SysWOW64', 'vcruntime140.dll')
SEVENZIP = r'C:\Program Files\7-Zip\7z.exe'

# 16-bit folders that are not mates or do not run: installers (GLBS Wise, MOPy Fish setup), Orangey Tangs without
# its character modules (tangs_a and tangs_61 are the working layouts), crashes inside otvdm (see HANDOFF.md)
SKIP16 = {'chip', 'chipboz61', 'econ3', 'isssaver', 'rspcafox', 'tw', 'kissfish', 'tang',
          'copierp', 'happyhse', 'hp', 'pryszcze'}
# 32-bit folders: test copies
SKIP32 = {'dist', 'w16', 'otvdm', '_other'}
# a folder's main exe when it holds several (felix: BRISCOLA.EXE is a test copy of the Felix port's program)
MAIN_EXE = {'felix': 'felix.exe'}
JUNK_NAMES = {'screenmates_log.txt', 'registry.ini', 'screenmates.ini', 'winmm.dll', 'ruffle_flash.dll'}
JUNK_DIRS = {'shots', 'redirected'}
JUNK_EXT = ('.tmp', '.gid')

SETTINGS = """; ScreenMates Revived: settings for every mate of the collection. Open it with Notepad.
; A mate's own folder can hold a ScreenMates.ini with other values: those come first.

[Display]
; How much larger than the original the mate is drawn: auto (as large as on a 1024x768 screen of the time,
; e.g. 1.5 at 1080p, 2 at 1440p, 3 at 2160p), or a number from 1 to 8 (1 = original size).
Scale=auto
; How the enlarged mate is drawn: auto (sharp pixels for whole numbers, smooth otherwise), nearest, smooth.
Filter=auto

[Flash]
; 1 = draw the Flash mates with the graphics card (its driver then keeps a shader cache in your profile);
; 0 = software drawing, nothing written outside the folder.
GPU=0

[Debug]
; 0 = no log, 1 = setup and problems (screenmates_log.txt in the mate's folder), 2 = everything.
LogLevel=1
"""


def display_name(folder):
    name = re.sub(r'_[0-9a-f]{6}$', '', folder)   # extract.py's sha1 suffix for a second program of that name
    return name.replace('_', ' ').strip()


def need(path):
    if not os.path.exists(path):
        sys.exit(f'missing: {path}')
    return path


def own_files(src):
    """the mate's files in a work folder, relative paths, test leftovers left out"""
    out = []
    for root, dirs, files in os.walk(src):
        dirs[:] = [d for d in dirs if d.lower() not in JUNK_DIRS]
        for f in files:
            if f.lower() in JUNK_NAMES or f.lower().endswith(JUNK_EXT):
                continue
            # temp files of runs before the redirection: four hex digits, no extension; MIDI music written to temp
            if re.fullmatch(r'[0-9A-Fa-f]{1,4}', f) or re.fullmatch(r'mid[0-9A-F]{4}\.mid', f, re.I):
                continue
            out.append(os.path.relpath(os.path.join(root, f), src))
    return out


def copy(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)


def main():
    zip_it = '--no-zip' not in sys.argv[1:]
    for p in (BUILD, RUFFLE, OTVDM, VCRUNTIME):
        need(p)
    dll = need(os.path.join(BUILD, 'winmm.dll'))
    if os.path.exists(OUT):
        shutil.rmtree(OUT)
    os.makedirs(OUT)
    entries = []

    for folder in sorted(os.listdir(WORK), key=str.lower):
        src = os.path.join(WORK, folder)
        if folder.lower() in SKIP32 or not os.path.isdir(src):
            continue
        exes = [f for f in os.listdir(src) if f.lower().endswith('.exe')]
        exe = MAIN_EXE.get(folder.lower()) or (exes[0] if len(exes) == 1 else None)
        if not exe:
            sys.exit(f'{folder}: {len(exes)} programs, name the main one in MAIN_EXE')
        dst = os.path.join(OUT, 'mates', folder)
        copy(os.path.join(src, exe), os.path.join(dst, exe))
        copy(dll, os.path.join(dst, 'winmm.dll'))
        entries.append((display_name(folder), f'mates\\{folder}\\{exe}', 32))

    w16 = os.path.join(WORK, 'w16')
    for folder in sorted(os.listdir(w16), key=str.lower):
        if folder.lower() in SKIP16:
            continue
        src = os.path.join(w16, folder)
        files = own_files(src)
        exes = [f for f in files if os.sep not in f and f.lower().endswith('.exe')]
        if len(exes) != 1:
            sys.exit(f'w16\\{folder}: {len(exes)} programs')
        for f in files:
            copy(os.path.join(src, f), os.path.join(OUT, 'mates16', folder, f))
        entries.append((display_name(folder), f'mates16\\{folder}\\{exes[0]}', 16))

    # otvdm (GPL-2.0, github.com/otya128/winevdm): the program, Wine's 16-bit modules, its Windows folder, licence
    for item in ('otvdm.exe', 'otvdmw.exe', 'otvdm.ini', 'libwine.dll', 'LICENSE', 'README.txt', 'dll', 'WINDOWS'):
        s, d = os.path.join(OTVDM, item), os.path.join(OUT, 'otvdm', item)
        shutil.copytree(s, d) if os.path.isdir(s) else copy(s, d)
    copy(dll, os.path.join(OUT, 'otvdm', 'winmm.dll'))
    copy(VCRUNTIME, os.path.join(OUT, 'otvdm', 'vcruntime140.dll'))

    copy(need(os.path.join(BUILD, 'ScreenMates.exe')), os.path.join(OUT, 'ScreenMates.exe'))
    copy(RUFFLE, os.path.join(OUT, 'ruffle_flash.dll'))
    copy(VCRUNTIME, os.path.join(OUT, 'vcruntime140.dll'))
    copy(need(os.path.join(ROOT, 'docs', 'README-Revived.txt')), os.path.join(OUT, 'README-Revived.txt'))
    with open(os.path.join(OUT, 'ScreenMates.ini'), 'w', encoding='ascii', newline='\r\n') as f:
        f.write(SETTINGS)
    with open(os.path.join(OUT, 'mates.txt'), 'w', encoding='utf-8', newline='\r\n') as f:
        for name, exe, bits in sorted(entries, key=lambda e: e[0].lower()):
            f.write(f'{name}\t{exe}\t{bits}\n')
    n32 = sum(e[2] == 32 for e in entries)
    print(f'{OUT}: {n32} 32-bit mates, {len(entries) - n32} 16-bit')

    if zip_it:
        if os.path.exists(ZIP):
            os.remove(ZIP)
        subprocess.run([need(SEVENZIP), 'a', '-tzip', '-mx=9', '-bso0', ZIP, OUT], check=True,
                       stdin=subprocess.DEVNULL)
        print(f'{ZIP}: {os.path.getsize(ZIP) / 2**20:.0f} MB')
    return 0


if __name__ == '__main__':
    sys.exit(main())
