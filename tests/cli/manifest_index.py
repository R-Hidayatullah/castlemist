"""Index only a Local.dat directory and its child. Check failed refreshes."""
from pathlib import Path
import sqlite3
import struct
import subprocess
import sys
import tempfile

from dat_fixture import framed


def pack(tag, version, body):
    return (struct.pack('<2sHHH4s4sIHH', b'PF', 4, 0, 12, b'ARMF', tag,
                        len(body) + 4, version, 12) + body)


def local(path, build=77, pointer=44, index=0, file_id=9001, explicit=True, data_pointer=16):
    # MFST v6, 64-bit pointers. The arrays start at 60, 92, 100, 113.
    child = pack(b'MFST', 6, struct.pack('<IQIqIqIqIq', build, 2**33, 2, pointer,
                                         int(explicit), 64, 1, 60, 1, 61)
                 + struct.pack('<8I', 333, file_id, 500, 0, 444, 9400, 900, 1)
                 + struct.pack('<II', 333, 444)
                 + struct.pack('<BIqIII', 0, 4, data_pointer, 333, index, 444))
    root = pack(b'ARMF', 1, struct.pack('<IIqIqIIIIq', 77, 1, 20, 0, 0,
                                      5001, 7001, len(child), 4, 8)
                + 'MapTest\0'.encode('utf-16-le'))
    directory = struct.pack('<8I', 4101, 3, 5001, 4, 7001, 4, 4102, 1)
    data = [framed(b'unrelated'), directory, framed(root), framed(child)]
    header = struct.pack('<4s5IQII', b'\x97AN\x1a', 40, 0, 512, 0, 0, 40, 120, 0)
    table = struct.pack('<4sQIII', b'Mft\x1a', 0, 5, 0, 0)
    offset = 160
    for blob in data:
        table += struct.pack('<QIHHII', offset, len(blob), 0, 3, 0, 0)
        offset += len(blob)
    path.write_bytes(header + table + b''.join(data))


def check(exe, folder):
    path, index = folder / 'Local.dat', folder / 'index.db'
    db = sqlite3.connect(index)
    try:
        db.executescript('''
            CREATE TABLE entries(base_id INTEGER PRIMARY KEY);
            CREATE TABLE file_ids(file_id INTEGER PRIMARY KEY, base_id INTEGER);
            INSERT INTO entries VALUES(12),(999);
            INSERT INTO file_ids VALUES(9001,12),(333,999);
        ''')
        for options in ({}, {'build': 78}, {'pointer': 4000}, {'pointer': 0},
                        {'index': 1}, {'data_pointer': 999}, {'file_id': 9876}, {'explicit': False}):
            local(path, **options)
            proc = subprocess.run([exe, '--out', str(index), '--local-dat', str(path)],
                                  capture_output=True, text=True)
            should_fail = bool(options) and 'explicit' not in options
            assert proc.returncode == int(should_fail), (options, proc.stderr)
            assert list(db.execute('SELECT * FROM manifest_assets ORDER BY asset_id')) == [
                ('MapTest', 77, 5001, 333, 9001, 500, 0, 12),
                ('MapTest', 77, 5001, 444, 9400, 900, 1, None)]
            assert list(db.execute('SELECT * FROM manifest_streams')) == [(5001, 333, 444)]
            assert db.execute('SELECT total_record_size FROM asset_manifests').fetchone() == (2**33,)
    finally:
        db.close()


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        check(sys.argv[1], Path(tmp))
