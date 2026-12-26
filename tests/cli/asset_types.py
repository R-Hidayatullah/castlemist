"""The index must relabel old catch-all rows even when MFT fingerprints match."""
from contextlib import closing
import json
from pathlib import Path
import sqlite3
import struct
import subprocess
import sys
import tempfile

from dat_fixture import framed


def archive(path, entries):
    count = len(entries) + 1
    header = struct.pack('<4s5IQII', b'\x97AN\x1a', 40, 0, 512, 0, 0, 40, count * 24, 0)
    table = struct.pack('<4sQIII', b'Mft\x1a', 0, count, 0, 0)
    body = b''
    for entry in entries:
        raw = framed(entry)
        table += struct.pack('<QIHHII', 40 + count * 24 + len(body), len(raw), 0, 3, 0, 0)
        body += raw
    path.write_bytes(header + table + body)


def check(indexer, cli, folder):
    dat, db = folder / 'types.dat', folder / 'types.db'
    tests = [
        (b'RIFF\x04\0\0\0WEBP', 'webp'),
        (b'', 'empty'),  # reserved file-ID table slot
        (b'KB2i' + bytes(40), 'bink2'),
        (b'<!DOCTYPE html>', 'html'),
        (b'\xff\xfb\x90\0', 'mp3'),
        (b'OggS', 'ogg'),
        (b'PF\x05\0\0\0\x0c\0hvkC', 'packfile'),
        (b'YUI.add("test")', 'js'),
        (b'OK', 'text'),
        (b'\x01\x02\x03\x04', 'binary'),
        (b'\0\x01\x01\0\0\x02' * 32, 'glyphs'),
    ]
    archive(dat, [data for data, _ in tests])
    loose = folder / 'unknown.bin'
    loose.write_bytes(tests[0][0])
    webp = json.loads(subprocess.check_output([cli, 'sniff', '--data', loose]))
    assert webp['type'] == webp['extension'] == 'webp' and 'index' not in webp, webp
    hull = json.loads(subprocess.check_output([cli, 'sniff', '--dat', dat, '--index', '6']))
    assert hull['type'] == 'packfile' and hull['containerType'] == 'hvkC', hull
    assert hull['extension'] == 'hvkc' and hull['index'] == 6, hull

    def build():
        result = subprocess.run([indexer, '--dat', dat, '--out', db, '--threads', '2'],
                                check=True, capture_output=True, text=True)
        return result.stderr

    build()
    with closing(sqlite3.connect(db)) as con:
        def verify():
            got = list(con.execute('SELECT type FROM entries ORDER BY base_id'))
            assert got == [(label,) for _, label in tests], got
            assert con.execute("SELECT container FROM entries WHERE base_id=7").fetchone() == ('hvkC',)

        verify()
        con.executescript("""
            DELETE FROM meta WHERE key='asset_types';
            UPDATE entries SET type='binary' WHERE type NOT IN ('empty','packfile','webp');
            UPDATE entries SET type='riff' WHERE type='webp';
        """)
        build()
        verify()
        assert '0 written' in build()


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as folder:
        check(sys.argv[1], sys.argv[2], Path(folder))
