"""Exercise the embedded web UI and HTTP routes against a tiny local DAT."""
from contextlib import closing, contextmanager
from http.client import HTTPConnection
import json
from pathlib import Path
import sqlite3
import struct
import subprocess
import sys
import tempfile
from urllib.parse import urlsplit

from asset_types import archive


@contextmanager
def server(exe, *args):
    with subprocess.Popen([exe, '--web', '--port', '0', *args],
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE) as process:
        try:
            url = urlsplit(process.stdout.readline().decode().strip())
            assert url.hostname == '127.0.0.1' and url.port, process.stderr.read()

            def get(path, status=200, method='GET', **headers):
                with closing(HTTPConnection(url.hostname, url.port, timeout=5)) as client:
                    target = path if path.startswith('/') else url.path + path
                    client.request(method, target, headers=headers)
                    response = client.getresponse()
                    data = response.read()
                    assert response.status == status, (path, response.status, data[:120])
                    if response.headers.get_content_type() == 'application/json':
                        return json.loads(data)
                    if path.startswith('api/audio') and status in (200, 206, 416):
                        assert response.headers.get_content_type() in ('audio/wav', 'audio/mpeg')
                        assert response.headers['Accept-Ranges'] == 'bytes'
                        assert int(response.headers['Content-Length']) == len(data)
                        if status != 200:
                            assert response.headers['Content-Range'].startswith('bytes ')
                    if path.startswith('api/download') and status == 200:
                        assert response.headers.get_content_disposition() == 'attachment'
                        assert response.headers.get_content_type() == 'application/octet-stream'
                    return data

            yield get
        finally:
            if process.poll() is None:
                process.terminate()


def check(exe, indexer, folder):
    dat, db = folder / 'test archive.dat', folder / 'test.db'
    html = b'<!DOCTYPE html><script>untrusted()</script>'
    pack = b'PF\x05\0\0\0\x0c\0MODL'
    texture = (b'CTEXDXT1' + struct.pack('<HHII', 8, 8, 12, 1)
               + struct.pack('<I', 0x36000000) + struct.pack('<II', 16, 0) + bytes(8))
    directory = [(501, 3), (502, 3), (3, 4)] + [(1000 + i, i) for i in range(5, 56)]
    ids = b''.join(struct.pack('<II', *pair) for pair in directory)

    def string(text):
        payload = text.encode('utf-16le')
        return struct.pack('<HHBB', 6 + len(payload), 0, 16, 0) + payload

    locked = struct.pack('<HHBB', 8, 42, 5, 0) + bytes(2)
    strings = b'strs' + locked + string('') + string('雪\n<script>') + string('a' * 90) * 26
    strings += string('Last line')  # past the 4 KiB header preview
    wav = struct.pack('<4sI8sIHHIIHH4sI', b'RIFF', 836, b'WAVEfmt ', 16,
                      1, 1, 8000, 16000, 2, 16, b'data', 800) + bytes(800)
    # Two distinct runs of synthetic MPEG frame headers for the bank splitter.
    frame = b'\xff\xfb\x90\x00' + bytes(413)
    bank = pack[:8] + b'ABNK' + frame * 3 + bytes(4) + frame * 4
    entries = [b'unmapped', ids, html, pack, texture, b'OK', strings, wav,
               pack[:8] + b'ASND' + wav, bank, pack[:8] + b'AMSP',
               b'asnd' + frame * 3, b'strs\0\0']
    archive(dat, entries + [b'OK'] * (55 - len(entries)))
    with server(exe, dat) as get:
        assert b'bootstrap.min.css' in get('')
        for asset in ('logo.png', 'browser.css', 'browser.js', 'bootstrap.min.css', 'icons.svg'):
            assert get(asset)
        meta = get('api/archive')
        assert meta['total'] == 53 and not meta['indexed'] and meta['archive'] == dat.name
        assert len(get('api/files')['items']) == 50
        assert [row['id'] for row in get('api/files?page=2')['items']] == [53, 54, 55]
        assert get('api/files?sort=base&order=desc')['items'][0]['id'] == 55
        assert get('api/files?sort=file')['items'][0]['id'] == 4
        assert get('api/files?sort=size')['items'][0]['id'] == 6
        assert get('api/files?q=3')['total'] == 2
        assert get('api/files?q=file%3A502')['items'][0]['id'] == 3
        assert get('api/files?q=base%3A3')['total'] == 1
        assert not get('api/files?q=not-found')['items']
        detail = get('api/entry?id=3')
        assert detail['files'] == [501, 502] and detail['text'].encode() == html
        assert get('api/download?id=3') == html
        assert get('api/entry?id=4')['container'] == 'MODL'
        pixels = get('api/texture?id=5')
        assert struct.unpack_from('<II', pixels) == (8, 8) and len(pixels) == 8 + 8 * 8 * 4
        records = get('api/strings?id=7')
        assert records['count'] == 30 and records['empty'] == records['locked'] == 1
        assert records['items'][0]['locked'] and not records['items'][0]['text']
        assert records['items'][2]['text'] == '雪\n<script>'
        assert get('api/strings?id=7&readable=1')['total'] == 28
        assert get('api/strings?id=7&page=2')['items'][-1]['index'] == 29
        assert get('api/strings?id=7&q=lAst+line')['items'][0]['index'] == 29
        assert get('api/strings?id=13')['count'] == 0
        get('api/strings?id=3', 415)
        get('api/strings?id=7&page=0', 400)
        for base in (8, 9):
            assert get(f'api/entry?id={base}')['clips'] == [{'codec': 'WAV', 'bytes': len(wav)}]
            assert get(f'api/audio?id={base}') == wav
        assert len(get('api/entry?id=10')['clips']) == 2
        assert get('api/entry?id=11')['sources'] == []
        assert get('api/audio?id=10&clip=2') == frame * 4
        assert get('api/audio?id=12') == frame * 3
        assert get('api/audio?id=9', 206, Range='bytes=0-1') == b'RI'
        assert get('api/audio?id=9', 206, Range='bytes=10-') == wav[10:]
        assert get('api/audio?id=9', 206, Range='bytes=-8') == wav[-8:]
        get('api/audio?id=9', 416, Range='bytes=1000-')
        get('api/audio?id=9', 416, Range='bytes=7-2')
        get('api/audio?id=10&clip=0', 400)
        get('api/audio?id=10&clip=3', 404)
        get('api/audio?id=7', 415)
        get('api/image?id=3', 415)
        get('api/entry?id=1', 404)
        get('api/entry?id=-1', 400)
        get('api/files?page=0', 400)
        get('api/files?q=%XX', 400)
        get('../test.db', 404)
        get('', 403, Host='unrelated.example')
        get('', 403, Origin='https://unrelated.example')
        get('', 405, method='POST')

    subprocess.run([indexer, '--dat', dat, '--out', db, '--threads', '2'], check=True)
    with closing(sqlite3.connect(db)) as conn:
        conn.executescript("""
            CREATE TABLE IF NOT EXISTS api_objects(type, data_id, name);
            CREATE TABLE IF NOT EXISTS api_assets(type, data_id, file_id);
            INSERT INTO api_objects(type,data_id,name) VALUES(66,1,'Silver Blade');
            INSERT INTO api_assets(type,data_id,file_id) VALUES(66,1,502);
        """)
    with server(exe, '--index', db, '--bind', '127.0.0.1') as get:
        get('/api/archive', 404)  # need the per-run link
        assert get('api/archive')['indexed']
        assert get('api/files?container=MODL')['total'] == 1
        assert get('api/files?type=packfile')['items'][0]['id'] == 4
        assert get('api/files?type=packfile&container=ASND')['total'] == 1
        assert get('api/archive')['sounds'] == 5
        assert [row['id'] for row in get('api/files?type=audio')['items']] == [8, 9, 10, 11, 12]
        assert get('api/files?q=silver+bLade')['items'][0]['name'] == 'Silver Blade'
        assert get('api/files?named=1')['total'] == 1

    with closing(sqlite3.connect(db)) as conn:
        conn.executescript("UPDATE meta SET value='1' WHERE key='dat_size'")
    for args in (['--index', db], ['--port', '65536'], ['--bind', '0.0.0.0']):
        result = subprocess.run([exe, '--web', dat, *args], capture_output=True, timeout=10)
        assert result.returncode != 0 and not result.stdout


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        check(sys.argv[1], sys.argv[2], Path(tmp))
