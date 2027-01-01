"""Direct export of synthetic MAPC geometry, without an archive, template or GPU."""
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def chunk(tag, version, data):
    return struct.pack('<4sIHHI', tag, len(data) + 8, version, 16, 0) + data


def fixture(wide, bad_hull=False, side=32):
    ptr = 8 if wide else 4
    arr = ptr + 4

    def array(buf, field, count, data):
        target = len(buf)
        struct.pack_into('<Iq' if wide else '<Ii', buf, field, count, target-field-4)
        buf.extend(data)
        return target

    pf = struct.pack('<2sHHH4s', b'PF', 5 if wide else 1, 0, 12, b'mapc')
    pf += chunk(b'parm', 0, struct.pack('<4f', -32, -16, 32, 16))
    # One padded native block. The valid grid has side + 1 samples per axis.
    terrain = bytearray(12 + 3*arr + ptr + 4)
    struct.pack_into('<II', terrain, 0, side, side)
    struct.pack_into('<I', terrain, len(terrain)-4, side)
    heights = [-(x + 2*y) for y in range(-1, side+2) for x in range(-1, side+2)]
    array(terrain, 12, len(heights), struct.pack(f'<{len(heights)}f', *heights))
    pf += chunk(b'trn', 15 if wide else 14, terrain)

    first = 32 if wide else 24
    anim = first + (2 if wide else 3)*arr
    havk = bytearray(anim + 6*arr)
    hull = array(havk, first, 1, bytes(4*arr))
    # Sloping platforms, then a higher downward-facing triangle to ignore.
    vertices = []
    for z in (1, -5, 10):
        vertices.extend([0, 0, z, 2, 0, z+1, 0, 1, z])
    array(havk, hull, 9, struct.pack('<9H', 0, 1, 2, 3, 4, 5, 6, 8, 7))
    array(havk, hull+arr, 9, struct.pack('<27f', *vertices))
    state = array(havk, anim, 2, bytes(2*(8+2*arr))) + 8+2*arr
    struct.pack_into('<Q', havk, state, 202)
    array(havk, state+8, 1, struct.pack('<I', int(bad_hull)))
    geo = array(havk, anim+arr, 1, bytes(3+arr))
    array(havk, geo+1, 2, struct.pack('<II', 0, 1))
    array(havk, anim+3*arr, 1, struct.pack('<QQ7fI', 0, 202, .5, -16, -8, -180, 0, 0, 0, 0))
    return pf + chunk(b'havk', 16 if wide else 14, havk)


def run(name, *args, ok=True):
    output = root / name
    p = subprocess.run([sys.argv[1], 'topo', '--data', source, '--out', output, *args],
                       capture_output=True, text=True)
    result = json.loads(p.stdout)
    assert (p.returncode == 0) == ok and result['ok'] == ok, (args, result, p.stderr)
    if not ok:
        return result
    metadata = json.loads((output / 'topography.json').read_text())
    assert result['layers'] == metadata['layers']
    assert 'heightEncoding' in metadata
    w, h = metadata['width'], metadata['height']
    samples = []
    for layer in metadata['layers']:
        for kind, filename in layer['files'].items():
            data = (output / filename).read_bytes()
            if kind == 'raw':
                values = struct.unpack(f'<{w*h}f', data)
                assert sum(map(math.isfinite, values)) == layer['validSamples']
                samples.append(values)
            else:
                assert data[:8] == b'\x89PNG\r\n\x1a\n'
                assert struct.unpack_from('>II', data, 16) == (w, h)
                assert data[24:26] == (b'\x10\x00' if kind == 'height' else b'\x08\x06')
    return metadata, samples


with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)
    source = root / 'map.bin'
    for wide in (False, True):
        source.write_bytes(fixture(wide))
        meta, (ground,) = run(f'ground{wide}', '--types', 'all')
        assert len(meta['layers'][0]['files']) == 6
        assert (meta['width'], meta['height']) == (33, 33)
        assert meta['origin'] == [-32, -16] and meta['spacing'] == [2, 1]
        # World rows ascend from min Y, starting on the last stored TRN row.
        assert (ground[0], ground[1], ground[33], ground[-1]) == (64, 65, 62, 32)
        meta, (top, mid, bottom) = run(f'layers{wide}', '--layers', '4', '--gap', '50',
                                       '--types', 'raw,height,topo')
        assert meta['collision'] == {'placements': 1, 'triangles': 3, 'sequenceFallbacks': 0}
        p = 12*33 + 12
        assert (top[p], mid[p], bottom[p]) == (200, 104, 52)
        assert top[0] == 64 and math.isnan(mid[0]) and math.isnan(bottom[0])
        meta, (clipped,) = run(f'band{wide}', '--layers', '3', '--min', '100', '--max', '120',
                               '--resolution', '65', '--interval', '5', '--types', 'raw,contours')
        assert (meta['width'], meta['height'], meta['contourInterval']) == (65, 33, 5)
        assert clipped[12*65+24] == 104 and math.isnan(clipped[0])
        _, (top, lower) = run(f'gap{wide}', '--layers', '3', '--gap', '110', '--types', 'raw')
        assert (top[p], lower[p]) == (200, 52)
    for side in (16, 48, 96, 128):
        source.write_bytes(fixture(True, side=side))
        meta, (ground,) = run(f'block{side}', '--types', 'raw')
        assert meta['width'] == meta['height'] == side + 1
        assert (ground[0], ground[side + 1], ground[-1]) == (2*side, 2*side-2, side)
    for arg in [('--types', 'unknown'), ('--resolution', '8193'), ('--resolution', '20x'),
                ('--layers', '9'), ('--min', 'nan'), ('--gap', '0'), ('--interval', '-5'),
                ('--min', '500'), ('--min', '2', '--max', '1'), ('--models',)]:
        run('invalid', *arg, ok=False)
        assert not (root / 'invalid').exists()
    before = (root / 'groundTrue' / 'topography.json').read_bytes()
    run('groundTrue', ok=False)
    assert before == (root / 'groundTrue' / 'topography.json').read_bytes()
    source.write_bytes(fixture(True, bad_hull=True))
    run('broken', '--layers', '2', ok=False)
    run('terrain-only', '--types', 'raw')
    source.write_bytes(b'not a map')
    run('broken', ok=False)
