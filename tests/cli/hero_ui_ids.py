"""Lock the Hero UI resolver and CLI to one-based base IDs."""
import importlib.util
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from dat_fixture import framed


ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('hero_resolver', ROOT / 'tools/hero_ui/resolve_hero_ui.py')
resolver = importlib.util.module_from_spec(spec)
spec.loader.exec_module(resolver)


def archive(path):
    # Deliberately different neighbors: the recovered file points at base 3,
    # physical index 2 (a RIFF payload), not index 3 (DDS).
    pairs = [(156293, 3), (156297, 4), (156297, 3)]
    index = b''.join(struct.pack('<II', *pair) for pair in pairs)
    entries = [b'strs', index, b'RIFFabcd', b'DDS abcd']
    count = len(entries) + 1
    header = struct.pack('<4s5IQII', b'\x97AN\x1a', 40, 0, 512, 0, 0, 40, count * 24, 0)
    table = struct.pack('<4sQIII', b'Mft\x1a', 0, count, 0, 0)
    body = b''
    for entry in entries:
        table += struct.pack('<QIHHII', 40 + count * 24 + len(body), len(entry) + 4, 0, 3, 0, 0)
        body += framed(entry)
    path.write_bytes(header + table + body)


def check_resolver(dat):
    manifest = json.loads((ROOT / 'tools/hero_ui/hero_ui_assets.json').read_text(encoding='utf-8'))
    ids = {a['file_id'] for a in manifest['assets']}
    assert len(ids) == 69
    found = resolver.resolve(dat, {156293, 156297, 156308})
    assert found == {156293: {3}, 156297: {3, 4}}, found
    # Keep the native picker list in sync with the recovered manifest.
    header = (ROOT / 'src/ui/detail/hero_art.h').read_text(encoding='utf-8')
    values = header.split('candidates[] = {', 1)[1].split('}', 1)[0]
    expected = {a['file_id'] for a in manifest['assets'] if a['category'] in ('slot', 'slot_variant')}
    assert set(map(int, values.replace(',', ' ').split())) == expected


def check_cli(cli, dat):
    def run(cmd, *args):
        return json.loads(subprocess.check_output([cli, cmd, '--dat', str(dat), *args], text=True))
    lookup = run('lookup', '--file-id', '156293')
    assert lookup['found'] and lookup['baseId'] == 3 and lookup['mftIndex'] == 2, lookup
    missing = run('lookup', '--file-id', '156308')
    assert not missing['found'] and missing['mftIndex'] is None, missing
    base = run('resolve', '--id', '3')['asBaseId']
    assert base['valid'] and base['mftIndex'] == 2 and base['magic'] == 'RIFF', base
    file = run('resolve', '--id', '156293')['asFileId']
    assert file['valid'] and file['found'] and file['mftIndex'] == 2 and file['magic'] == 'RIFF', file
    assert not run('resolve', '--id', '0')['asBaseId']['valid']


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as folder:
        dat = Path(folder) / 'test.dat'
        archive(dat)
        check_resolver(dat)
        if len(sys.argv) > 1:
            check_cli(sys.argv[1], dat)
