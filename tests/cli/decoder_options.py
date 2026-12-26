"""Exercise the real CLI's decoder/CRC options using only synthetic data."""
import json
from pathlib import Path
import random
import subprocess
import sys
import tempfile

cli = sys.argv[1]


def run(*args, ok=True):
    result = subprocess.run([cli, *map(str, args)], capture_output=True, text=True)
    payload = json.loads(result.stdout)
    assert (result.returncode == 0) == ok, (args, result.returncode, payload)
    assert payload['ok'] == ok, payload
    return payload


with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    original, packed, damaged, output = [root / x for x in
                                         ('plain.bin', 'packed.bin', 'bad-crc.bin', 'out.bin')]
    rng = random.Random(0xC0FFEE)
    plain = bytes(rng.randrange(256) for _ in range(180000)) + b'abc' * 30000
    original.write_bytes(plain)
    assert run('compress', '--in', original, '--out', packed)['verified']
    raw = bytearray(packed.read_bytes())
    raw[-1] ^= 1
    damaged.write_bytes(raw)
    for mode in ('fast', 'stream', 'reference', 'compare'):
        for crc in ('verify', 'skip'):
            run('decompress', '--in', packed, '--out', output, '--decoder', mode, '--crc', crc)
            assert output.read_bytes() == plain
        output.unlink()
        error = run('decompress', '--in', damaged, '--out', output, '--decoder', mode,
                    '--crc', 'verify', ok=False)
        assert 'CRC32C mismatch' in error['error'], error
        assert not output.exists()
        run('decompress', '--in', damaged, '--out', output, '--decoder', mode, '--crc', 'skip')
        assert output.read_bytes() == plain
    # Omitting the flags still rejects checksum corruption.
    run('decompress', '--in', damaged, '--out', output, ok=False)
    run('decompress', '--in', packed, '--out', output, '--decoder', 'unknown', ok=False)
    run('decompress', '--in', packed, '--out', output, '--crc', 'unknown', ok=False)
