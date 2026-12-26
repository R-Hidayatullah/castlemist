"""Follow a synthetic cntc reference through txtm and strs without API data."""
from contextlib import closing
from pathlib import Path
import sqlite3
import struct
import subprocess
import sys
import tempfile

from dat_fixture import framed


def pack(tag, chunk, data, version=0, wide=True):
    return struct.pack('<2sHHH4s4sIHHI', b'PF', 5 if wide else 1, 0, 12, tag, chunk,
                       len(data) + 8, version, 16, 0) + data


def archive(path):
    # Root fileRefs[0] = 101. One skin with a file fixup at +48 and text ID 3 at +104.
    main = bytearray(280)
    for field, count, pos in [(2, 1, 136), (3, 1, 148), (6, 1, 164), (10, 112, 168)]:
        off = 4 + 12 * field
        struct.pack_into('<IQ', main, off, count, pos - off - 4)
    struct.pack_into('<QHHI', main, 136, 8, 0x164, 0x100, 66)
    struct.pack_into('<I', main, 164, 48)
    struct.pack_into('<II', main, 168 + 16, 66, 23)
    struct.pack_into('<I', main, 168 + 104, 3)

    # Two slots per file. The first file is missing, the second is file 103.
    txtm = struct.pack('<IIQIQ2QHH', 2, 1, 8, 2, 8, 0, 8, 0x166, 0x100)
    name = 'Étoile'.encode('utf-16le')
    strs = b'strs' + struct.pack('<HHBBHHBB', 6, 1, 3, 0, 6 + len(name), 0, 16, 0) + name
    geom = bytearray(100)
    struct.pack_into('<III', geom, 0, 1, 4, 4)
    struct.pack_into('<Q', geom, 12 + 28, 3 + (1 << 5) + (20 << 10))  # cat
    struct.pack_into('<I', geom, 12 + 72, 4)
    geom[88:93] = b'FurA\0'
    file_ids = [(1282830, 1), (103, 4), (101, 5), (102, 5)]
    entries = [pack(b'cntc', b'Main', main),
               b''.join(struct.pack('<II', *pair) for pair in file_ids),
               pack(b'txtm', b'txtm', txtm), strs,
               pack(b'MODL', b'GEOM', geom, 1, False), b'unmapped']
    count = len(entries) + 1
    header = struct.pack('<4s5IQII', b'\x97AN\x1a', 40, 0, 512, 0, 0, 40, count * 24, 0)
    table = struct.pack('<4sQIII', b'Mft\x1a', 0, count, 0, 0)
    body = b''
    for entry in entries:
        table += struct.pack('<QIHHII', 40 + count * 24 + len(body), len(entry) + 4, 0, 3, 0, 0)
        body += framed(entry)
    path.write_bytes(header + table + body)


def check(indexer, names, directory):
    dat, db, out = (directory / filename for filename in ('test.dat', 'index.db', 'names.db'))
    archive(dat)
    subprocess.run([indexer, '--dat', dat, '--out', db, '--threads', '2'], check=True)
    subprocess.run([names, db, out], check=True)
    with closing(sqlite3.connect(out)) as con:
        row = con.execute('SELECT * FROM names WHERE base_id=5').fetchone()
        assert row[3:] == ('101,102', None, 'Étoile', 'cat', 'FurA'), row
        assert con.execute('SELECT * FROM localized').fetchall() == [(3, 103, 1, 'Étoile')]
        assert con.execute('SELECT file_ids,content_names FROM names WHERE base_id=6').fetchone() == (None, None)
    assert subprocess.run([names, db, out]).returncode != 0


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as folder:
        check(sys.argv[1], sys.argv[2], Path(folder))
