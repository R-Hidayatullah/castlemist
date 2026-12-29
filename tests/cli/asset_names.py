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
    # Root fileRefs[0] = 101. Two records share the reference and localized
    # name: a skin and a type-30 homestead decoration (public ID 959).
    # The title has its own text ID but no file fixups.
    data_start = 204
    main = bytearray(data_start + 112 + 152 + 48)
    for field, count, pos in [(2, 1, 136), (3, 3, 148), (6, 2, 196), (10, 312, data_start)]:
        off = 4 + 12 * field
        struct.pack_into('<IQ', main, off, count, pos - off - 4)
    struct.pack_into('<QHH', main, 136, 8, 0x164, 0x100)
    struct.pack_into('<II', main, 148, 66, 0)
    struct.pack_into('<II', main, 164, 30, 112)
    struct.pack_into('<II', main, 180, 73, 264)
    struct.pack_into('<2I', main, 196, 48, 112 + 64)
    struct.pack_into('<II', main, data_start + 16, 66, 23)
    struct.pack_into('<I', main, data_start + 104, 3)
    struct.pack_into('<II', main, data_start + 112 + 16, 30, 24)
    struct.pack_into('<I', main, data_start + 112 + 40, 959)
    struct.pack_into('<I', main, data_start + 112 + 144, 3)
    struct.pack_into('<II', main, data_start + 264 + 16, 73, 25)
    struct.pack_into('<I', main, data_start + 264 + 44, 2)

    # Two slots per file. The first file is missing, the second is file 103.
    txtm = struct.pack('<IIQIQ2QHH', 2, 1, 8, 2, 8, 0, 8, 0x166, 0x100)
    name = 'Étoile'.encode('utf-16le')
    title = 'Explorer'.encode('utf-16le')
    strs = b'strs' + struct.pack('<HHBB', 6 + len(title), 0, 16, 0) + title
    strs += struct.pack('<HHBB', 6 + len(name), 0, 16, 0) + name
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
        assert con.execute('SELECT * FROM localized ORDER BY text_id').fetchall() == [
            (2, 103, 0, 'Explorer'), (3, 103, 1, 'Étoile')]
        assert con.execute('SELECT type,role FROM refs ORDER BY type').fetchall() == [
            (30, 'model'), (66, 'model')]
        assert con.execute('SELECT file_ids,content_names FROM names WHERE base_id=6').fetchone() == (None, None)
    # An icon-less API definition must still import under numeric type 30
    # and acquire the model reference from CNTC (not an API render URL).
    dump = directory / 'api' / 'data'
    dump.mkdir(parents=True)
    (dump / 'homestead__decorations.json').write_text('[{"id":959,"name":"Test beam"}]', encoding='utf-8')
    subprocess.run([indexer, '--out', db, '--api-dir', dump.parent], check=True)
    with closing(sqlite3.connect(db)) as con:
        assert con.execute("SELECT type,data_id FROM api_objects WHERE endpoint='homestead/decorations'").fetchall() == [(30,959)]
        assert con.execute('SELECT file_id FROM api_assets WHERE type=30 AND data_id=959').fetchall() == [(101,)]
    assert subprocess.run([names, db, out]).returncode != 0


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as folder:
        check(sys.argv[1], sys.argv[2], Path(folder))
