#!/usr/bin/env python3
"""Read-only Archive3 extraBytes / codec census (no decompression).

All ordinary used MFT rows are counted. By default inspect a deterministic
physical-offset-stratified sample per nonzero extraBytes value. --all inspects
all nonzero-extra rows; this can be slow on an HDD. Only prefixes are read.
"""
import argparse
from collections import Counter, defaultdict
import json
import os
import struct

BLOCK = 65536
CONTENT = BLOCK - 4
ROW = struct.Struct('<QIHBBII')


def read_exact(f, off, n):
    f.seek(off)
    b = f.read(n)
    if len(b) != n:
        raise ValueError('truncated file read')
    return b


def inspect(f, off, size, extra):
    tail = size % BLOCK
    if tail and tail < 4:
        raise ValueError('invalid CRC framing tail')
    stripped = size - 4 * ((size + BLOCK - 1) // BLOCK)
    first = max(0, min(size, BLOCK) - 4)
    if extra > first:
        raise ValueError('extraBytes exceeds first CRC-stripped block')
    raw = read_exact(f, off, extra)
    records = []
    at = 0
    decoded = 0
    while at < extra:
        left = extra - at
        if left < 4:
            raise ValueError('truncated auxiliary header')
        length, kind = struct.unpack_from('<HH', raw, at)
        if length < 4 or length > left:
            raise ValueError('invalid auxiliary record size')
        rec = {'offset': at, 'type': f'0x{kind:04x}', 'size': length}
        if kind in (0x8001, 0x8002):
            if length != 8:
                raise ValueError('invalid known auxiliary record size')
            rec['value'] = struct.unpack_from('<I', raw, at+4)[0]
            if kind == 0x8001:
                decoded = rec['value']
            at += length
        elif kind < 0x8000:
            # Exact double advance observed in this December client.
            if length * 2 > left:
                raise ValueError('optional auxiliary record stride exceeds extraBytes')
            at += length * 2
        else:
            raise ValueError(f'unknown critical auxiliary type 0x{kind:04x}')
        records.append(rec)
    payload = stripped - extra
    method = None
    if decoded:
        if payload < 4 or payload % 4:
            raise ValueError('invalid compressed bitstream length')
        # Usually a single read; map logical bytes across CRC boundaries.
        physical = extra // CONTENT * BLOCK + extra % CONTENT
        if extra % CONTENT <= CONTENT - 4:
            word = read_exact(f, off + physical, 4)
        else:
            word = bytes(read_exact(f, off + i // CONTENT * BLOCK + i % CONTENT, 1)[0]
                         for i in range(extra, extra+4))
        method = struct.unpack('<I', word)[0] >> 28
    return {'records': records, 'extraHex': raw[:64].hex(' '),
            'strippedSize': stripped, 'payloadSize': payload,
            'decodedSize': decoded or payload, 'compressed': bool(decoded), 'method': method}


def census(path, samples, scan_all=False, ids=None, limit=12):
    with open(path, 'rb') as f:
        file_size = os.fstat(f.fileno()).st_size
        header = read_exact(f, 0, 40)
        if header[1:4] != b'AN\x1a':
            raise ValueError('invalid DAT signature')
        mft_off, mft_size = struct.unpack_from('<QI', header, 24)
        if mft_size < 24 or mft_off + mft_size > file_size:
            raise ValueError('invalid MFT bounds')
        mft = read_exact(f, mft_off, mft_size)
        if mft[:4] != b'Mft\x1a':
            raise ValueError('invalid MFT signature')
        count, = struct.unpack_from('<I', mft, 12)
        if count < 16 or count * ROW.size != mft_size:
            raise ValueError('invalid native MFT count')
        groups = defaultdict(list)
        histogram = Counter()
        records = Counter()
        methods = Counter()
        errors = Counter()
        examples = []
        invalid = []
        selected_ids = set(ids or [])
        if any(i < 16 or i >= count for i in selected_ids):
            raise ValueError('base ID outside ordinary MFT range')
        explicit = []
        for index in range(16, count):
            off, size, extra, flags, stream, nxt, crc = ROW.unpack_from(mft, ROW.size * index)
            if not flags & 1:
                if index in selected_ids:
                    raise ValueError(f'base ID {index} is not used')
                continue
            histogram[extra] += 1
            row = (off, index, size, extra, stream)
            if extra:
                groups[extra].append(row)
            if index in selected_ids:
                explicit.append(row)
        selected = []
        if selected_ids:
            selected = explicit
        else:
            for group in groups.values():
                group.sort()
                n = len(group) if scan_all else min(samples, len(group))
                if n == 1:
                    selected.append(group[len(group)//2])
                elif n > 1:
                    selected.extend(group[i * (len(group)-1) // (n-1)] for i in range(n))
        selected.sort()
        inspected = Counter()
        stored_extra = 0
        oversized = 0
        nonzero_method = 0
        for off, index, size, extra, stream in selected:
            row = {'baseId': index, 'streamId': stream, 'offset': off,
                   'storedSize': size, 'extraBytes': extra}
            inspected[extra] += 1
            try:
                if off > file_size or size > file_size - off:
                    raise ValueError('allocation outside DAT')
                info = inspect(f, off, size, extra)
                records.update(rec['type'] for rec in info['records'])
                method = info['method']
                methods['stored' if method is None else str(method)] += 1
                if extra and not info['compressed']:
                    stored_extra += 1
                if info['compressed'] and size >= info['decodedSize']:
                    oversized += 1
                if method is not None and method != 0:
                    nonzero_method += 1
                # Include uncommon examples even after typical examples fill.
                if selected_ids or len(examples) < limit or (
                    (extra != 8 or method not in (None, 0) or not info['compressed'])
                    and len(examples) < 2 * limit):
                    examples.append({**row, **info})
            except ValueError as exc:
                errors[str(exc)] += 1
                if len(invalid) < limit:
                    invalid.append({**row, 'error': str(exc)})
        nonzero = sum(n for extra, n in histogram.items() if extra)
        return {'nativeMftEntryCount': count, 'usedOrdinaryRows': sum(histogram.values()),
                'extraBytesHistogram': dict(sorted(histogram.items())),
                'rowsWithNonzeroExtraBytes': nonzero,
                'inspectedRows': len(selected), 'inspectedExtraBytesHistogram': dict(sorted(inspected.items())),
                'uninspectedNonzeroExtraRows': nonzero - sum(n for extra, n in inspected.items() if extra),
                'recordTypeHistogram': dict(sorted(records.items())),
                'codecHistogram': dict(sorted(methods.items())),
                'storedRowsWithExtras': stored_extra,
                'compressedRowsNotSmallerThanDecoded': oversized,
                'nonzeroMethodRows': nonzero_method,
                'invalidRows': sum(errors.values()), 'errors': dict(errors),
                'examples': examples, 'invalidExamples': invalid,
                'checksumsVerified': False,
                'note': 'Header census only; does not verify payload CRCs or decode assets.'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dat', required=True)
    parser.add_argument('--samples', type=int, default=2048,
                        help='maximum sampled rows per nonzero extraBytes value (default 2048)')
    parser.add_argument('--all', action='store_true', help='inspect all nonzero-extra used rows')
    parser.add_argument('--base-id', type=int, action='append', help='inspect selected native MFT indices only')
    parser.add_argument('--limit', type=int, default=12, help='limit normal / invalid examples')
    args = parser.parse_args()
    if args.samples < 1 or args.limit < 1:
        parser.error('--samples and --limit must be positive')
    if args.all and args.base_id:
        parser.error('--all and --base-id are mutually exclusive')
    try:
        print(json.dumps(census(args.dat, args.samples, args.all, args.base_id, args.limit), indent=2))
    except (OSError, ValueError) as exc:
        parser.exit(1, f'error: {exc}\n')


if __name__ == '__main__':
    main()
