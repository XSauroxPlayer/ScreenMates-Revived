"""Inventory of the screenmate sources, done in memory: no program is ever written to disk (the antivirus removes
many of them on sight, as PUP or by heuristics).

Usage: python -I tools/inventory.py [sources folder] [out.tsv]
Reads every archive in the folder (zip, rar, 7z, nested ones too) through 7-Zip / zipfile, and for every Windows
program found writes one line: archive path, sha1, size, format (PE32 / NE16 / other), link date, imports of note,
version-info names, engine markers, title guess. Duplicates (same sha1) are listed once, with all their paths.
"""
import csv
import datetime
import hashlib
import io
import os
import re
import subprocess
import sys
import zipfile
import zlib

import pefile

SEVEN = r'C:\Program Files\7-Zip\7z.exe'
ARCHIVE_EXT = ('.zip', '.rar', '.7z', '.cab')
PROGRAM_EXT = ('.exe', '.scr', '.dll', '.ocx')
# imports worth a look: real malware techniques first, then the intrusive-but-expected ones of advertising mates
WATCH_MALWARE = {'WriteProcessMemory', 'CreateRemoteThread', 'VirtualAllocEx', 'OpenProcess', 'ReadProcessMemory',
                 'SetWindowsHookExA', 'SetWindowsHookExW', 'GetAsyncKeyState', 'GetKeyboardState',
                 'URLDownloadToFileA', 'URLDownloadToFileW', 'InternetReadFile', 'InternetOpenUrlA',
                 'HttpSendRequestA', 'FtpPutFileA', 'CryptEncrypt', 'AdjustTokenPrivileges', 'LookupPrivilegeValueA',
                 'NetUserAdd', 'CreateServiceA', 'StartServiceA', 'SetFileTime', 'MoveFileExA'}
WATCH_INTRUSIVE = {'RegSetValueExA', 'RegCreateKeyExA', 'RegCreateKeyA', 'RegSetValueA', 'CopyFileA', 'DeleteFileA',
                   'CreateProcessA', 'WinExec', 'ShellExecuteA', 'ShellExecuteExA', 'connect', 'send', 'sendto',
                   'gethostbyname', 'InternetOpenA', 'InternetConnectA', 'CoCreateInstance', 'FindFirstFileA',
                   'MAPISendMail', 'LoadLibraryA', 'GetProcAddress'}
MARKERS = [b'CHsmate', b'DTpopmenu', b'ScrMates', b'FIG1', b'Message Mate', b'codehammer', b'adtools',
           b'thinkdesktop', b'messagemates', b'DeskToppers', b'Macromedia', b'ShockwaveFlash', b'Flash Player']


def seven_list(path):
    """files of an archive in stored order: [(path, size)]"""
    out = subprocess.run([SEVEN, 'l', '-slt', '-ba', '-p', path], capture_output=True,
                         stdin=subprocess.DEVNULL).stdout.decode('utf-8', 'replace')
    items, cur = [], {}
    for line in out.splitlines() + ['']:
        if not line.strip():
            if cur:
                items.append(cur)
            cur = {}
            continue
        k, _, v = line.partition(' = ')
        cur[k] = v
    return [(i['Path'], int(i.get('Size') or 0)) for i in items
            if 'Path' in i and i.get('Folder') != '+' and 'D' not in i.get('Attributes', '')[:1]]


def seven_stream(path):
    """yields (member, bytes or None) for every file, reading the archive once through stdout (fast for solid rar);
    bytes are kept only for programs and nested archives"""
    members = seven_list(path)
    proc = subprocess.Popen([SEVEN, 'x', '-so', '-y', '-p', path], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                            stderr=subprocess.DEVNULL)
    for member, size in members:
        keep = member.lower().endswith(PROGRAM_EXT + ARCHIVE_EXT)
        chunks, left = [], size
        while left:
            b = proc.stdout.read(min(left, 1 << 20))
            if not b:
                break
            left -= len(b)
            if keep:
                chunks.append(b)
        if keep:
            yield member, b''.join(chunks) if not left else b'!truncated stream'
    proc.stdout.close()
    proc.wait()


def walk_archive(data_or_path, label, depth=0):
    """yields (inner path, bytes) for programs, recursing into nested archives"""
    if depth > 4:
        return
    if isinstance(data_or_path, str):
        path = data_or_path
        if path.lower().endswith('.zip'):
            try:
                with open(path, 'rb') as f:
                    yield from walk_zip(f.read(), label, depth)
                return
            except zipfile.BadZipFile:
                pass
        for member, data in seven_stream(path):
            if member.lower().endswith(PROGRAM_EXT):
                yield f'{label}/{member}', data
            elif data[:1] != b'!':
                yield from walk_bytes(data, f'{label}/{member}', depth + 1)
    else:
        yield from walk_bytes(data_or_path, label, depth)


def walk_zip(data, label, depth):
    z = zipfile.ZipFile(io.BytesIO(data))
    for info in z.infolist():
        if info.is_dir():
            continue
        low = info.filename.lower()
        try:
            if low.endswith(PROGRAM_EXT):
                yield f'{label}/{info.filename}', z.read(info)
            elif low.endswith(ARCHIVE_EXT):
                yield from walk_bytes(z.read(info), f'{label}/{info.filename}', depth + 1)
        except (RuntimeError, zipfile.BadZipFile, NotImplementedError) as e:
            yield f'{label}/{info.filename}', b'!' + str(e).encode()


def walk_bytes(data, label, depth):
    if data[:2] == b'PK':
        try:
            yield from walk_zip(data, label, depth)
            return
        except zipfile.BadZipFile:
            pass
    # rar / 7z / cab inside an archive: 7-Zip needs a file; archives are not programs, the antivirus leaves them
    tmp = os.path.join(TMP, f'nested_{depth}.bin')
    with open(tmp, 'wb') as f:
        f.write(data)
    try:
        yield from walk_archive(tmp, label, depth)
    finally:
        os.remove(tmp)


def unwrap_zexe(data):
    """AdTools wrapper (stub loader at 0x4030f0 in 2001.exe): the zlib stream (u32 image size + zlib data) starts at
    the .zexe section and runs up to the file offset in DOS header +0x28; the rest of it is scattered in fragments
    chained from DOS header +0x2c: {u32 next file offset (0 = end), u32 length, bytes}. The result is the program,
    already laid out with file alignment = section alignment. Returns (program, number of fragments) or None."""
    try:
        pe = pefile.PE(data=data, fast_load=True)
    except pefile.PEFormatError:
        return None
    sec = [x for x in pe.sections if x.Name.rstrip(b'\0') == b'.zexe']
    if not sec:
        return None

    def u32(o):
        return int.from_bytes(data[o:o + 4], 'little')

    stream = bytearray(data[sec[0].PointerToRawData:u32(0x28)])
    p, count = u32(0x2c), 0
    while p and count < 10000:
        stream += data[p + 8:p + 8 + u32(p + 4)]
        p, count = u32(p), count + 1
    try:
        prog = zlib.decompress(bytes(stream[4:]))
    except zlib.error:
        return None
    return (prog, count) if prog[:2] == b'MZ' else None


def rebuild_zexe(data):
    """The runnable mate from an AdTools wrapper: the program inside it plus the wrapper's resources (the program
    has none: run in memory by the stub, it finds the animations, sounds and dialogs in the stub's module). The
    wrapper's .rsrc becomes a new last section; its data entries are moved by the RVA difference; the wrapper's
    overlay (the MessageMates' personal message) is kept at the end. Returns the program or None."""
    unwrapped = unwrap_zexe(data)
    if not unwrapped:
        return None
    prog = bytearray(unwrapped[0])
    wrap = pefile.PE(data=data)
    rdir = wrap.OPTIONAL_HEADER.DATA_DIRECTORY[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_RESOURCE']]
    if not rdir.VirtualAddress:
        return bytes(prog)
    rsec = wrap.get_section_by_rva(rdir.VirtualAddress)
    rsrc = bytearray(rsec.get_data()[:max(rsec.Misc_VirtualSize, rdir.Size)])
    pe = pefile.PE(data=bytes(prog))
    salign = pe.OPTIONAL_HEADER.SectionAlignment
    falign = pe.OPTIONAL_HEADER.FileAlignment
    up = lambda v, a: (v + a - 1) // a * a
    new_rva = up(pe.OPTIONAL_HEADER.SizeOfImage, salign)
    delta = new_rva - rsec.VirtualAddress
    base_off = rdir.VirtualAddress - rsec.VirtualAddress  # resource directory start inside the section

    def walk(directory):
        for e in directory.entries:
            if hasattr(e, 'directory'):
                walk(e.directory)
            else:
                off = e.data.struct.get_file_offset() - rsec.PointerToRawData
                rva = int.from_bytes(rsrc[off:off + 4], 'little')
                rsrc[off:off + 4] = (rva + delta).to_bytes(4, 'little')
    walk(wrap.DIRECTORY_ENTRY_RESOURCE)
    raw_off = up(len(prog), falign)
    raw_size = up(len(rsrc), falign)
    # section header after the last one: there must be room before the first section's data
    hdr_off = pe.sections[-1].get_file_offset() + 40
    if hdr_off + 40 > min(x.PointerToRawData for x in pe.sections):
        return None
    hdr = bytearray(40)
    hdr[0:8] = b'.rsrc\0\0\0'
    hdr[8:12] = len(rsrc).to_bytes(4, 'little')
    hdr[12:16] = new_rva.to_bytes(4, 'little')
    hdr[16:20] = raw_size.to_bytes(4, 'little')
    hdr[20:24] = raw_off.to_bytes(4, 'little')
    hdr[36:40] = (0x40000040).to_bytes(4, 'little')  # initialized data, readable
    prog[hdr_off:hdr_off + 40] = hdr
    fh = pe.FILE_HEADER.get_file_offset()
    prog[fh + 2:fh + 4] = (pe.FILE_HEADER.NumberOfSections + 1).to_bytes(2, 'little')
    oh = pe.OPTIONAL_HEADER.get_file_offset()
    prog[oh + 56:oh + 60] = (new_rva + up(len(rsrc), salign)).to_bytes(4, 'little')  # SizeOfImage
    prog[oh + 64:oh + 68] = bytes(4)  # CheckSum: none
    dd = oh + 96 + 8 * pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_RESOURCE']
    prog[dd:dd + 8] = (new_rva + base_off).to_bytes(4, 'little') + (rdir.Size).to_bytes(4, 'little')
    prog = prog.ljust(raw_off, b'\0') + rsrc.ljust(raw_size, b'\0')
    overlay_at = wrap.get_overlay_data_start_offset()
    if overlay_at:
        prog += data[overlay_at:]
    return bytes(prog)


def version_names(pe):
    names = {}
    for fi in getattr(pe, 'FileInfo', []) or []:
        for entry in fi:
            for st in getattr(entry, 'StringTable', []) or []:
                for k, v in st.entries.items():
                    k = k.decode('latin1')
                    if k in ('CompanyName', 'ProductName', 'FileDescription', 'OriginalFilename', 'LegalCopyright'):
                        names[k] = v.decode('latin1', 'replace').strip()
    return names


def describe(data):
    info = {'format': 'other', 'date': '', 'imports': '', 'version': '', 'markers': '', 'code': '', 'entry': '',
            'anomalies': '', 'malware_api': '', 'intrusive_api': ''}
    if data[:1] == b'!':
        info['format'] = 'unreadable: ' + data[1:].decode('latin1')
        return info
    info['markers'] = ','.join(m.decode() for m in MARKERS if re.search(re.escape(m), data, re.I))
    if data[:2] != b'MZ' or len(data) < 0x40:
        return info
    off = int.from_bytes(data[0x3c:0x40], 'little')
    sig = data[off:off + 4]
    if sig[:2] == b'NE':
        info['format'] = 'NE16'
        return info
    if sig != b'PE\0\0':
        info['format'] = 'MZ-DOS'
        return info
    try:
        pe = pefile.PE(data=data, fast_load=True)
        pe.parse_data_directories([pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_IMPORT'],
                                   pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_RESOURCE']])
    except pefile.PEFormatError as e:
        info['format'] = 'PE?'
        return info
    machine = pe.FILE_HEADER.Machine
    info['format'] = {0x14c: 'PE32', 0x8664: 'PE64'}.get(machine, f'PE-{machine:x}')
    info['date'] = str(datetime.datetime.fromtimestamp(pe.FILE_HEADER.TimeDateStamp, datetime.UTC).date())
    dlls = sorted({e.dll.decode().lower() for e in getattr(pe, 'DIRECTORY_ENTRY_IMPORT', [])})
    info['imports'] = ' '.join(d.removesuffix('.dll') for d in dlls)
    try:
        pe.parse_data_directories()
        info['version'] = '; '.join(f'{k}={v}' for k, v in version_names(pe).items())
    except Exception:
        pass
    names = {i.name.decode('latin1') for e in getattr(pe, 'DIRECTORY_ENTRY_IMPORT', []) for i in e.imports if i.name}
    info['malware_api'] = ' '.join(sorted(names & WATCH_MALWARE))
    info['intrusive_api'] = ' '.join(sorted(names & WATCH_INTRUSIVE))
    anomalies = []
    ep = pe.OPTIONAL_HEADER.AddressOfEntryPoint
    ep_sec = [x for x in pe.sections if x.VirtualAddress <= ep < x.VirtualAddress + max(x.Misc_VirtualSize, x.SizeOfRawData)]
    if not ep_sec:
        anomalies.append('entry outside sections')
    else:
        if ep_sec[0] is not pe.sections[0]:
            anomalies.append('entry in ' + ep_sec[0].Name.rstrip(b'\0').decode('latin1'))
        off = pe.get_offset_from_rva(ep)
        info['entry'] = data[off:off + 12].hex()
    for x in pe.sections:
        if x.Characteristics & 0xA0000000 == 0xA0000000:
            anomalies.append('W+X ' + x.Name.rstrip(b'\0').decode('latin1'))
    raw_end = max(x.PointerToRawData + x.SizeOfRawData for x in pe.sections)
    if len(data) > raw_end:
        anomalies.append(f'overlay {len(data) - raw_end}')
    if pe.OPTIONAL_HEADER.CheckSum and pe.OPTIONAL_HEADER.CheckSum != pe.generate_checksum():
        anomalies.append('bad checksum')
    info['anomalies'] = '; '.join(anomalies)
    code = [s for s in pe.sections if s.Characteristics & 0x20000000]
    if code:
        info['code'] = hashlib.sha1(code[0].get_data()).hexdigest()[:12]
    sections = [s.Name.rstrip(b'\0').decode('latin1') for s in pe.sections]
    if any(s.upper() in ('UPX0', 'UPX1', '.ZEXE', '.ASPACK', 'PEC2') for s in sections):
        info['format'] += ' packed(' + ','.join(sections) + ')'
    return info


def main():
    global TMP
    src = sys.argv[1] if len(sys.argv) > 1 else 'sources'
    out = sys.argv[2] if len(sys.argv) > 2 else 'inventory.tsv'
    TMP = os.path.join(os.path.dirname(os.path.abspath(out)), 'tmp_inventory')
    os.makedirs(TMP, exist_ok=True)
    seen = {}
    for name in sorted(os.listdir(src)):
        path = os.path.join(src, name)
        if not name.lower().endswith(ARCHIVE_EXT):
            continue
        print('reading', name, flush=True)
        for inner, data in walk_archive(path, name):
            sha = hashlib.sha1(data).hexdigest()
            if sha in seen:
                seen[sha]['paths'].append(inner)
                continue
            seen[sha] = {'paths': [inner], 'size': len(data), **describe(data)}
            if '.zexe' in seen[sha]['format'].lower():
                unwrapped = unwrap_zexe(data)
                if unwrapped:
                    prog, fragments = unwrapped
                    isha = hashlib.sha1(prog).hexdigest()
                    seen[sha]['format'] += f' wraps {isha[:12]} ({fragments} fragments)'
                    if isha in seen:
                        seen[isha]['paths'].append(inner + '>inner')
                    else:
                        seen[isha] = {'paths': [inner + '>inner'], 'size': len(prog), **describe(prog)}
    with open(out, 'w', newline='', encoding='utf-8') as f:
        w = csv.writer(f, delimiter='\t')
        w.writerow(['sha1', 'size', 'format', 'date', 'code', 'entry', 'anomalies', 'malware_api', 'intrusive_api',
                    'markers', 'imports', 'version', 'first path', 'other paths'])
        for sha, r in sorted(seen.items(), key=lambda kv: kv[1]['paths'][0].lower()):
            w.writerow([sha, r['size'], r['format'], r['date'], r['code'], r['entry'], r['anomalies'], r['malware_api'],
                        r['intrusive_api'], r['markers'], r['imports'], r['version'],
                        r['paths'][0], ' | '.join(r['paths'][1:])])
    print(f'{len(seen)} distinct programs -> {out}')


if __name__ == '__main__':
    main()
