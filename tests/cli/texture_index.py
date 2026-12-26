"""Exercise the shared index builder with a tiny synthetic archive and SQLite."""
from pathlib import Path
import sqlite3
import struct
import subprocess
import sys
import tempfile

from dat_fixture import framed


def archive(path, first):
    entries = [first, b'', b'ATEXDXT1' + struct.pack('<HHII', 8, 8, 40, 0)
               + bytes(32) + struct.pack('<II', 16, 0),
               b'ATEP????' + struct.pack('<HH', 8, 4)]
    header = struct.pack('<4s5IQII', b'\x97AN\x1a', 40, 0, 512, 0, 0, 40, 120, 0)
    table = struct.pack('<4sQIII', b'Mft\x1a', 0, 5, 0, 0)
    body = b''
    for data in entries:
        raw = framed(data)
        table += struct.pack('<QIHHII', 160 + len(body), len(raw), 0, 3, 0, 0)
        body += raw
    path.write_bytes(header + table + body)


def check(exe, folder):
    dat, db = folder / 'test.dat', folder / 'index.db'
    def build():
        result = subprocess.run([exe, '--dat', str(dat), '--out', str(db), '--threads', '2'],
                                check=True, capture_output=True, text=True)
        return result.stderr

    first = (b'CTEXDXT1' + struct.pack('<HHII', 8, 8, 12, 1)
             + struct.pack('<I', 0x36000000) + struct.pack('<II', 16, 0) + bytes(8))
    archive(dat, first)
    build()
    con = sqlite3.connect(db)
    try:
        def rows(sql):
            return list(con.execute(sql))

        assert rows('SELECT * FROM texture_metadata WHERE base_id=1') == [
            (1, 'DXT1', 22, 8, 8, 2, 40, 1, '')]
        assert rows('SELECT * FROM texture_mips WHERE base_id=1 ORDER BY level') == [
            (1, 0, 8, 8, 1, 32), (1, 1, 4, 4, 0, 8)]
        assert rows('SELECT mip_count, complete, error FROM texture_metadata WHERE base_id=3') == [
            (1, 0, 'ATEX: truncated stream')]
        assert rows('SELECT format_id, complete, error FROM texture_metadata WHERE base_id=4') == [
            (None, 0, 'ATEX: unsupported format')]
        con.executescript('DROP TABLE texture_mips; DROP TABLE texture_metadata;')
        assert '3 written' in build()
        assert rows('SELECT count(*) FROM texture_mips') == [(3,)]
        assert '0 written' in build()
        archive(dat, b'other')
        build()
        for table in ('texture_mips', 'texture_metadata'):
            assert not rows(f'SELECT * FROM {table} WHERE base_id=1')
        assert rows('PRAGMA integrity_check') == [('ok',)]
    finally:
        con.close()


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        check(sys.argv[1], Path(tmp))
    print('Texture indexing tests passed')
