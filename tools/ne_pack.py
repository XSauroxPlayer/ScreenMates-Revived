"""Unpacks whole archives of 16-bit mates that come with their own DLLs and data into work/w16/<folder>/.
Usage: python -I tools/ne_pack.py <folder> <top archive in sources> <member path inside it, a zip> [<member in that zip>]
       (in the member path, / may stand for the archive's backslashes)"""
import io, os, subprocess, sys, zipfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import inventory
folder, top, member = sys.argv[1:4]
inner = sys.argv[4] if len(sys.argv) > 4 else None
src = os.path.join(ROOT, 'sources', top)
if top.lower().endswith('.zip'):
    data = zipfile.ZipFile(src).read(member.replace('\\', '/'))
else:
    data = subprocess.run([inventory.SEVEN, 'x', '-so', '-y', src, member.replace('/', '\\')], capture_output=True,
                          stdin=subprocess.DEVNULL).stdout
z = zipfile.ZipFile(io.BytesIO(data))
if inner:
    z = zipfile.ZipFile(io.BytesIO(z.read(inner)))
dest = os.path.join(ROOT, 'work', 'w16', folder)
os.makedirs(dest, exist_ok=True)
for info in z.infolist():
    if info.is_dir():
        continue
    name = os.path.basename(info.filename.replace('\\', '/'))
    with open(os.path.join(dest, name), 'wb') as f:
        f.write(z.read(info))
    print(folder, name, info.file_size)
