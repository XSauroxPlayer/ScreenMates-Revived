"""Authenticode check of every signed program in the inventory, in memory.
Usage: .venv/Scripts/python -I tools/sigcheck.py   (writes signatures.tsv)
A file whose signature verifies is byte-identical to what the signer signed. Expired or revoked certificates and
missing timestamps are expected for 1999-2006 signatures, so validity dates and revocation are not checked."""
import csv
import io
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import inventory  # noqa: E402
from signify.authenticode import AuthenticodeFile  # noqa: E402


def check(data):
    """Three links, each checked: file digest == digest in the signed SpcIndirectData; that content's digest ==
    the signed messageDigest attribute; the signer certificate's RSA signature over the attributes is valid.
    Returns (status, signer subject)."""
    try:
        f = AuthenticodeFile.from_stream(io.BytesIO(data))
        sigs = list(f.signatures)
    except Exception as e:
        return f'unreadable signature: {str(e)[:80]}', ''
    if not sigs:
        return 'unsigned', ''
    s = sigs[0]
    si = s.signer_info
    certs = [c for c in s.certificates if c.serial_number == si.serial_number]
    subject = certs[0].subject.dn if certs else '?'
    if f.get_fingerprint(s.digest_algorithm) != s.indirect_data.digest:
        return 'INVALID: file modified after signing', subject
    if s.get_content_digest() != si.message_digest:
        return 'INVALID: signed content altered', subject
    if not certs:
        return 'INVALID: signer certificate missing', subject
    try:
        certs[0].verify_signature(si.encrypted_digest, si._encoded_authenticated_attributes, si.digest_algorithm,
                                  allow_legacy=True)
    except Exception as e:
        return f'INVALID: bad RSA signature ({str(e)[:60]})', subject
    return 'valid', subject


def main():
    rows = list(csv.DictReader(open('inventory.tsv', encoding='utf-8'), delimiter='\t'))
    want = {r['first path'] for r in rows if 'overlay' in r['anomalies'] and r['format'].startswith('PE32')}
    inventory.TMP = 'tmp_inventory'
    out = []
    for name in sorted(os.listdir('sources')):
        for inner, data in inventory.walk_archive(os.path.join('sources', name), name):
            if inner in want:
                want.discard(inner)
                status, subject = check(data)
                out.append([status, subject, inner])
                print(status, '|', subject[:60], '|', inner[-60:], flush=True)
    with open('signatures.tsv', 'w', newline='', encoding='utf-8') as f:
        csv.writer(f, delimiter='\t').writerows([['status', 'signer', 'path']] + out)


if __name__ == '__main__':
    main()
