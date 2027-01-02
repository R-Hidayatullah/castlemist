"""Exercise the embedded web UI and HTTP routes against a tiny local DAT."""
from contextlib import closing, contextmanager
from http.client import HTTPConnection
import json
import os
from pathlib import Path
import sqlite3
import struct
import subprocess
import sys
import tempfile
import time
from urllib.parse import urlsplit

from asset_types import archive
from asset_names import archive as content_archive, pack
from manifest_index import local


@contextmanager
def server(exe, *args):
    # Debug bgfx logs every shader binding. An unread stderr pipe fills up
    # before the renderer can return the first frame.
    with tempfile.TemporaryFile() as log, subprocess.Popen(
            [exe, '--web', '--port', '0', *args], stdout=subprocess.PIPE, stderr=log) as process:
        try:
            url = urlsplit(process.stdout.readline().decode().strip())
            if url.hostname != '127.0.0.1' or not url.port:
                log.seek(0)
                raise AssertionError(log.read())
            root = url.path
            if '--wiki' in args:
                assert root.endswith('/wiki')
                root = root[:-4]

            def get(path, status=200, method='GET', **headers):
                with closing(HTTPConnection(url.hostname, url.port, timeout=15)) as client:
                    target = path if path.startswith('/') else root + path
                    client.request(method, target, headers=headers)
                    response = client.getresponse()
                    data = response.read()
                    assert response.status == status, (path, response.status, data[:120])
                    if response.headers.get_content_type() == 'application/json':
                        return json.loads(data)
                    if path.startswith('api/model/frame') and status == 200:
                        assert response.headers.get_content_type() == 'image/png'
                        assert response.headers['Cache-Control'] == 'no-store'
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


def pimg():
    # One stripped layer starting at (2, 5). File 1005 points at the
    # archive's tiny texture. Its neighbour is a BGRA solid.
    data = bytearray(138)
    struct.pack_into('<2sHHH4s4sIHHI', data, 0, b'PF', 1, 0, 12, b'PIMG', b'PGTB',
                     len(data) - 20, 3, 16, 0)
    struct.pack_into('<7I', data, 28, 1, 56 - 32, 0, 0, 2, 84 - 48, 0)
    struct.pack_into('<7I', data, 56, 0, 0, 8, 8, 0, 0, 0)
    struct.pack_into('<6I', data, 84, 0, 2, 5, 132 - 96, 0, 0)
    struct.pack_into('<6I', data, 108, 0, 3, 5, 0, 1, 0x7f112233)
    struct.pack_into('<3H', data, 132, 0x100 + 1004, 0x100, 0)
    return bytes(data)


def wiki(get):
    for _ in range(100):
        data = get('api/wiki')
        if 'loading' not in data:
            return data['summary']
        time.sleep(.05)
    raise AssertionError('Wiki build did not finish')


def check_wiki(exe, indexer, folder):
    dat, db, manifest = folder / 'content.dat', folder / 'wiki.db', folder / 'Local.dat'
    content_archive(dat)
    local(manifest, file_id=102)
    with server(exe, dat, '--wiki', '--local-dat', manifest, '--bind', '127.0.0.1') as get:
        get('/wiki', 404)
        get('/api/wiki', 404)
        assert b'wiki.js' in get('wiki')
        for name in ['wiki.js', 'wiki.css', 'peaks.svg', 'media.js']:
            assert get(name)
        summary = wiki(get)
        assert summary['named'] == summary['records'] == 3
        assert summary['build'] == 77 and summary['local'] == 'Local.dat'
        assert not summary['indexed'] and not summary['supplement']
        results = get('api/wiki?q=%C3%A9TOILE&category=c30')['items']
        assert len(results) == 1 and results[0]['title'] == 'Étoile'
        article = get('api/wiki?entry=' + str(results[0]['entry']))['article']
        assert article['nameId'] == 3 and article['dataId'] == 959
        assert article['assets'][0]['asset'] == 5
        assert get('api/wiki?q=Explorer&category=c73')['items'][0]['id'] == 25
        assert get('api/wiki?q=maptest')['items'][0]['group'] == 5001
        files = get('api/wiki?group=5001')['items']
        assert files[0]['asset'] == 5 and 'asset' not in files[1]
        assert get('api/wiki?group=5001&q=102')['total'] == 1
        assert get('api/wiki?q=asset%3A333')['items'][0]['asset'] == 5
        asset = get('api/wiki?asset=5')['article']
        assert len(asset['incoming']) == 2 and asset['groups'][0]['logical'] == 333
        get('api/wiki?group=999', 404)
        get('api/wiki?entry=bad', 400)
        get('api/wiki?entry=999', 404)
        get('api/wiki?asset=6', 404)
        get('api/wiki?page=0', 400)
        get('api/wiki?q=' + 'a'*513, 400)
        get('api/wiki?group=../Local.dat', 400)
        get('Local.dat', 404)
    subprocess.run([indexer, '--dat', dat, '--out', db, '--threads', '2'], check=True)
    subprocess.run([indexer, '--out', db, '--local-dat', manifest], check=True)
    manifest.unlink()
    with closing(sqlite3.connect(db)) as conn:
        conn.executescript("""
            CREATE TABLE IF NOT EXISTS api_objects(type, data_id, name);
            CREATE TABLE IF NOT EXISTS api_assets(type, data_id, file_id);
            INSERT INTO api_objects(type,data_id,name) VALUES(30,959,'API label');
            INSERT INTO api_assets(type,data_id,file_id) VALUES(30,959,101);
        """)
    with server(exe, '--index', db, '--wiki-api') as get:
        assert wiki(get)['local'] == 'Imported Local.dat'
        assert get('api/wiki?category=c30')['items'][0]['title'] == 'Étoile'
    with server(exe, '--index', db, '--no-local-dat') as get:
        assert 'local' not in wiki(get)
        get('api/wiki?group=5001', 404)

    # An unnamed point is still browsable by chat link. Only --wiki-api
    # may fill the name from an imported object with the same type and ID.
    data = bytearray(152 + 72)
    struct.pack_into('<IQ', data, 40, 1, 136 - 44)
    struct.pack_into('<IQ', data, 124, 72, 152 - 128)
    struct.pack_into('<I', data, 136, 52)
    struct.pack_into('<II', data, 152 + 16, 52, 158)
    struct.pack_into('<I', data, 152 + 40, 3516)
    dat, db = folder / 'partial-wiki.dat', folder / 'partial-wiki.db'
    archive(dat, [pack(b'cntc', b'Main', data), struct.pack('<II', 1282830, 1)])
    subprocess.run([indexer, '--dat', dat, '--out', db, '--threads', '2'], check=True)
    with closing(sqlite3.connect(db)) as conn:
        conn.executescript("""
            CREATE TABLE IF NOT EXISTS api_objects(type, data_id, name);
            CREATE TABLE IF NOT EXISTS api_assets(type, data_id, file_id);
            INSERT INTO api_objects(type,data_id,name) VALUES(52,3516,'Test Gallery');
        """)
    for opts in [[], ['--wiki-api']]:
        with server(exe, '--index', db, *opts) as get:
            assert wiki(get)['supplemented'] == len(opts)
            assert get('api/wiki?q=Test+Gallery')['total'] == len(opts)
            result = get('api/wiki?q=%5B%26BLwNAAA%3D%5D')['items']
            assert len(result) == 1 and result[0]['entry'] == 0
            assert get('api/wiki?entry=0')['article']['chat'] == '[&BLwNAAA=]'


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
               b'asnd' + frame * 3, b'strs\0\0', pack + bytes(16), pimg(), pimg()[:-1]]
    archive(dat, entries + [b'OK'] * (55 - len(entries)))
    with server(exe, dat) as get:
        assert b'bootstrap.min.css' in get('')
        for asset in ('logo.png', 'browser.css', 'browser.js', 'model.js', 'pimg.js', 'bootstrap.min.css', 'icons.svg'):
            assert get(asset)
        meta = get('api/archive')
        assert meta['total'] == 53 and not meta['indexed'] and meta['archive'] == dat.name
        assert wiki(get)['records'] == 0
        assert get('api/wiki?category=text&q=last+LINE')['items'][0]['slot'] == 29
        assert get('api/wiki?category=text')['total'] == 28
        assert get('api/wiki?category=images')['items'][0]['asset'] == 5
        assert get('api/wiki?category=audio')['total'] == 5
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
        get('api/model?id=0', 400)
        get('api/model?id=1', 404)
        get('api/model?id=3', 415)
        get('api/model/frame?id=5', 415)
        get('api/model?id=4', 422)
        for arg in ('size=0', 'size=1025', 'size=320x', 'time=-1', 'time=inf', 'yaw=nan',
                    'pitch=8', 'zoom=0', 'clip=-2', 'clip=1.5'):
            get('api/model/frame?id=14&' + arg, 400)
        pixels = get('api/texture?id=5')
        assert struct.unpack_from('<II', pixels) == (8, 8) and len(pixels) == 8 + 8 * 8 * 4
        info = get('api/pimg?id=15')
        assert 'overlay' not in info
        view = info['views'][0]
        assert (view['w'], view['h'], view['ox'], view['oy']) == (16, 8, 16, 40)
        assert view['pages'] == [[0, 0], [1, 0, 0x7f332211]]
        route = 'api/pimg/tiles?id=15&view=0&size=8&pages='
        assert get(route + '0,1') == pixels + bytes(8)
        get('api/pimg?id=5', 415)
        get('api/pimg?id=16', 422)
        for suffix in ('', '0,', '2', '-1', '0,' * 48 + '0'):
            get(route + suffix, 400)
        get('api/pimg/tiles?id=15&view=1&size=8&pages=0', 400)
        get('api/pimg/tiles?id=15&view=0&size=1025&pages=0', 400)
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
        assert wiki(get)['indexed']
        assert get('api/wiki?category=models')['total'] == 2
        assert get('api/wiki?category=atlases')['total'] == 2
        assert get('api/archive')['models'] == 2
        assert [row['id'] for row in get('api/files?type=pimg')['items']] == [15, 16]
        assert get('api/files?container=MODL')['total'] == 2
        assert [row['id'] for row in get('api/files?type=model')['items']] == [4, 14]
        get('/api/model/frame?id=4', 404)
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

    # A registered world PIMG is always shown as stored, even in partial archives.
    partial = folder / 'partial.dat'
    detail = bytearray(pimg())
    struct.pack_into('<II', detail, 64, 512, 512)
    archive(partial, [b'unmapped', struct.pack('<II', 96106, 3), bytes(detail)])
    with server(exe, partial) as get:
        info = get('api/pimg?id=3')
        assert 'overlay' not in info and len(info['views']) == 1
        view = info['views'][0]
        assert view['units'] == 0 and (view['w'], view['h']) == (1024, 512)
        assert 'backgroundCount' not in view
        get('api/world?id=0', 400)
        get('api/world?id=3', 400)
        get('api/world?id=1', 404)
        get('api/world/icons?id=2', 404)
        get('api/world/tiles?id=2', 404)

    # Supply just the lowest Mists background. Accessing its raw table
    # between world requests must leave the world tile indices intact.
    grid = detail[:84]
    struct.pack_into('<I', grid, 44, 16)
    for i in range(16):
        grid.extend(struct.pack('<6I', 0, i % 4, i // 4, 0, 1, 0xFF112233))
    struct.pack_into('<I', grid, 16, len(grid) - 20)
    background = folder / 'mists.dat'
    archive(background, [b'unmapped', struct.pack('<II', 101892, 3), bytes(grid)])
    with server(exe, background) as get:
        info = get('api/world?id=2')
        assert 'overlay' in info and len(info['views']) == 1
        view = info['views'][0]
        assert (view['units'], view['w'], view['h']) == (8, 2048, 2048)
        assert view['backgroundCount'] == 16 and view['backgroundSpan'] == 1
        assert view['pages'][-1] == [3, 3, 0xFF332211]
        assert 'overlay' not in get('api/pimg?id=3')
        assert get('api/world/tiles?id=2&view=0&size=32&pages=15') == bytes(8)
        get('api/world/tiles?id=2&view=1&size=32&pages=0', 400)


def check_model(exe, dat):
    args = [dat, '--bind', '127.0.0.1']
    if template := os.getenv('GW2_TEST_TEMPLATE'):
        args.extend(['--template', template])
    with server(exe, *args) as get:
        rows = get('api/files?q=file%3A1875296')['items']
        if not rows:
            return  # model absent in this build of the game
        base = rows[0]['id']
        info = get(f'api/model?id={base}')
        assert 'draws' in info['status'] and info['clips']
        route = f'api/model/frame?id={base}'
        get(route + '&clip=' + str(len(info['clips'])), 404)

        def frame(size, params=''):
            png = get(route + f'&size={size}' + params)
            assert png.startswith(b'\x89PNG\r\n\x1a\n')
            assert struct.unpack_from('>II', png, 16) == (size, size)
            return png

        first = frame(384)
        assert frame(384, '&yaw=0.7&pitch=0.2&zoom=0.9') != first
        frame(768)
        assert frame(384) == first
        assert frame(384, '&clip=1&time=0.25') != frame(384, '&clip=1&time=0.65')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        check(sys.argv[1], sys.argv[2], Path(tmp))
        check_wiki(sys.argv[1], sys.argv[2], Path(tmp))
    if dat := os.getenv('GW2_TEST_BGFX_DAT'):
        check_model(sys.argv[1], dat)
