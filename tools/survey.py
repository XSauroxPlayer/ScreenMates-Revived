"""Runs every mate in work\\ for a few seconds, contained (deskrun: hidden desktop, low integrity, job object), and
records what it showed: window classes and titles, exit code, what our DLL refused. One clean-Windows check for the
whole survey (tools/check_clean.py).

Usage: python -I tools/survey.py [seconds=10] [parallel=4] [name filter]   -> survey.tsv
"""
import concurrent.futures
import csv
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WORK = os.path.join(ROOT, 'work')
DESKRUN = os.path.join(ROOT, 'wrapper', 'build', 'Release', 'deskrun.exe')
SKIP = {'probe', 'felix'}
WINDOW = re.compile(r'^\s+window "(.*)" class (\S+) at (-?\d+),(-?\d+) (\d+)x(\d+)$')


def mate_exe(folder):
    exes = [f for f in os.listdir(folder) if f.lower().endswith('.exe')]
    return os.path.join(folder, exes[0]) if len(exes) == 1 else None


def run(name, seconds):
    folder = os.path.join(WORK, name)
    exe = mate_exe(folder)
    if not exe:
        return {'name': name, 'exit': 'no single exe'}
    log = os.path.join(folder, 'screenmates_log.txt')
    if os.path.exists(log):
        os.remove(log)
    env = dict(os.environ, SMATE_LOG_LEVEL='1', DESKRUN_WINDOW='', DESKRUN_ACTIONS='', DESKRUN_DESKTOP='')
    env.pop('SMATE_SHOTS', None)
    out = os.path.join(ROOT, 'scratch', 'survey_shots', name)
    p = subprocess.run([DESKRUN, str(seconds), '0', out, exe], capture_output=True, text=True, env=env,
                       timeout=seconds + 60)
    windows = []
    for line in p.stdout.splitlines():
        m = WINDOW.match(line)
        if m:
            windows.append(m)
    code = p.returncode & 0xFFFFFFFF
    refused, other = [], []
    if os.path.exists(log):
        for line in open(log, encoding='latin1'):
            line = line.strip()
            text = line.split(' ', 1)[1] if ' ' in line else line
            if 'refused:' in text:
                refused.append(re.sub(r'refused: (\S+).*', r'\1', text))
            elif 'menu item' in text or 'written as' in text:
                other.append(text)
    return {
        'name': name,
        'exit': 'running' if code == 259 else f'0x{code:08x}',
        'classes': ' '.join(sorted({m.group(2) for m in windows})),
        'titles': ' | '.join(sorted({m.group(1) for m in windows if m.group(1)})),
        'largest': max((f'{m.group(5)}x{m.group(6)}' for m in windows), key=lambda s: eval(s.replace('x', '*')),
                       default=''),
        'refused': ' '.join(sorted(set(refused))),
        'notes': ' | '.join(other)[:300],
    }


def main():
    seconds = int(sys.argv[1]) if len(sys.argv) > 1 else 10
    parallel = int(sys.argv[2]) if len(sys.argv) > 2 else 4
    flt = sys.argv[3].lower() if len(sys.argv) > 3 else ''
    names = sorted(n for n in os.listdir(WORK) if n not in SKIP and flt in n.lower()
                   and os.path.isdir(os.path.join(WORK, n)))
    subprocess.run([sys.executable, '-I', os.path.join(ROOT, 'tools', 'check_clean.py'), 'mark'])
    rows = []
    with concurrent.futures.ThreadPoolExecutor(parallel) as pool:
        for i, r in enumerate(pool.map(lambda n: run(n, seconds), names)):
            rows.append(r)
            print(f"{i + 1}/{len(names)} {r['name']}: {r['exit']} {r.get('classes', '')} {r.get('titles', '')[:50]}",
                  flush=True)
    fields = ['name', 'exit', 'classes', 'titles', 'largest', 'refused', 'notes']
    with open(os.path.join(ROOT, 'survey.tsv'), 'w', newline='', encoding='utf-8') as f:
        w = csv.DictWriter(f, fields, delimiter='\t', extrasaction='ignore')
        w.writeheader()
        w.writerows(rows)
    print('--- Windows untouched?')
    return subprocess.run([sys.executable, '-I', os.path.join(ROOT, 'tools', 'check_clean.py'), 'check']).returncode


if __name__ == '__main__':
    sys.exit(main())
